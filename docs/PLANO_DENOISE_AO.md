# Plano: Denoise para Ambient Occlusion (AO)

## Visão Geral

Este documento descreve a implementação de denoise para Ambient Occlusion no Blitz-Engine, aproveitando os mesmos métodos utilizados no Raytracing:
- **Spatial Reuse**: Reutilizar amostras vizinhas para reconstrução
- **Temporal Accumulation**: Acumular amostras com reprojeção temporal
- **Bilateral Filter**: Filtrar bilateralmente preservando bordas

## Contexto

O AO atual (`eevee_fast_gi.bsl.hh`) produz resultados com ruído devido ao sampling estocástico dos raios da horizonte. A implementação de denoise segue a mesma metodologia do ray-tracing denoising em `eevee_ray_denoise.bsl.hh`.

## Arquitetura

### Pipeline de Denoise

```
AO Pass (horizon scan)
    ↓
Spatial Denoise (local statistics + bilateral filter)
    ↓
Temporal Denoise (reprojection + accumulation)
    ↓
Bilateral Filter (final cleanup)
    ↓
Final AO Result
```

### Texturas Adicionais

Para suportar o pipeline de denoise, são necessárias as seguintes texturas adicionais:

| Textura | Formato | Uso |
|---------|---------|-----|
| `ao_history_tx` | SFLOAT_32 | Histórico de valores de AO por frame |
| `variance_history_tx` | SFLOAT_32 | Histórico de variância de AO por frame |
| `tilemask_history_tx` | USFLOAT_16Array | Máscara de tiles válidos no histórico |
| `out_variance_img` | SFLOAT_32 | Variância local calculada |
| `out_hit_depth_img` | SFLOAT_32 | Profundidade do hit mais próximo |

### Integração com Existentes

O pipeline de denoise será integrado aos recursos existentes de ray-tracing:
- `denoise_history_persmat`: Matriz de projeção para reprojeção temporal (já existente)
- `RAYTRACE_GROUP_SIZE`: Tamanho do tile para processamento paralelo
- `TileBuffer`: Estrutura para coordenadas de tiles

## Implementação

### 1. Shaders de Denoise

Arquivo: `source/blender/draw/engines/eevee/shaders/eevee_ao_denoise.bsl.hh`

#### Spatial Denoise (`spatial_main`)
- Calcula estatísticas locais (média, momento, variância) sobre vizinhos 3×3
- Usa filtro bilateral orientado pela normal para preservar detalhes
- Output: AO denoisado, variância, profundidade do hit

#### Temporal Denoise (`temporal_main`)
- Reprojeta o pixel na posição anterior usando `denoise_history_persmat`
- Pondera o histórico baseado na similaridade com o pixel atual (YCoCg-based clamping)
- Blend entre novo e histórico baseado na variância
- Output: AO temporalmente estabilizado, variância estabilizada

#### Bilateral Filter (`bilateral_main`)
- Filtro bilateral final sobre radiância acumulada
- Weighting baseado em profundidade, normal e distância espacial
- Early-out para superfícies suaves ou baixa variância

### 2. Integração com eevee_fast_gi

Modificações em `source/blender/draw/engines/eevee/shaders/eevee_fast_gi.bsl.hh`:

```cpp
struct AODenoisePass {
  [[specialization_constant(false)]] bool use_spatial_denoise;
  [[specialization_constant(false)]] bool use_temporal_denoise;
  [[specialization_constant(false)]] bool use_bilateral_filter;
  // ... bindings para texturas de histórico
};

// Chamada após o AO pass
if (use_spatial_denoise) {
  ao_denoise_spatial.dispatch(...);
}
if (use_temporal_denoise) {
  ao_denoise_temporal.dispatch(...);
}
if (use_bilateral_filter) {
  ao_denoise_bilateral.dispatch(...);
}
```

### 3. Integração com C++ Host

Modificações em `source/blender/draw/engines/eevee/eevee_ambient_occlusion.{cc,hh}`:

```cpp
class AmbientOcclusion {
  // ... existing members

  bool render_pass_enabled_ = false;
  bool spatial_denoise_enabled_ = false;
  bool temporal_denoise_enabled_ = false;
  bool bilateral_filter_enabled_ = false;

  Texture ao_history_tx_ = {"ao_history_tx"};
  Texture variance_history_tx_ = {"variance_history_tx"};
  Texture tilemask_history_tx_ = {"tilemask_history_tx"};
  // ...
};

void AmbientOcclusion::init() {
  // ... existing init code

  ao_history_tx_.ensure_2d(gpu::TextureFormat::SFLOAT_32,
                           int2(1), GPU_TEXTURE_USAGE_SHADER_STORAGE_READ_WRITE);
  variance_history_tx_.ensure_2d(gpu::TextureFormat::SFLOAT_32,
                                 int2(1), GPU_TEXTURE_USAGE_SHADER_STORAGE_READ_WRITE);
  tilemask_history_tx_.ensure_2d_array(gpu::TextureFormat::R_UINT,
                                       int2(1), 1, GPU_TEXTURE_USAGE_SHADER_STORAGE_READ_WRITE);
}

void AmbientOcclusion::sync() {
  // ... existing sync code

  if (!render_pass_enabled_) {
    return;
  }

  // Setup denoise passes
  gpu::Shader *sh_spatial = inst_.shaders.static_shader_get(AO_DENOISE_SPATIAL);
  gpu::Shader *sh_temporal = inst_.shaders.static_shader_get(AO_DENOISE_TEMPORAL);
  gpu::Shader *sh_bilateral = inst_.shaders.static_shader_get(AO_DENOISE_BILATERAL);

  // Bind resources to shaders
  // ...
}

void AmbientOcclusion::render_pass(View &view) {
  if (!render_pass_enabled_) {
    return;
  }

  inst_.hiz_buffer.update();

  // Render AO pass
  GPUPerfPassLabel _perf_pass("ao");
  inst_.manager->submit(render_pass_ps_, view);

  // Render spatial denoise
  if (spatial_denoise_enabled_) {
    GPUPerfPassLabel _perf_pass("ao_denoise_spatial");
    inst_.manager->submit(spatial_pass_ps_, view);
  }

  // Render temporal denoise
  if (temporal_denoise_enabled_) {
    GPUPerfPassLabel _perf_pass("ao_denoise_temporal");
    inst_.manager->submit(temporal_pass_ps_, view);
  }

  // Render bilateral filter
  if (bilateral_filter_enabled_) {
    GPUPerfPassLabel _perf_pass("ao_denoise_bilateral");
    inst_.manager->submit(bilateral_pass_ps_, view);
  }
}
```

### 4. DNA/RNA Properties (Opcional)

Se necessário, adicionar propriedades de controle em `DNA_scene_types.h` e `rna_scene.cc`:

```c
enum SceneEEVEE_AO_DenoiseStages : int {
  SCENE_EEVEE_AO_DENOISE_SPATIAL = (1 << 0),
  SCENE_EEVEE_AO_DENOISE_TEMPORAL = (1 << 1),
  SCENE_EEVEE_AO_DENOISE_BILATERAL = (1 << 2),
};

typedef struct SceneEEVEE {
  // ... existing fields

  uint8_t ao_denoise_stages;  // Flags for denoise stages
  float ao_denoise_quality;   // Quality parameter (0.0 - 1.0)
  // ...
} SceneEEVEE;
```

## Performance Considerations

### Custo Computacional

| Estágio | Dispatch | Fetches por Pixel | Estimativa |
|---------|----------|-------------------|------------|
| AO Pass | Tile-based | N/A (horizon scan) | Base |
| Spatial Denoise | Tile-based | ~5-15 reads | +30-50% |
| Temporal Denoise | Full-res | ~8 reads (gather) | +100% |
| Bilateral Filter | Tile-based | ~15 reads | +50-100% |

### Otimizações

1. **Early-out conditions**: Skip denoise para pixels de fundo ou sem variação
2. **Adaptive filter size**: Reduzir tamanho do kernel para superfícies suaves
3. **Shared memory**: Usar shared memory para caches locais quando possível
4. **Conditional compilation**: Desativar estágios desnecessários em builds otimizados

### Memory Bandwidth

- Histórico temporal: 2 texturas SFLOAT_32 @ full resolution
- Variância: 1 textura SFLOAT_32 @ full resolution
- Tile masks: 1 textura R_UINT @ tile resolution
- Total overhead: ~3x bandwidth do AO base

## Testes

### Visual Regression

Comparar outputs antes/depois em:
- Superfícies difusas com sombras complexas
- Superfícies especulares com reflexos ambientes
- Cenários com alta frequência espacial (detalhes finos)

### Performance Benchmarks

Medir FPS e tempo por frame com:
- Diferentes combinações de estágios de denoise
- Várias resoluções de renderização
- Vários tipos de cena (simples vs complexa)

### Validação

Verificar:
- Ausência de artefatos temporais (flickering)
- Preservação de bordas nítidas
- Consistência com ray-tracing quando ativado
- Comportamento correto em movimento de câmera

## Roadmap

### Fase 1: Implementação Básica
- [x] Criar shaders de denoise (`eevee_ao_denoise.bsl.hh`)
- [ ] Integrar com `eevee_fast_gi.bsl.hh`
- [ ] Atualizar `eevee_ambient_occlusion.{cc,hh}`
- [ ] Adicionar bindings de shader em `eevee_shader.{hh,cc}`

### Fase 2: Recursos de Controle
- [ ] Adicionar properties DNA/RNA para controle
- [ ] Implementar UI panel para configuração
- [ ] Adicionar opção de qualidade ajustável

### Fase 3: Otimizações
- [ ] Implementar early-out inteligente
- [ ] Adicionar suporte a shared memory
- [ ] Otimizar conditional compilation

### Fase 4: Testes e Validação
- [ ] Suite de testes visuais
- [ ] Benchmark automatizado
- [ ] Validação cross-platform (Vulkan, OpenGL, Metal)

## Referências

- "Stochastic All The Things: Raytracing in Hybrid Real-Time Rendering" - Tomasz Stachowiak
- "Screen Space Indirect Lighting with Visibility Bitmask" - Therrien et al.
- Implementation em `eevee_ray_denoise.bsl.hh` (Raytracing denoise)

## Arquivos Modificados/Criados

### Novos Arquivos
- `source/blender/draw/engines/eevee/shaders/eevee_ao_denoise.bsl.hh`

### Arquivos a Serem Modificados
- `source/blender/draw/engines/eevee/shaders/eevee_fast_gi.bsl.hh`
- `source/blender/draw/engines/eevee/eevee_ambient_occlusion.cc`
- `source/blender/draw/engines/eevee/eevee_ambient_occlusion.hh`
- `source/blender/draw/engines/eevee/eevee_shader.hh`
- `source/blender/draw/engines/eevee/eevee_shader.cc`
- `source/blender/makesdna/DNA_scene_types.h`
- `source/blender/makesrna/intern/rna_scene.cc`
