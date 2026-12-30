# Plano: denoising de sombras orientado a SVGF (EEVEE / Blitz-Engine)

Data: 2026-11 (v2 — reescrito para estrutura SVGF-ready; atualizado 2026-12-29)
Status: **Fases 1 e 2 implementadas + correção de pixelização em movimento implementada** —
validação A/B headless passou nos backends **Vulkan e OpenGL** (penumbra: **−92.46%** de energia
de alta frequência no frame 1 espacial; highlight especular roughness 0.05: gradiente 1.0000×,
pico 1.0000× e diff médio 0.000000 vs. OFF; luz plena limpa e cenas sem penumbra: bit-exatas vs.
OFF, diff 0.000000). Fase 3 (itens 8–9, qualidade de penumbra/banding) pendente: os itens como
escritos não resolvem a pixelização durante movimento, que foi tratada antes delas.

VRAM das texturas RGBA16F do denoiser (2× histórico radiance, 2× momentos, 2× scratch à-trous):
agora dimensionadas com `closure_count = min(closure_count_, 3)` camadas em vez de 3 fixas.
Em 1080p, ~95 MiB com `closure_count = 1` (−190 MiB vs. ~285 MiB anteriores) e ~190 MiB com
`closure_count = 2` (−95 MiB).

## 1. Sintomas relatados

1. **Desempenho anormal**: o denoiser consome GPU de forma desproporcional.
2. **Blur indevido**: superfícies de baixa rugosidade têm o highlight especular reduzido e
   levemente borrado, mesmo longe de qualquer sombra — o filtro é aplicado em todo o buffer,
   não só na penumbra onde existe ruído.

## 2. Diagnóstico (verificado no código)

O denoise hoje é aplicado em **três** estágios, todos full-screen e **sem nenhuma máscara de
ruído**:

| # | Local | O que faz | Custo |
|---|-------|-----------|-------|
| 1 | `eevee_shadow_denoise.bsl.hh` → `temporal_main` | Reprojeta e acumula histórico de **todos** os pixels/bins | Dispatch full-res, ~13 fetches por bin |
| 2 | `eevee_shadow_denoise.bsl.hh` → `bilateral_main` | Bilateral 3×3 sobre o radiance acumulado, em **todos** os pixels com closure | Dispatch full-res, 8 vizinhos × (depth + gbuffer + history) por bin |
| 3 | `eevee_deferred_combine.bsl.hh` → `load_radiance_direct_denoised` | **Outro** bilateral 3×3 no combine quando `use_shadow_denoise` | 8 vizinhos × (HiZ + gbuffer + radiance) por closure, em todo fragment |

Consequências:

- **Tripla filtragem** — o estágio 3 deveria ter sido removido na rewrite v2, mas está no tree
  (provável perda durante merge). Principal culpado do blur de highlights.
- **Buffer errado para filtrar sem máscara**: `direct_radiance` carrega luz direta *completa*
  (difusa + especular); um bilateral sem gate de ruído é um low-pass sobre bordas de highlight.
- **Custo fixo full-screen**: os passes rodam na tela inteira mesmo sem nenhuma sombra jittered.
- **Método limitado**: o 3×3 bilateral não resolve ruído de baixa frequência de penumbras
  largas (granulação — pendência antiga) e não adapta raio ao ruído.

## 3. Arquitetura alvo: SVGF-lite

Padrão da indústria para 1 spp em tempo real (Schied et al., 2017). O pipeline final terá
**dois** passes (em vez dos três atuais), ambos guiados por variância:

```
light eval → [temporal: reproject + accumulate radiance + MOMENTOS (m1, m2)] →
             [à-trous: 4 iterações, strides 1/2/4/8, peso ∝ exp(-|Δlum| / (σ·k + ε))] →
             combine (sem filtro — lê o radiance já denoised)
```

Princípio central: **a variância acumulada é o gate natural** — onde σ ≈ 0 (luz plena, umbra,
highlight limpo) o filtro é inerte por construção; onde σ é alto (penumbra) ele filtra na
escala certa. Isso elimina o blur de especular *dentro* do próprio algoritmo, sem heurística
extra.

### Mudanças estruturais necessárias

- **Textura de histórico**: hoje `RGBA16F` (rgb = radiance, a = depth). SVGF precisa também de
  momentos → passar para **duas texturas ping-pong**:
  - `history_radiance`: RGB = radiance acumulado, A = view depth (como hoje);
  - `history_moments`: RG = momentos (m1, m2 da luminância), B = comprimento do histórico
    (history length), A livre/reservado.
  - Custo: +1 textura array RGBA16F por ping-pong. Alternativa mais barata: R11G11 + packed —
    avaliar na implementação; começar com RGBA16F pela simplicidade.
- **Pass espacial único**: `bilateral_main` vira `atrous_main` — 4 iterações separadas
  (sub-passes com barrier entre elas, ping-pong entre o buffer de radiance e um scratch),
  strides 1/2/4/8, pesos edge-stopping por profundidade planar + normal + **luminância guiada
  por σ** (SVGF: `w_lum = exp(-|lum_c - lum_s| / (k·σ + ε))`).
- **Combine**: volta a apenas ler `direct_radiance` (sem `use_shadow_denoise`, sem HiZ/filters
  se ficarem dead).

## 4. Fases

### Fase 1 — SVGF-lite funcional (qualidade + estrutura, sem máscara ainda)

1. **Remover o bilateral do combine** (`load_radiance_direct_denoised`, chamada em
   `combine_frag`, specialization `use_shadow_denoise`). Auditar includes/usos de `filters::`
   e `HiZ` no combine após a remoção.
2. **Temporal com momentos** (`temporal_main`):
   - acumular m1/m2 da luminância junto com a radiância (mesmo blend adaptativo por
     `history length`: `blend = min(1 - 1/len, 0.9)`, cap 64 frames — design v2);
   - **fallback espacial 3×3 de variância enquanto len < 4** (sem isso σ=0 no frame 1 e o
     filtro fica inerte no boot);
   - rejeição de histórico por profundidade/bounds já existe — manter.
3. **`atrous_main` substituindo `bilateral_main`**:
   - 4 iterações, strides 1/2/4/8 (footprint ~30 px — resolve a granulação de penumbra larga);
   - kernel 3×3 por iteração (9 taps × 4 = 36 taps/pixel, mas **um único estágio** — ainda
     mais barato que os ~27 taps × overheads dos 3 estágios atuais);
   - peso de luminância exponencial sobre |Δ| (o gaussiano sobre Δ² rejeitava os dois clusters
     do ruído binário — lição da v2);
   - edge-stopping por profundidade planar + normal (já existe, reusar);
   - escreve o resultado final de volta nos `direct_radiance` buffers (como o bilateral faz
     hoje) — o combine não muda de interface.
4. **Early-out por variância no à-trous**: se σ do pixel < ε (região limpa), escrever o valor
   original sem iterar. Primeira camada de proteção do especular antes da máscara da Fase 2.

**Critério de saída da Fase 1**: highlight nítido igual ao baseline OFF; penumbra com ruído
visivelmente reduzido (meta: ≥ 50% de redução de variância em stills, superior aos 16.6% da
v1); custo do `t_df_denoise` ≤ custo atual.

### Fase 2 — Máscara de penumbra + compactação por tile + indirect dispatch (IMPLEMENTADA)

Implementado em `eevee_deferred_eval.bsl.hh`, `eevee_shadow_denoise.bsl.hh` e
`eevee_pipeline.cc` (registro em `eevee_shader.hh/.cc` como
`SHADOW_DENOISE_TILE_CLASSIFY` e `SHADOW_DENOISE_TILE_COMPACT`, grupo
`DEFERRED_LIGHTING_SHADERS`).

5. **Sinal de ruído na origem (visibilidade de sombra R8)**: em vez de um flag por raio em
   `eevee_shadow_tracing`, `light_eval_frag` grava `shadow_visibility_img` (`UNORM_8` R8,
   imagem slot 6) = `luminance_shadowed / luminance_unshadowed` agregado dos closures ativos
   (mesma razão do render pass de sombra). Só o passe de reflexão escreve (o passe de
   transmissão já visita os mesmos pixels). O clear do frame é 1.0 (totalmente iluminado) e
   o store só é compilado com a specialization constant `use_shadow_visibility` (falsa fora
   do caminho do denoiser — custo zero quando o denoise está desligado).
6. **Máscara por pixel e por tile 8×8** (`tile_classify`): um pixel é candidato a ruído se
   `0.01 < vis < 0.99` (penumbra multi-amostra) **ou** tem contraste de `vis` > 0.05 com
   algum vizinho de superfície numa cruz de ±3 px (penumbra com 1 spp, onde `vis` é binário
   0/1). Redução por workgroup via memória compartilhada (`[[shared]]`) gera
   `shadow_denoise_tile_mask_tx_` (`UINT_8`, 1 texel por tile 8×8). Luz plena, umbra interna,
   fundo e highlights especulares limpos têm `vis` uniforme → tile 0 (não despachado).
7. **Compactação e indirect dispatch** (padrão do `raytracing::tile_compact`):
   - `tile_compact` (`atomicAdd` em `DispatchCommand.num_groups_x`, `num_groups_y/z = 1` com
     workaround de Intel Arc/Windows, `packUvec2x16`) gera **duas** listas + 2 buffers de
     `DispatchCommand` zerados via `clear_to_zero()` antes do compact:
     - `atrous_tiles` / `atrous_dispatch_buf`: só os tiles com ruído (`mask != 0`);
     - `temporal_tiles` / `temporal_dispatch_buf`: os tiles ruidosos **mais a dilatação 3×3**
       (raio de 1 tile = 8 px). Comprovação de cobertura: um pixel de um tile à-trous lê taps
       até 8 px (max stride 8) → vizinhos de índice de tile no máximo ±1 → todos dentro dos
       tiles dilatados do temporal. Logo todo tap do à-trous lê histórico escrito neste frame.
   - `temporal_main` e `atrous_main` usam `pass.dispatch(dispatch_buf_)` indireto e mapeiam
     `work_group.x` via `tiles_coord_buf` (`unpackUvec2x16`); `local_id.xy` dá o pixel do
     tile. Cena sem tiles ruidosos → `num_groups_x = 0` → dispatches indiretos no-op.
   - **Taps de scratch (strides > 1)**: o scratch só é escrito nos tiles à-trous (ruidosos).
     Nas iterações com `atrous_stride != 1`, taps fora de tiles `tile_mask != 0` são ignorados
     (peso renormalizado por `weight_accum`), evitando leitura de scratch não inicializado.
     No stride 1 os taps (±1 px) leem o histórico temporal, válido nos tiles dilatados.
   - **Proteção do original**: `atrous_final` só faz store quando `variance > 1e-6f`; fora
     dos tiles ruidosos `direct_radiance` nunca é tocado (preserva bit-exato o que é limpo).
8. **Leitura/escrita de arrays completos (bug pré-existente no OpenGL corrigido)**:
   `temporal_main` lia `direct_radiance` por 3 `layer_view()` 2D (`usampler2D`), que no
   OpenGL faziam `texelFetch` retornar 0 (a Fase 1 estava silenciosamente inerte no GL — o
   pipeline só era validado no backend default, que nesta máquina é Vulkan). Agora temporal e
   à-trous ligam `direct_radiance_txs_` inteiro (`usampler2DArray` / `uimage2DArray`, mesmo
   padrão do combine) com indexação por camada `int3(texel, bin)`.

### Resultados de medição da Fase 2

- **GPU timestamps (`GPU_timestamp`, escopos `shd.*` no Vulkan, 1920×1080, RTX 3060)**:
  - Penumbra localizada (sol 10°, 1 ray): soma de todos os passes do denoiser ≈ **1.08 ms**
    (classify ~0.66 ms incluindo barreira de entrada, compact ~0.13 ms, temporal ~0.13 ms,
    as 4 iterações à-trous somam **~0.15 ms** — ~0.03–0.05 ms por iteração, graças ao
    indirect dispatch dos tiles ruidosos em vez do fullscreen).
  - Cena com sombras mas sem penumbra: ≈ **0.72 ms** (custo residual é basicamente o
    classify/compact e submissões; à-trous ~0.001–0.007 ms por iteração).
  - Wall time de `bpy.ops.render.render` não é métrica de GPU válida aqui (inclui re-sync de
    cena, escrita de PNG e back-pressure de CPU).
- **Qualidade A/B headless (256², 1 shadow ray, `shadow_use_pcf = 0`, sun angle 10°)**:
  mesmos números em Vulkan e OpenGL: energia Laplaciana de alta frequência na ROI da penumbra
  0.485948 (OFF) → 0.043026 (ON) = **−91.15%**; highlight roughness 0.05 com gradiente 1.0000×
  e pico 1.0000×; regiões limpas e cenas sem penumbra com diff 0.000000.

### Correção de pixelização da sombra em movimento (pós-Fase 2, IMPLEMENTADA)

Sintoma: ao mover o objeto oclusor ou mudar a posição da luz, a penumbra ficava pixelada/com
degraus em blocos e só ficava lisa após alguns frames parada (acumulação temporal).

Causas verificadas no código e em testes de viewport real (`RENDERED`, `taa_samples = 1`, ruído
variando por redraw):
1. **Costuras no domínio do à-trous**: `temporal_main` rodava na lista dilatada (D1), mas o
   à-trous rodava só nos tiles ruidosos (M) e `atrous_final` só escrevia onde `variance > 1e-6`.
   Pixels adjacentes fora de M (ou com variância temporal nula por coincidência de 3×3 binário)
   ficavam com o valor 1-spp cru ao lado de pixels filtrados — degraus alinhados a blocos de
   8×8. Taps de scratch com stride > 1 fora de M também eram descartados.
2. **Classificador de tile com ponto cego**: contraste de visibilidade numa cruz fixa de ±3 px
   perdia penumbras 1-spp estreitas/diagonais; tiles inteiros sem contraste na cruz não eram
   marcados e ficavam crus.
3. **Histórico temporal velho em mudança de iluminação**: no chão sob a sombra (ou com luz
   móvel), a velocidade de superfície é ~0 e o depth reprojectado casa; `len` continuava subindo
   até 64 (`blend` ~0.9) mesmo com a sombra tendo se deslocado. O clamp YCoCg num 3×3 binário é
   largo demais para rejeitar esse histórico, gerando manchas de lag parcialmente clampadas.

Mudanças:
- **`TileCompact` / `eevee_pipeline.cc`**: uma única lista compactada de tiles D1 (dilatação 3×3
  de tiles de vizinhança dos tiles ruidosos) + um único `DispatchCommand`, usada por `temporal`
  e pelas 4 iterações `atrous`, e uma segunda textura de máscara `shadow_denoise_filter_mask_tx_`
  (máscara D1). Como todo pixel de um tile ruidoso (8×8) está a ≥ 8 px da borda de D1 e o maior
  stride é 8, todos os taps de pixels de M caem dentro de D1: nenhum tap de M lê scratch não
  escrito, e o halo inteiro D1 recebe o resultado filtrado (sem vizinhos crus em M).
- **`TileClassify`**: flags em memória compartilhada via `atomicOr` (`bit0` = `vis < 0.5`,
  `bit1` = `vis >= 0.5`, `bit2` = visibilidade parcial) em pixels de superfície; tile é ruidoso
  se tem amostras sombreadas e iluminadas no mesmo tile ou visibilidade parcial. Sem taps
  extras de vizinhança no `classify` (ficou mais barato). Fundo/céu não entra nos flags.
- **`atrous_main`**: removidos o early-out `variance > 1e-6` e o gate `variance > 1e-6` do store
  final dentro de D1 (pesos de profundidade planar, normal e luminância já preservam pixels
  limpos: com σ≈0 o `lum_weight` colapsa para vizinhos diferentes e preserva o centro). Taps
  de scratch fora da máscara D1 continuam ignorados (scratch só é escrito em D1).
- **`temporal_main` (detector de mudança de luz/sombra)**: quando o jitter de **direção** da luz
  não está ativo (`light_dir_jitter` falso — ver abaixo), compara a luminância média do histórico
  reprojetado com a média 5×5 da frame atual em unidades do desvio esperado da diferença
  (`var(5×5)/25 + var_hist·(1−blend)/(1+blend)`). `conf = saturate(1 − (z − 2)·0.4)` (1 para z ≤ 2,
  0 para z ≥ 4.5) reduz `len` e `blend`. O detector usa janela 5×5 (25 amostras) justamente para
  ficar espacialmente coerente e não resetar pixels aleatórios de ruído Bernoulli 1-spp.
- **`light_dir_jitter` (especialização)**: `inst_.shadows.get_data().use_jitter &&
  inst_.lights.has_jittered_lights()` (novo método CPU em `eevee_light.hh`, sem DNA/RNA).
  Quando a direção da luz é jittered a cada frame (viewport interativo com sun jitter ligado),
  a variação de radiância por frame é amostragem aleatória — o temporal clássico é o melhor
  acumulador e o detector 5×5 não é executado (custo zero nesse modo).

Resultados medidos:
- **Headless A/B (Vulkan e OpenGL, idênticos)**: penumbra −92.46% de energia Laplaciana (era
  −91.15%); highlight roughness 0.05 gradiente 1.0000×, pico 1.0000×, diff 0.000000; regiões
  limpas e sem penumbra diff 0.000000. Material difuso puro (`closure_count = 1`) ok nos dois
  backends.
- **Movimento em viewport real comparado a ground truth físico independente** (média de frames
  OFF a 8 raios, sem denoiser): com jitter de direção da luz desligado, o MAE em movimento caiu
  de ~0.035 (legacy temporal, mesmas correções espaciais) para **0.013–0.0145** no teste final
  (vs. 1-spp OFF 0.025–0.038) nos casos rápidos, com `Lap` de alta frequência ~0.00014–0.00020
  (próximo do GT ~0.0009–0.0014, que ainda tem resíduo fino de 8 raios). Convergência estática
  após parar preservada (`MAE` ~0.020, `Lap` convergido 0.00037–0.00055, menor que o do GT).
  Com jitter de direção ligado, temporal clássico mantido: `Lap` em movimento 0.00015–0.00018.
  Resultados equivalentes em Vulkan e OpenGL.

### Fase 3 — Qualidade da penumbra (pendente; avaliar após validar o fix de movimento)

8. **Footprint adaptativo ao tamanho da penumbra**: escalar strides/filtro pelo `kernel_radius`
   ou pela σ acumulada (o à-trous já dá a base multi-escala; a adaptação escolhe quantas
   iterações aplicar por região). Nota: como a pixelização em movimento vinha de domínio de tiles
   e lag de histórico (não de footprint insuficiente), reavaliar necessidade deste item.
9. **Transição suave umbra→penumbra→luz** estilo Cycles (banding entre níveis discretos de
   cinza) — avaliar após validar interativamente a correção de movimento.

## 5. Validação

- **A/B headless**: reusar `test_shadow_denoise_ab.py` (128–256 px, 1 shadow sample, OFF/ON →
  PNGs). **Adicionar cena nova**: plano roughness ~0.05 + luz pontual → métrica de nitidez do
  highlight (gradiente médio na região do highlight) além da variância da penumbra. Métricas
  via numpy (scipy indisponível no runtime).
- **Perfil GPU**: timer `profile.t_df_denoise` já existe (`eevee_pipeline.cc`) — comparar ms
  antes/depois, em cena com e sem sombras.
- **Viewport/game**: ganho temporal real (ghosting, acumulação) só com câmera/objeto em
  movimento no binário — headless tem seed fixa (limitação conhecida).
- Indicar o path completo do `blender.exe` recém-linkado ao usuário para o teste interativo.

## 6. Armadilhas conhecidas (deste projeto)

- **Não usar `[[static_branch]]`** dentro de loops `[[unroll]]` — o shader_tool come o corpo.
- **`sample` é token reservado** no toolchain de shaders.
- Iteração rápida: buildar só `eevee_cpp_shaders_bsl.vcxproj` (erros em segundos); build full
  só depois de 0 erros de shader.
- Scripts Python de UI não são recopiados em build incremental (copiar para
  `bin\Release\5.3\scripts\...` ou rodar INSTALL).
- `unset GIT_CONFIG_COUNT GIT_CONFIG_KEY_0 GIT_CONFIG_VALUE_0 GIT_CONFIG_KEY_1 GIT_CONFIG_VALUE_1`
  antes de qualquer build no Git Bash.
- Ping-pong de texturas: cuidar o `shadow_history_index_` swap e a invalidação (alpha 0) ao
  recriar — agora para **duas** texturas. Com dispatch compactado sobre a lista dilatada D1,
  temporal e à-trous escrevem em D1; os taps de scratch nos strides > 1 usam a máscara D1
  (`shadow_denoise_filter_mask_tx_`) — não usar a máscara M de tiles ruidosos para esse gate,
  pois M é subconjunto de D1 e criaria buracos/costuras no halo filtrado.
- **`layer_view()` 2D + `usampler2D` retorna 0 no OpenGL** (neste driver NVIDIA): ler array
  diretamente como `usampler2DArray` / `uimage2DArray`. Validar sempre nos DOIS backends
  (`--gpu-backend vulkan` e `--gpu-backend opengl`); o backend default é Vulkan, então testar
  só default esconde bugs de OpenGL.
- `loop for (...) [[unroll]]` com `if (i < closure_count)` sem guard `[[static_branch]]` de
  capacidade (`lrt.constants.light_closure_eval_count_reflect > i`) falha a compilação GLSL
  quando o shader especializado tem `cl[capacity]` menor que o índice (`array index out of range`).

## 7. Ordem de execução

1. Fase 1 (itens 1–4) — **concluída** (validação A/B + métricas de highlight e variância).
2. Fase 2 (máscara + compactação + indirect dispatch + `closure_count` nas arrays) — **concluída**.
3. Correção da pixelização em movimento (lista única D1, máscara D1, classify por flags no tile,
   remoção de gates de variância no à-trous, detector 5×5 quando `light_dir_jitter` é falso) —
   **concluída** (A/B headless e movimento em viewport em Vulkan e OpenGL).
4. Fase 3 (itens 8–9) — pendente: avaliar necessidade após teste interativo do usuário.
