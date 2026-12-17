# Plano de Performance â€” City Sample: explosÃ£o de materiais e texturas

> **Acompanhamento:** 2026-12-14.
> **Continuidade:** este documento registra o diagnÃ³stico da cena
> `K:\Blitz-Engine\samples\City Sample.blend` (2.218.731 triÃ¢ngulos, ~3 fps) e o plano de
> correÃ§Ã£o. As Fases 0 e o primeiro lote de otimizaÃ§Ãµes de engine de baixo risco jÃ¡ foram
> implementados e medidos (ver Â§4.9, Â§7.2 e ApÃªndice B): buckets/display arrays sÃ³ para slots
> de material realmente usados, cache de vÃ©rtices por material (corrige 480 materiais vazios),
> mapas hash para `FindBucket`/`GetMeshMaterialBlenderIndex`, correÃ§Ã£o do loop infinito de UV
> (Â§4.8) e teste de regressÃ£o. A consolidaÃ§Ã£o de materiais/texturas (Fase 2) continua sendo a
> correÃ§Ã£o principal pendente.
> **Escopo:** Cidade estÃ¡tica no player UPBGE/EEVEE Next (Vulkan). O cubo de 3M+ triÃ¢ngulos a
> 60 fps Ã© usado apenas como controle.
> **Regra de aceite:** nenhuma fase avanÃ§a sem evidÃªncia registrada (fps/frametime, contagem de
> draw groups, materiais, texturas, VRAM e tempo atÃ© o primeiro frame).

> **CorreÃ§Ã£o de registro (2026-12-13, apÃ³s instrumentar o startup):** o arquivo
> `samples/City Sample.blend` foi sobrescrito por um processo de dedup anterior (19:55/20:39) e
> hoje contÃ©m **2.944 materiais** e **2.958 imagens** â€” nÃ£o os 14.615/5.007 do baseline. A cena
> original de 560 MB estÃ¡ preservada como `samples/City Sample.blend~`. As fixtures
> `areatest_tmp/perf_gpu/out/city_14kmat*.blend` ainda representam o estado de 14,6k materiais.
> Portanto, os 80,8 ms atribuÃ­dos Ã  "cena original" em Â§1/Â§7.2 sÃ£o da **cena jÃ¡ deduplicada**
> (2,9k materiais); o baseline real de 14,6k materiais Ã© o `city_14kmat_nowd` (~208â€“211 ms).
> Ver Â§7.3.


## 1. Resumo executivo

A cena nÃ£o Ã© limitada por triÃ¢ngulos. Os 12 objetos visÃ­veis sÃ£o 10 planos com **Geometry
Nodes** que, avaliados, produzem **2.218.733 triÃ¢ngulos**, mas tambÃ©m **14.615 material slots**
(todos materiais distintos) e **5.007 imagens distintas**. Isso resulta em:

- ~152 triÃ¢ngulos por material;
- ~14.615 grupos de desenho (um por material/objeto) por frame;
- ~554 MP de texturas usadas (â‰ˆ2,2 GB se carregadas como RGBA8, sem mipmaps);
- um travamento de inicializaÃ§Ã£o causado por um bug de conversÃ£o de UV (Â§4.8), jÃ¡ corrigido;
- A/B confirmado: **1 material â‰ˆ 6,04 ms/frame** vs. **14.614 materiais â‰ˆ 207,99 ms/frame**
  na mesma geometria (~34Ã—), com muitos materiais sem vÃ©rtices gerando buckets vazios.

A hipÃ³tese principal Ã© **overhead por material/textura/draw group**, nÃ£o rasterizaÃ§Ã£o de
triÃ¢ngulos. O cubo de 3M+ triÃ¢ngulos roda a 60 fps porque usa **1 material e 1 textura**, ou
seja, pouquÃ­ssimos draw groups, e Ã© limitado pela GPU â€” exatamente o oposto do City Sample.

**RecomendaÃ§Ã£o:** o A/B controlado jÃ¡ confirmou o custo (1 material â‰ˆ 6 ms vs. 14,6k materiais
â‰ˆ 208 ms por frame). Atacar primeiro a consolidaÃ§Ã£o de materiais/texturas (atlas), a
inicializaÃ§Ã£o preguiÃ§osa e a nÃ£o-criaÃ§Ã£o de buckets para materiais sem vÃ©rtices. A otimizaÃ§Ã£o de
triÃ¢ngulos/geometria Ã© secundÃ¡ria.

> **AtualizaÃ§Ã£o 2026-12-13:** as otimizaÃ§Ãµes de engine de baixo risco foram aplicadas. Na cena
> original, sÃ³ 2.887 slots de material tÃªm faces e agora sÃ£o os Ãºnicos que viram bucket/display
> array (antes, todos os ~14,6k slots eram prÃ©-criados). AlÃ©m disso, corrigiu-se um bug de cache
> de vÃ©rtices que deixava 480 desses 2.887 materiais com display array vazio: os vÃ©rtices agora
> sÃ£o resolvidos por material/display array. Resultado no player standalone da cena original
> (`City Sample.blend`, 1280Ã—720, vsync off, clock externo): warnings de material vazio
> 480 â†’ 0, sem crash, 13 objetos, p50 â‰ˆ 80,8 ms/frame, processo completo â‰ˆ 17,9 s. A cena
> `city_14kmat_nowd` (todos os slots usados de propÃ³sito) continua em p50 â‰ˆ 211 ms, confirmando
> que a consolidaÃ§Ã£o de materiais (Fase 2) Ã© necessÃ¡ria para 60 fps.

## 2. Sintoma e baseline

| Cena | TriÃ¢ngulos (avaliados) | Materiais usados | Texturas usadas | Resultado relatado |
|---|---:|---:|---:|---:|
| `samples/City Sample.blend` | 2.218.733 | 14.615 | 5.007 | ~3 fps |
| Cubo de teste | 3.000.000+ | 1 | 1 | 60 fps (limitado por vsync/teto) |

ObservaÃ§Ãµes:
- A contagem de 2.218.733 triÃ¢ngulos confere com os 2.218.731 informados (diferenÃ§a de 2 tris,
  provavelmente por objeto oculto/versÃ£o de avaliaÃ§Ã£o).
- O cubo de 3M+ tris demonstra que a GPU e o pipeline de rasterizaÃ§Ã£o dÃ£o conta da ordem de
  grandeza de triÃ¢ngulos. O problema do City Sample estÃ¡ em outro eixo.
- O contexto exato da mediÃ§Ã£o de 3 fps (player embutido vs. standalone, resoluÃ§Ã£o, vsync) ainda
  precisa ser fixado na Fase 0 para que os nÃºmeros sejam comparÃ¡veis.

## 3. Auditoria da cena (evidÃªncias)

Auditoria feita via Blender em background (`blender.exe --background ... --python`), com dumps
em `C:\Users\alexa\AppData\Local\Temp\opencode\city_dump*.json`.

### 3.1 InventÃ¡rio do arquivo

| Item | Quantidade |
|---|---:|
| Objetos totais no `.blend` | 21.114 |
| Meshes totais | 12.865 |
| Empties | 8.243 |
| Materiais totais | 14.723 |
| Imagens totais | 7.756 |
| Objetos no view layer ativo | 14 |
| Objetos visÃ­veis no view layer ativo | 12 |

O restante (â‰ˆ21.100 objetos) estÃ¡ em coleÃ§Ãµes **excluÃ­das** do view layer:
`Collection`, `LAe`, `LAe2`, `LAhills`, `LAn`, `LAn2`, `LAs`, `LAs2`, `LAw`, `LAw2`, `LAwn`.
O conversor do jogo usa `SETLOOPER` (`source/gameengine/Converter/BL_DataConversion.cpp:1303`),
que itera apenas o view layer ativo; por isso esses objetos nÃ£o viram `KX_GameObject` nem sÃ£o
desenhados. Eles continuam pesando no arquivo, no carregamento e na memÃ³ria de dados.

### 3.2 Objetos ativos

Os 10 distritos sÃ£o **planos de 2 triÃ¢ngulos** com modificador Geometry Nodes:

| Objeto | Material slots |
|---|---:|
| `LAn2` | 853 |
| `LAn` | 1.055 |
| `LAe` | 1.617 |
| `LAe2` | 2.322 |
| `LAhills` | 1.531 |
| `LAs` | 1.336 |
| `LAs2` | 1.815 |
| `LAw` | 1.075 |
| `LAw2` | 1.506 |
| `LAwn` | 1.504 |
| `Plane.004` (oculto) | 1 |
| `Sun`, `Camera` | 0 |

Total: **14.615 slots**, todos materiais Ãºnicos na prÃ¡tica. A malha avaliada de cada distrito Ã© o
resultado do Geometry Nodes; o plano base tem sÃ³ 2 triÃ¢ngulos.

### 3.3 Malha e materiais avaliados

| MÃ©trica | Valor |
|---|---:|
| TriÃ¢ngulos avaliados | 2.218.733 |
| Material slots | 14.615 |
| Materiais Ãºnicos usados | 14.615 |
| MÃ©dia de triÃ¢ngulos por material | â‰ˆ152 |
| Imagens Ãºnicas usadas | 5.007 |
| Imagens totais no arquivo | 7.756 |
| Texturas por material | ~1 |
| Soma de megapixels das imagens usadas | 554,4 MP |
| Assinaturas Ãºnicas de image-set | 5.051 |
| Dedup analÃ­tico por image-set | 14.723 â†’ ~5.067 materiais |

A assinatura de image-set mostra que muitos materiais compartilham o mesmo conjunto de imagens
ou variam apenas por sufixos (`.001`, `.002`, ...). Mesmo assim, o teto analÃ­tico de dedup Ã©
~5.067 materiais â€” ainda muito acima do que um pipeline de jogo saudÃ¡vel usa para uma cidade.

### 3.4 ConfiguraÃ§Ã£o de render da cena

| ConfiguraÃ§Ã£o | Valor |
|---|---|
| Motor | EEVEE (Next) |
| ResoluÃ§Ã£o | 1920Ã—1080 |
| `use_raytracing` | `True` |
| `ray_tracing_method` | `SCREEN` |
| `use_fast_gi` | `True` |
| `taa_samples` | 16 |
| `use_shadows` | `True` |
| `shadow_resolution_scale` | 0,9 |
| `use_frame_rate` | `True` |
| `fps` | 60 |
| `vsync` | `OFF` |
| `samp_per_frame` | 1 |
| FÃ­sica | BULLET |

Raytracing de tela + Fast GI + sombras em 1080p sÃ£o caros, mas nÃ£o explicam sozinhos 3 fps com
2,2M tris; o cubo de 3M tris provavelmente usa a mesma configuraÃ§Ã£o e roda a 60 fps.

### 3.5 ExecuÃ§Ã£o preliminar do player

Tentativa de rodar o City Sample no player standalone com main loop Python (`-p
city_mainloop2.py`, WARMUP=10, MEASURE=20, guarda de 240 s):

- o log de execuÃ§Ã£o chega atÃ© `depsgraph | WARNING Detected 1 dependency cycles` e para;
- **nÃ£o** aparece `MAINLOOP_START`; o processo consome 100% de um nÃºcleo e nÃ£o gera
  `city_game_bench2.json`;
- o `cdb` mostra a main thread em `BL_ConvertMesh+0x2f8`, dentro de
  `VectorSet<StringRefNull>::index_of` (`source/gameengine/Converter/BL_DataConversion.cpp:382`);
- a causa Ã© um **bug de conversÃ£o**, nÃ£o um custo O(NÂ²): `index_of()` pressupÃµe que a chave
  existe e, em release, o `BLI_assert` Ã© removido. Quando `active_uv_map_name()` nÃ£o pertence ao
  `uv_names` (por exemplo, sem UV ativa definida), o probing hash entra em loop infinito;
- a correÃ§Ã£o Ã© usar `uv_names.index_of_try(active_uv_name)` e manter o fallback para o Ã­ndice 0;
- apÃ³s recompilar, todas as fixtures testadas chegam ao `MAINLOOP_START`, inclusive
  `city_1mat.blend` com drivers (o crash `0xc0000005` anterior deixou de ocorrer).

A chamada correta do player Ã© `blitzplayer_city.exe -p <script> <cena.blend>`; a ordem
`<cena.blend> -p <script>` falha com `loading ... failed`.

## 4. AnÃ¡lise da causa raiz

### 4.1 TriÃ¢ngulos nÃ£o sÃ£o o gargalo

O cubo de 3M+ tris a 60 fps estabelece o controle. A 60 fps, 3M tris correspondem a ~180M
triÃ¢ngulos/s, valor plausÃ­vel para uma GPU moderna. O City Sample tem **menos** triÃ¢ngulos
(2,2M) e roda 20Ã— mais devagar. A diferenÃ§a nÃ£o estÃ¡ na quantidade de geometria.

### 4.2 ExplosÃ£o de materiais e draw groups

Cada material slot vira um `RAS_MeshMaterial` com seu prÃ³prio display array bucket
(`RAS_MeshObject::AddMaterial`, `source/gameengine/Rasterizer/RAS_MeshObject.cpp:116`). Como os
14.615 materiais sÃ£o Ãºnicos, o frame tem ~14.615 grupos de desenho, cada um com ~152 triÃ¢ngulos.
O custo por draw group (bind de material, uniforms, textura, estado, culling, sincronizaÃ§Ã£o)
domina completamente o custo de rasterizar 152 triÃ¢ngulos.

Em outras palavras: o City Sample Ã© **draw-call/material-bound**, nÃ£o triangle-bound. O log do
player confirma ainda que muitos desses grupos sÃ£o **vazios** (`has no vertices for material ...
performance decrease for empty render`): o slot vira bucket mesmo sem nenhum vÃ©rtice do mesh
naquele material.

### 4.3 PressÃ£o de texturas/VRAM

SÃ£o 5.007 imagens distintas, somando 554,4 MP. Se carregadas como RGBA8, isso Ã© â‰ˆ2,2 GB sem
mipmaps (â‰ˆ3 GB com mipmaps). Isso pressiona VRAM, cache de textura e o custo de bind por
material. Mesmo com compressÃ£o, 5k texturas em 14,6k materiais geram muitos binds e muita
variedade de estado.

### 4.4 Custo de inicializaÃ§Ã£o/conversÃ£o

Pontos observados no cÃ³digo:

- `BL_ConvertMesh` (`source/gameengine/Converter/BL_DataConversion.cpp:340`) percorre todos os
  triÃ¢ngulos e todos os materiais do mesh avaliado.
- `BL_material_from_mesh` (`.../BL_DataConversion.cpp:304`) cria um `KX_BlenderMaterial` por
  material e registra no conversor.
- `RAS_BucketManager::FindBucket` (`source/gameengine/Rasterizer/RAS_BucketManager.cpp:54`) faz
  **busca linear** em todos os buckets da cena para cada material: O(NÂ²) com Nâ‰ˆ14.615.
- `RAS_MeshObject::GetMeshMaterialBlenderIndex`
  (`source/gameengine/Rasterizer/RAS_MeshObject.cpp:90`) tambÃ©m faz busca linear por material
  dentro do mesh: O(MÂ²) por mesh.
- `KX_BlenderMaterial::OnConstruction`
  (`source/gameengine/Ketsji/KX_BlenderMaterial.cpp:104`) inicializa texturas por material.

Os dois O(NÂ²) nÃ£o explicam sozinhos 15 minutos, mas sÃ£o candidatos claros de otimizaÃ§Ã£o de
startup e devem ser medidos com timestamps. O custo real pode estar na criaÃ§Ã£o/compilaÃ§Ã£o de
materiais e no carregamento de texturas, que hoje acontece para todos os 14,6k materiais antes
do primeiro frame.

### 4.5 Geometry Nodes e depsgraph

Os 10 distritos usam modifiers (Geometry Nodes). Em `KX_GameObject::UpdateDepsgraphRequirement`
(`source/gameengine/Ketsji/KX_GameObject.cpp:217`), qualquer modifier marca
`m_requiresDepsgraphUpdate = true`. Isso Ã© correto para objetos que mudam, mas para uma cidade
**estÃ¡tica** o custo de reavaliar GN a cada mudanÃ§a estrutural pode ser alto. JÃ¡
`TagForTransformUpdate` (`.../KX_GameObject.cpp:308`) sÃ³ tagueia objetos com
`SG_Node::DIRTY_RENDER`, entÃ£o objetos estÃ¡ticos nÃ£o deveriam reavaliar GN por frame. O GN Ã©,
portanto, **suspeito secundÃ¡rio** (startup/primeiro frame), nÃ£o a causa principal do regime de
3 fps.

### 4.6 ConfiguraÃ§Ã£o EEVEE

Raytracing de tela, Fast GI, TAA 16 e sombras 0,9 sÃ£o caros, mas o cubo de 3M tris com a mesma
configuraÃ§Ã£o roda a 60 fps. Esses knobs podem ser usados em A/B para quantificar o teto, mas
nÃ£o sÃ£o a causa raiz.

### 4.7 HipÃ³teses e status

| # | HipÃ³tese | EvidÃªncia | Status |
|---|---|---|---|
| H1 | Overhead por material/draw group (14,6k materiais) | A/B: 1 mat â‰ˆ 6,04 ms vs. 14.614 mats â‰ˆ 207,99 ms (p50) | **Confirmada** |
| H2 | PressÃ£o de texturas/VRAM (5.007 imagens, 554 MP) | ~2,2 GB RGBA8; 1 textura/material; A/B isola materiais | **SecundÃ¡ria** |
| H3 | InicializaÃ§Ã£o/conversÃ£o patolÃ³gica | Player travava em `VectorSet::index_of` (UV ativa); O(NÂ²) de `FindBucket` ainda nÃ£o medido | **Corrigido (bug de UV)** |
| H4 | ReavaliaÃ§Ã£o de Geometry Nodes | Modifier marca depsgraph; cidade Ã© estÃ¡tica | SecundÃ¡ria |
| H5 | ConfiguraÃ§Ã£o EEVEE (RT/Fast GI/sombras) | Mesma config no cubo a 60 fps | Descartada como causa raiz |
| H6 | Cache global de vÃ©rtices compartilhado entre materiais | 480 materiais vazios; `verts_shared_across_materials` confirma e a simulaÃ§Ã£o reproduz 68/683 no LAe2 | **Confirmada e corrigida** (Â§4.9) |

### 4.8 Bug de inicializaÃ§Ã£o em `BL_ConvertMesh` (resolvido)

Em builds release, `VectorSet::index_of()` nÃ£o verifica slot vazio; ele assume que a chave estÃ¡
presente (`BLI_assert(this->contains_as(key))` Ã© removido). O cÃ³digo chamava:

```cpp
const int active_uv_index = uv_names.index_of(active_uv_name);
```

Quando o mesh avaliado tem UV maps, mas `active_uv_map_name()` retorna uma string que nÃ£o estÃ¡ no
set (por exemplo, UV ativa vazia), o probing de hash nunca termina. O sintoma era CPU em 100% de
um nÃºcleo dentro de `BL_ConvertMesh`, antes do main loop; em alguns casos o processo terminava
com `0xc0000005`.

A correÃ§Ã£o aplicada Ã©:

```cpp
const int active_uv_index = uv_names.index_of_try(active_uv_name);
```

O fallback existente (`active_uv_index >= 0 ? active_uv_index : 0`) passa a funcionar como
pretendido. A correÃ§Ã£o foi compilada no target `blenderplayer` e validada nas fixtures
`city_one_1mat_min`, `city_one_1mat`, `city_one_14kmat`, `city_1mat` e `city_1mat_nowd`.

### 4.9 Buckets vazios e cache de vÃ©rtices entre materiais (resolvido)

Havia duas causas para os display arrays vazios e para o excesso de buckets:

1. **Slots de material sem faces** â€” `BL_ConvertMesh` criava um `KX_BlenderMaterial`, um
   `RAS_MaterialBucket` e um `RAS_MeshMaterial`/display array para **todos** os slots
   (`final_me->totcol`), mesmo os que nenhuma face referencia. Na cena original, dos ~14.615
   slots, apenas **2.887** sÃ£o realmente usados. O loop agora faz um prÃ©-passe por face
   (`material_index`) e sÃ³ converte os slots referenciados; os demais sÃ£o pulados
   (`convertedMats[i] = {nullptr, nullptr}`).
2. **Cache global de vÃ©rtices** â€” o loop de triÃ¢ngulos usava
   `std::vector<unsigned int> vertices(totverts, -1)` como cache por vÃ©rtice Blender,
   compartilhado entre **todos** os materiais. Quando um vÃ©rtice era usado por faces de
   materiais diferentes, sÃ³ o primeiro material recebia aquele vÃ©rtice; os demais ficavam com
   display array vazio e seus polÃ­gonos referenciavam Ã­ndices do array errado. A verificaÃ§Ã£o na
   malha avaliada de `LAe2` mediu 27.710 vÃ©rtices compartilhados entre materiais e a simulaÃ§Ã£o
   do cache reproduziu **68 de 683** materiais com zero vÃ©rtices â€” batendo com os 480 warnings
   somados dos 10 distritos. A correÃ§Ã£o remove o cache global e chama `RAS_MeshObject::AddVertex`
   por canto do triÃ¢ngulo; ele jÃ¡ mantÃ©m o mapa de vÃ©rtices compartilhados **por display array**
   e trata corretamente costuras de UV e flat shading.

Efeito observado na cena original: warnings `has no vertices for material` caÃ­ram de **480 para
0**, sem crash, e o total de materiais criados caiu de ~14,6k slots para 2.887 usados. O custo
por frame passou a refletir apenas grupos realmente desenhados.

## 5. Por que o cubo de 3M roda a 60 fps

- 1 material â†’ poucos draw groups e um Ãºnico shader;
- 1 textura â†’ um bind, sem pressÃ£o de cache;
- a GPU fica limitada por triÃ¢ngulos/fragmentos, que Ã© o caso saudÃ¡vel;
- nÃ£o hÃ¡ custo de 14,6k materiais, 5k texturas e 14,6k grupos por frame.

O cubo prova que a engine consegue rasterizar 3M tris a 60 fps. O City Sample prova que ela nÃ£o
consegue lidar com 14,6k materiais e 5k texturas no mesmo orÃ§amento.

## 6. Plano de correÃ§Ã£o

### Fase 0 â€” Confirmar e medir (obrigatÃ³ria antes de otimizar)

1. Fixar o contexto da mediÃ§Ã£o de 3 fps: player embutido vs. standalone, 1080p, vsync OFF,
   cena recÃ©m-carregada vs. apÃ³s alguns segundos.
2. Instrumentar a inicializaÃ§Ã£o: tempo de `ConvertScene`, `BL_ConvertMesh`, criaÃ§Ã£o de
   materiais, `OnConstruction`, carga de texturas e primeiro frame. Usar
   `BGE_RENDER_PROFILE=1`, `BGE_GPU_PROFILE=1` e os buckets existentes.
3. Criar as cenas A/B da seÃ§Ã£o 7 e medir startup, fps, frametime, draw groups, materiais,
   texturas e VRAM.
4. Confirmar se o player trava ou crasha no City Sample (log/`--debug`/Event Viewer) e registrar
   a causa. **Feito:** o bloqueio era o loop infinito de `VectorSet::index_of` em
   `BL_ConvertMesh`; ver Â§4.8. O player agora chega ao main loop e a mediÃ§Ã£o A/B pode prosseguir.

**Gate:** A/B mostra que 1 material a 2,2M tris Ã© muito mais rÃ¡pido que 14,6k materiais na mesma
malha. **Atendido:** 6,04 ms vs. 207,99 ms (p50) na mesma geometria. Pode avanÃ§ar.

### Fase 1 â€” Ganhos rÃ¡pidos de asset (baixo risco)

- Deduplicar imagens idÃªnticas (`.001`, `.002`, ...) por hash de pixels; deduplicar materiais
  que se tornem idÃªnticos.
- Aplicar os modificadores Geometry Nodes e remover as coleÃ§Ãµes-fonte nÃ£o usadas do `.blend`,
  reduzindo o arquivo de 560 MB e o custo de carregamento.
- Remover materiais/imagens Ã³rfÃ£s (14.723 â†’ 14.615 usados; 7.756 â†’ 5.007 usados) e purgar dados.
- Recomprimir texturas (BC7/BC5, tamanho adequado ao uso) para reduzir VRAM.
- Medir o ganho parcial; **nÃ£o** declarar resolvido se ainda houver milhares de materiais.

**Gate:** contagem de materiais e imagens medidas antes/depois; fps e startup medidos.

### Fase 2 â€” ConsolidaÃ§Ã£o de materiais (correÃ§Ã£o principal de asset)

Objetivo: sair de ~14,6k materiais para **< 100 materiais** (idealmente dezenas), com atlas de
textura por distrito/tipo de superfÃ­cie.

> **[x] Implementado em 2026-12-13** via atlas source-level: 22 materiais usados, 52 slots,
> 212 draw groups e p50 ~22,8 ms em 1080p. Detalhes, paridade visual e limitaÃ§Ãµes em Â§7.4.

- Atlas de texturas por distrito (ou por conjunto de materiais) e um material por atlas.
- VariaÃ§Ã£o por vertex color, UV offset ou texture array em vez de um material por variaÃ§Ã£o.
- Se o pipeline de arte nÃ£o puder ser refeito agora, reduzir ao menos para a faixa de ~5k
  (dedup por image-set) e reavaliar â€” provavelmente ainda insuficiente para 60 fps.
- Preservar paridade visual; validar com screenshots lado a lado.

**Gate:** < 100 materiais e < 200 texturas na cena final; 60 fps em 1080p na RTX 3060 (ou meta
acordada); startup < 30 s.

### Fase 3 â€” OtimizaÃ§Ãµes de engine (se necessÃ¡rio apÃ³s a Fase 2)

- Cache de shader por assinatura de node tree, nÃ£o por ponteiro de material, para que materiais
  com a mesma estrutura compartilhem o shader compilado.
- InicializaÃ§Ã£o preguiÃ§osa de materiais/texturas: nÃ£o processar 14,6k materiais antes do
  primeiro frame; inicializar no primeiro uso visÃ­vel, com fila e progresso.
- Substituir as buscas lineares O(NÂ²) de `FindBucket` e `GetMeshMaterialBlenderIndex` por mapas
  hash; adicionar timestamps de startup.
- Batch de draw groups por material entre objetos; reduzir binds e chamadas.
- Dedup de texturas por hash + bindless/texture array, se o backend permitir.
- Perfil de culling por display array para evitar submeter grupos fora da cÃ¢mera.

**Gate:** perfil mostra queda de draw groups/tempo de CPU; sem regressÃ£o visual; A/B com/sem cada
mudanÃ§a.

### Fase 4 â€” ValidaÃ§Ã£o e aceite

- Medir 3 repetiÃ§Ãµes de 600 frames com warm-up em 1080p, vsync OFF, na RTX 3060.
- Comparar com o baseline de 3 fps e com o controle de 1 material.
- Registrar JSONL, screenshots e fingerprints em `areatest_tmp/perf_gpu/out/`.
- Atualizar `docs/RESULTADOS_PERFORMANCE_GPU.md` com os nÃºmeros.

## 7. ValidaÃ§Ã£o A/B (Fase 0)

Cenas a construir a partir do City Sample, todas com a mesma cÃ¢mera, Sol, mundo e configuraÃ§Ã£o
EEVEE:

| Cena | Geometria | Materiais | Objetivo |
|---|---|---|---|
| `city_1mat.blend` | 10 meshes avaliados (GN aplicado), 2,2M tris | 1 material compartilhado | Prova que 2,2M tris nÃ£o sÃ£o o problema |
| `city_14kmat.blend` | mesmos 10 meshes, sem GN | 14,6k materiais originais | Isola o custo de materiais |
| `cube_3m_1mat.blend` | cubo subdividido, 3M+ tris | 1 material | Controle jÃ¡ existente |
| `city_1mat_rt_off.blend` | igual a `city_1mat` | 1 material, RT/Fast GI off | Mede o teto dos knobs EEVEE |

MÃ©tricas por cena:
- tempo de carga atÃ© o primeiro frame;
- fps e frametime p50/p95;
- draw groups, materiais, texturas, triÃ¢ngulos;
- VRAM e tempo de bind/compilaÃ§Ã£o de shader (se disponÃ­vel no perfil);
- estabilidade (sem crash/travamento).

Comandos de referÃªncia (ajustar caminhos se necessÃ¡rio):

```powershell
# Auditoria estÃ¡tica da cena
& "K:\Blitz-Engine\build_windows_Release_x64_vc17_Release\bin\Release\blender.exe" `
  --background "K:\Blitz-Engine\samples\City Sample.blend" `
  --python "C:\Users\alexa\AppData\Local\Temp\opencode\dump_city4.py"

# Player standalone: opÃ§Ãµes ANTES do .blend
$env:BGE_RENDER_PROFILE = "1"
$env:BGE_GPU_PROFILE = "1"
$env:BGE_RENDER_AHEAD = "0"   # remove o async do render-ahead para medir frames sÃ­ncronos
& "K:\Blitz-Engine\build_windows_Release_x64_vc17_Release\bin\Release\blitzplayer_city.exe" `
  --gpu-vsync off `
  -p "C:\Users\alexa\AppData\Local\Temp\opencode\city_mainloop2.py" `
  "K:\Blitz-Engine\samples\City Sample.blend"
```

O player standalone abre uma janela; para mediÃ§Ãµes de fps, mantenha-a visÃ­vel e em primeiro
plano. O `dt_ms` do `NextFrame()` nÃ£o Ã© confiÃ¡vel quando o render-ahead estÃ¡ ligado ou quando a
janela estÃ¡ ocluÃ­da; use `logic.getAverageFrameRate()`/`BGE_RENDER_PROFILE` para o nÃºmero final.
Se o player nÃ£o chegar ao main loop, rodar com `--debug`/log e verificar o Event Viewer.

### 7.1 Resultados A/B apÃ³s a correÃ§Ã£o de UV

MÃ©todo: `city_mainloop4.py` com `logic.setUseExternalClock(True)` e avanÃ§o manual de 1/60 s por
chamada, `BGE_RENDER_AHEAD=0`, janela visÃ­vel em 1280Ã—720, vsync off. Assim cada
`logic.NextFrame()` executa exatamente um frame, sem o loop apertado cair no caminho de
`times.frames == 0`. Rodada Ãºnica por fixture; ainda faltam 3 repetiÃ§Ãµes.

| Fixture | ConteÃºdo | Frame p50 | Frame p95 | Leitura |
|---|---|---:|---:|---|
| `city_1mat_nowd.blend` | 10 meshes / 1 material | **6,04 ms** | 9,79 ms | ~166 fps nos frames renderizados |
| `city_14kmat_nowd.blend` | 10 meshes / **14.614 materiais** | **207,99 ms** | 219,16 ms | **~4,8 fps** nos frames renderizados |
| `city_one_1mat_min.blend` | 1 mesh / 1 material | ~0,02 s de parede | â€” | Startup rÃ¡pido; sem pico grande |
| `city_one_14kmat.blend` | 1 mesh / 853 materiais | 11,74 ms | 15,79 ms | ~85 fps; custo por material visÃ­vel |
| `city_1mat.blend` (com drivers) | 10 meshes / 1 material | â€” | â€” | O crash `0xc0000005` anterior nÃ£o se repetiu |

O A/B confirma a hipÃ³tese principal: **mesma geometria de 2,2M tris**, 1 material â‰ˆ 6 ms/frame
vs. 14.614 materiais â‰ˆ 208 ms/frame â€” ~34Ã— mais lento. O gargalo Ã© material/draw group, nÃ£o
triÃ¢ngulo. O log do player tambÃ©m emite centenas de avisos
`has no vertices for material ... It introduces performance decrease for empty render`, indicando
que muitos slots de material nÃ£o tÃªm vÃ©rtices no mesh e ainda assim ganham display array/bucket.
Isso Ã© um alvo de otimizaÃ§Ã£o de engine (nÃ£o criar bucket para material vazio) alÃ©m da
consolidaÃ§Ã£o de materiais/texturas.

A mÃ©dia de `engine_fps` ainda Ã© contaminada pelo primeiro frame e pelo aquecimento; usar
p50/p95 dos frames renderizados como referÃªncia atÃ© repetir o teste com o perfil de GPU.

### 7.2 Resultados apÃ³s as otimizaÃ§Ãµes de engine (2026-12-13)

MÃ©todo: `city_smoke.py`, mesmo harness de clock externo (`logic.setUseExternalClock(True)`,
1/60 s por `NextFrame`), `BGE_RENDER_AHEAD=0`, janela visÃ­vel em 1280Ã—720, vsync off, build
Release do `blenderplayer` com as mudanÃ§as do ApÃªndice B. Rodada Ãºnica de smoke
(5 frames de warm-up + 15 medidos); nÃ£o substitui as 3 repetiÃ§Ãµes formais da Fase 4.

| Cena | ConteÃºdo | Frame p50 | Leitura |
|---|---|---:|---|
| `City Sample.blend` (original) | 13 objetos / **2.887 materiais usados** | **80,8 ms** | ~12,4 fps; **0 warnings** de material vazio (antes 480); sem crash |
| `city_14kmat_nowd.blend` | 10 meshes / 14.614 materiais, todos usados | 213,4 ms | Inalterado â€” confirma que material/draw group domina |
| `city_one_14kmat.blend` | 1 mesh / 852 materiais | ~15,4 ms | Sem regressÃ£o |

ObservaÃ§Ãµes:
- O ganho na cena original vem de **nÃ£o criar** buckets/display arrays para os ~11,7k slots sem
  faces e de **corrigir** os 480 materiais que ficavam vazios por causa do cache global de
  vÃ©rtices. A geometria passou a ser atribuÃ­da ao display array correto (sem Ã­ndices
  cruzados).
- A fixture `city_14kmat_nowd` usa todos os 14.614 materiais de propÃ³sito; ela **nÃ£o** melhora
  com as otimizaÃ§Ãµes de bucket vazio. Ã‰ a evidÃªncia de que a Fase 2 (atlas/dedup para < 100
  materiais) continua obrigatÃ³ria para 60 fps.
- `city_shot.py` gerou um screenshot do player da cena original apÃ³s as mudanÃ§as; a cena
  (praia, farol, skyline, vegetaÃ§Ã£o) renderiza sem artefatos grosseiros de geometria.
- O tempo total do processo da cena original caiu para ~17,9 s neste smoke (inclui carga,
  avaliaÃ§Ã£o de Geometry Nodes e inicializaÃ§Ã£o de GPU); medir startup de forma isolada com
  timestamps ainda Ã© necessÃ¡rio para a Fase 0/4.

### 7.3 Startup instrumentado e A/B 3Ã— (2026-12-13)

InstrumentaÃ§Ã£o adicionada em `BL_StartupProfiler.h` (gate `BGE_STARTUP_PROFILE`, sem custo quando
desligada): mede `ConvertScene`, `BL_ConvertMesh`, criaÃ§Ã£o de material/bucket, `OnConstruction` e
o primeiro frame renderizado. Rodada Ãºnica por cena, 1280Ã—720, vsync off, `BGE_RENDER_AHEAD=0`:

| Cena | `ConvertScene` | `BL_ConvertMesh` | criaÃ§Ã£o material | `OnConstruction` | **1Âº frame** |
|---|---:|---:|---:|---:|---:|
| `City Sample.blend` (2,9k mat) | 3.010â€“3.216 ms | 1.245â€“1.370 ms | 2,1â€“2,9 ms | 1,4â€“1,5 ms | **5,58â€“6,00 s** |
| `city_phase1.blend` (2.917 mat) | 2.962 ms | 1.218 ms | 2,1 ms | 1,5 ms | 5,90 s |
| `city_1mat_nowd.blend` (1 mat) | 3.361 ms | 1.456 ms | 0,0 ms | 0,0 ms | **1,47 s** |
| `city_14kmat_nowd.blend` (14.604 mat) | 3.279 ms | 1.374 ms | 8,4 ms | 4,1 ms | **12,42 s** |

Leitura:
- A criaÃ§Ã£o de material no conversor Ã© **desprezÃvel** (2â€“8 ms). O custo por material estÃ¡ no
  **primeiro frame** (compilaÃ§Ã£o de shader + upload/preparaÃ§Ã£o de texturas na GPU): ~1,2 ms por
  material em 5k e ~0,85 ms por material em 14,6k. `OnConstruction` sÃ³ faz `InitTextures` e nÃ£o
  captura esse custo.
- `BL_ConvertMesh` (~1,2â€“1,5 s) Ã© dominado por tangentes + `AddVertex`, nÃ£o por material.
- O primeiro frame Ã© o maior componente do startup (1,5 s com 1 material â†’ 12,4 s com 14,6k),
  o que reforÃ§a as aÃ§Ãµes de Fase 3: cache de shader por assinatura e inicializaÃ§Ã£o preguiÃ§osa.
- A cena deduplicada jÃ¡ atende o gate de startup < 30 s (~9â€“10 s atÃ© o 1Âº frame) e fica em
  ~12â€“13 fps; 60 fps continua exigindo Fase 2 (poucos materiais/draw groups).

A/B 3Ã— (`BGE_GPU_PROFILE=1`, 5 warm-up + 15 frames medidos por rodada):

| Cena | p50 por rodada | p95 | media | materiais |
|---|---|---:|---:|---:|
| `City Sample.blend` (dedup) | 65,8 / 75,5 / 63,8 ms | 71â€“104 ms | 36â€“48 ms | 2.887 |
| `city_phase1.blend` | 68,6 ms | 101,5 ms | 47,7 ms | 2.874 |
| `city_1mat_nowd.blend` | 4,4 ms | 9,6 ms | 3,7 ms | 1 |
| `city_14kmat_nowd.blend` | 210,5 ms | 329,2 ms | 143,5 ms | 14.604 |

ObservaÃ§Ãµes:
- A ordem de grandeza se mantÃ©m (~34â€“48Ã— entre 1 material e 14,6k; ~15Ã— entre 1 material e 2,9k).
- A distribuiÃ§Ã£o Ã© bimodal (mÃ©dia < p50), provavelmente por recompilaÃ§Ã£o/sincronizaÃ§Ã£o
  intermitente; p50/p95 sÃ£o mais confiÃ¡veis que a mÃ©dia. As 3 repetiÃ§Ãµes formais de 600 frames
  da Fase 4 ainda sÃ£o necessÃ¡rias para o nÃºmero final.
- `city_phase1.blend` (dedup por assinatura de nÃ³ + hash de bytes de imagem) reduziu
  14.614 â†’ 2.917 materiais e 5.007 â†’ 2.935 imagens; nÃ£o houve ganho perceptÃ­vel sobre a cena
  deduplicada anterior (2.944 mat), como esperado, pois a diferenÃ§a Ã© pequena.

### 7.4 Fase 2 â€” atlas source-level e resultado (2026-12-13)

O draw do jogo usa o mesh **avaliado** (`DRW_game_render_loop` sobre o depsgraph, Â§4.5). Cada distrito
Ã© um objeto com GN `Collection Info` â†’ `Realize Instances` â†’ `Merge by Distance` â†’ `Bake`
(`bake_target='PACKED'`) â†’ Output, apontando para a coleÃ§Ã£o de mesmo nome. O atlas foi aplicado
**nas malhas fonte** da coleÃ§Ã£o (nÃ£o na malha avaliada): para cada malha fonte, `city_atlas_sources.py`
adiciona as UVs `AtlasRect` (offset) e `AtlasScale` (escala), troca os materiais atlasÃ¡veis por
materiais de pÃ¡gina, remapeia `material_index`, deduplica slots e **remove o nÃ³ `Bake`**, religando
`Merge by Distance` â†’ `Group Output` para que as ediÃ§Ãµes das fontes propaguem ao vivo. O tiling Ã©
preservado no shader por `atlas_uv = fract(UVMap) * AtlasScale + AtlasRect`, com `TexImage.Vector`
ligado nesse resultado. PÃ¡ginas: simple 8192Â² Ã—2 e alpha 4096Â² Ã—1 (gutter 4 px por replicaÃ§Ã£o de
borda); materiais que nÃ£o seguem o padrÃ£o Principled (15) ficam fora do atlas.

Contagens no arquivo final `areatest_tmp/perf_gpu/out/city_atlas_final.blend` (453 MB apÃ³s purga de
Ã³rfÃ£os; o atlas sem purga tem 702 MB):

| MÃ©trica | Antes (dedup) | Depois |
|---|---:|---:|
| materiais (datablocks / usados) | 2.944 / ~2.887 | **77 / 22** |
| imagens (datablocks / referenciadas) | 2.961 / 2.958 | **91 / 89** |
| material slots usados (11 distritos) | **5.020** | **52** |
| draw groups (perfil GPU) | **20.064** | **212** |
| `draw_ms` @1080p | 61,0 | **18,8** |
| polÃ­gonos avaliados | 2.113.531 | 2.096.370 |

A/B 3Ã— em **1920Ã—1080** (5 warm-up + 15 frames medidos, `BGE_GPU_PROFILE=1`,
`BGE_RENDER_AHEAD=0`, vsync off):

| Cena | p50 por rodada | p95 | materiais usados |
|---|---|---:|---:|
| `City Sample.blend` (dedup) | 87,2 / 70,2 / 70,0 ms | 75â€“147 ms | 2.887 |
| `city_atlas_final.blend` | **22,8 / 22,4 / 23,2 ms** | 26â€“29 ms | **22** |

Em 1280Ã—720 o atlas dÃ¡ p50 â‰ˆ **14,6 ms (~68 fps)**; em 1080p p50 â‰ˆ 22,8 ms (~44 fps), ganho de
**~3,1Ã—** sobre o baseline. O perfil confirma que o gargalo deixou de ser draw group: `wait_timeline`
â‰ˆ 17,7 ms, com `draws_indirect=212` e `nodes_submitted=730`.

Paridade visual (screenshot no player, cÃ¢mera/clock/frame idÃªnticos):
- 10 dos 11 distritos ficam praticamente idÃªnticos ao baseline (diff mÃ©dio 0,0018; 215 px > 0,15 no
  recorte com LAn2 oculto). A purga de Ã³rfÃ£os Ã© **pixel-idÃªntica** ao atlas sem purga.
- **LAn2** mostra diferenÃ§a subpixel (diff mÃ©dio 0,018; sÃ³ aparece como contorno no diff amplificado),
  causada pela remoÃ§Ã£o do nÃ³ `Bake`: a geometria passa a ser reavaliada ao vivo em vez de usar o
  bake `PACKED` congelado. Ã‰ visualmente indistinguÃ­vel e Ã© o preÃ§o para o atlas propagar.
- Alternativa apply-GN (aplicar o modificador e atlasiar a malha avaliada) foi descartada: mesh grande
  (>~90k verts) corrompe no render do player (Â§4.8).

LimitaÃ§Ãµes e prÃ³ximo gate:
- O gate de contagem da Fase 2 foi atendido (<100 materiais, <200 texturas), mas o de **60 fps em
  1080p** nÃ£o: agora o custo Ã© raster/fill + passes EEVEE (GPU-bound), nÃ£o mais draw groups.
- Fechar a lacuna restante exige Fase 3 (settings de render/passes EEVEE, TAA/RT, ou engine) ou
  aceitar a meta de 720p60.

## 7.5 Fase 3a — A/B de knobs de render em 1080p (2026-12-14)

Pergunta de §7.4: 1080p60 é alcançável só com settings de render, sem mudança de engine?
Método: variantes de `city_atlas_final.blend` mudando apenas settings EEVEE e fixando a resolução
(o arquivo tem 1080×1350 @ 300%; cada variante gravou 1920×1080 @ 100%). Mesmo harness de clock
externo (`city_smoke_param.py`, WARMUP=10, MEASURE=45, `BGE_RENDER_AHEAD=0`, vsync off, janela
visível), `blenderplayer.exe` de 13/dez 20:45 (`blitzplayer_city.exe` estava defasado desde
12/dez e foi recopiado a partir dele). Settings base da cena final: TAA 64, raytracing SCREEN,
Fast GI, sombras 0,9.

| Variante | Frame p50 | Frame p95 | ~fps (p50) |
|---|---:|---:|---:|
| baseline (RT + Fast GI + TAA 64) | 15,7 ms | 22,3 ms | 64 |
| RT off + Fast GI off | 12,6 ms | 21,4 ms | 79 |
| TAA 8 (RT on) | 15,9 ms | 24,4 ms | 63 |
| RT off + Fast GI off + TAA 8 | **12,2 ms** | **14,0 ms** | **82** |

Leitura:
- RT SCREEN + Fast GI custam ~3 ms/frame (~20% do orçamento): é a alavanca principal. TAA 64→8
  sozinho não move o p50; combinado com RT off, estabiliza a cauda (p95 21,4 → 14,0 ms).
- As quatro células formam um fatorial 2×2 coerente (RT-off ≈ 12,2–12,6 ms; RT-on ≈ 15,7–15,9 ms),
  o que funciona como réplica interna das duas configurações principais.
- Com RT/Fast GI off e TAA 8, 1080p fica em p50 12,2 ms / p95 14,0 ms — **dentro do orçamento de
  60 fps (16,7 ms)**, inclusive na cauda. A saída "aceitar 720p60" de §7.4 deixa de ser necessária
  se a perda visual de RT/Fast GI for aceita; falta registrar a paridade visual (screenshots A/B).
- O baseline desta sessão (15,7 ms) é melhor que os 22,8 ms de §7.4: sessões diferentes (estado do
  driver/termal/foco da janela) — comparações válidas são apenas dentro da mesma sessão.
- Caveat de diagnóstico: `wait_timeline` do `BGE_GPU_PROFILE` não se comportou como indicador
  limpo de GPU-bound neste harness (RT-off mostrou wait maior com frame menor); a decisão aqui é
  empírica (A/B de orçamento), não por telemetria. O "GPU-bound" afirmado em §7.4 fica sem
  confirmação direta.

Artefatos: variantes em `areatest_tmp/perf_gpu/out/city_atlas_{1080,rt_off,taa8,low}.blend`;
logs/JSON em `Temp/opencode/smoke_atlas_*.{out,log,json}`.

## 7.6 Diagnóstico do custo residual de materiais (2026-12-14)

Cena: `samples/City Sample.blend` salva pelo usuário com sombras OFF, raytracing OFF,
compositor OFF (Fast GI e TAA 64 ainda ON), 1920×1080. Medições em player standalone
(`blenderplayer.exe` 13/dez, clock externo, `BGE_RENDER_AHEAD=0`, vsync off, 10+45 frames).

**Resultado:** p50 ≈ 38 ms/frame (~26 fps). O perfil GPU por frame mostra:

| Métrica | Cena 2,9k mat (10.034 draw groups) | Cena atlas (212 draw groups) |
|---|---:|---:|
| `render_graph_build` | 1,2–2,2 ms | 0,07 ms |
| `render_graph_record` | 5,2–6,7 ms | 0,5–1,0 ms |
| `drw_ms.draw` (CPU submit) | 14,0–15,8 ms | 9,2–9,3 ms |
| `wait_for_submission` | 7,3–10,0 ms | 0,12 ms |
| `wait_timeline` | **0,0 ms** | 8,3 ms |

Leitura:
- Com milhares de materiais, o frame fica **limitado pela submissão de draws na CPU**
  (build+record+draw ≈ 21–23 ms para ~10 mil draw groups) e a GPU fica ociosa esperando
  (`wait_timeline` = 0). É o oposto da cena atlas (212 groups), onde a submissão é desprezível
  e o custo é raster real (`wait_timeline` 8,3 ms).
- Os ~10.034 draw groups vêm de ~2.887 materiais com faces × **~3,5 passes** por material.
  Fast GI OFF **não** reduz os draws (10.034 → 10.034) e TAA 64→1 também não — os passes
  restantes (sombras/RT desligados) são estruturais (prepass de profundidade + passes internos
  do EEVEE Next por material). Reduzir draws exige atacar o multiplicador de passes ou o número
  de materiais, não knobs de qualidade.
- Estimativa de custo: ~2,2 µs de CPU por draw group (build+record+draw); com 2,2M tris o custo
  de raster GPU por si só seria pequeno — o cubo de 3M tris/1 material segue como controle.

Consequência para o plano:
- A correção estrutural da amostra continua sendo a Fase 2 (atlas, 22 materiais): leva a cena
  ao regime GPU-bound, onde os knobs de render (§7.5) fecham 1080p60.
- Se a engine precisar suportar nativamente milhares de materiais (Fase 3b), os alvos são, em
  ordem: (1) telemetria de draws por pass para confirmar os ~3,5 passes; (2) eliminar prepass
  para materiais opacos que não usam alpha-clip; (3) batching/instancing de display arrays com
  mesmo shader+textura. Dedup de shader por assinatura reduz troca de PSO, mas **não** ataca o
  custo de submissão dominante aqui.

Artefatos: `smoke_city_user_cfg.*` (config do usuário), `smoke_city_nofastgi.*`,
`smoke_city_taa1.*`, variante `out/city_usercfg_nofastgi.blend` e `out/city_usercfg_taa1.blend`.

## 7.7 Decomposição por pass de render (2026-12-14)

Telemetria nova: campo `pass_groups` no `cpu_frame` (atribuição de draw groups por pass via
`GPUPerfPassLabel` em `GPU_timestamp`, labels nos submits do EEVEE; Apêndice B). Medição na
config do usuário (`city_usercfg_nofastgi.blend`, 2,9k materiais, sombras/RT/FastGI off):

| Pass | Draw groups p50/frame | Observação |
|---|---:|---|
| `prepass` | 5.015 | profundidade/normal/motion por material (`Prepass::render`, eevee_pipeline.cc:384) |
| `df.gbuffer` | 5.019 | gbuffer deferred por material |
| `<unattributed>` | 0 | conta fechada: 5.015 + 5.019 = 10.034 ✓ |

Leitura:
- **A geometria da cidade inteira é submetida 2× por frame** (prepass + gbuffer), ~1,74 grupos
  por material por pass (materiais double-sided geram 2 sub-passes). O multiplicador "~3,5
  passes" de §7.6 era na verdade 2 passes × ~1,74 sub-passes de dupla-face.
- O prepass alimenta raytracing (profundidade), motion vectors (TAA) e normais. Com RT off ele
  continua custando metade da submissão — não há knob que o desligue.
- Custo estimado do prepass: ~metade dos ~22 ms de CPU de submissão (build+record+draw) +
  ~metade do `wait_for_submission`. Eliminar/skipar o prepass quando RT off + câmera estática +
  TAA off seria o ganho de engine de maior valor para cenas com milhares de materiais;
  merge de prepass no gbuffer é mudança arquitetural maior (early-z é a razão do pass separado).
- A cena atlas sofre o mesmo 2× proporcional (212 ≈ 106 + 106), mas com 22 materiais o custo
  absoluto é desprezível — reforça que atlas continua sendo a correção estrutural da amostra.

## 7.8 Fase 3b (2/3) — skip de prepass (2026-12-15)

Gate novo `DeferredLayer::prepass_required()` (eevee_pipeline.cc): o prepass só é submetido
se algum consumidor de suas saídas estiver ativo — `use_raytracing_` (profundidade/normal/
motion p/ RT + Fast GI), `sampling.sample_count() > 1` (acúmulo TAA do film), `motion_blur`,
`use_shadow_denoise_ && shadows.enabled()` (reprojeção temporal do denoise) e o render pass
de AO (normais do prepass). Com o skip, o stencil do depth-stencil compartilhado (tag de
thickness-from-shadow) é limpo no framebuffer do gbuffer — mesmo attachment de profundidade —
e o `clear_aovs_ps_` continua submetido.

Ajuste durante a validação: a cena tem `shadow_use_denoise=True`, que bloqueava o skip mesmo
com sombras off. O gate agora exige `shadows.enabled()`: com sombras off o temporal pass do
denoise não tem sinal para denoizar e cai no fallback de reset de histórico sobre o velocity
limpo (`VELOCITY_INVALID`).

Resultados (mesma sessão, `city_usercfg_taa1` = RT/sombras/Fast GI off + TAA 1):

| Config | Draw groups p50 | Frame p50 | Submissão draw CPU |
|---|---:|---:|---:|
| TAA 1, baseline com prepass | 10.034 | 36,4 ms | 13,2 ms |
| TAA 1, **skip ativo** | **5.019** | **28,0 ms** | **7,5 ms** |
| TAA 64, regressão (skip bloqueado pelo gate) | 10.034 | 35,8 ms | 13,2 ms |

Leitura:
- Draw groups exatamente pela metade (−5.015), frame p50 −23% (36,4 → 28,0 ms), submissão de
  draws na CPU 13,2 → 7,5 ms. Sem regressão no caminho com TAA (35,8 ms ≈ 36,2 ms anteriores).
- O custo restante (28 ms) segue concentrado no gbuffer (~5k draws: record 4,1 ms + draw
  7,5 ms + `wait_for_submission` 5,5 ms; `wait_timeline` = 0, ainda CPU-bound) — o próximo
  alvo continua sendo o número de materiais (atlas) ou batching de display arrays.
- **Pendente:** paridade visual do skip (screenshot A/B com/sem, câmera parada e em movimento).
  → **Resolvido (2026-12-15): DIVERGENTE, skip rejeitado — §7.9.**

## 7.9 Fase 3b (2/3) — REJEITADA: paridade visual do skip de prepass (2026-12-15)

O A/B de screenshots pendente em §7.8 foi executado e o skip de prepass **rejeitado**:
a geometria opaca some da imagem quando o prepass é pulado. Os ganhos de §7.8
(10.034 → 5.019 draws, p50 36,4 → 28,0 ms) mediam um pipeline que descartava metade
dos draws na profundidade e renderizava só background.

**Método:** harness `areatest_tmp/perf_gpu/ab_prepass_parity.py` + `run_bench.py`
com `BGE_BENCH_SHOTS`; override de teste `BGE_FORCE_PREPASS=1` no gate (mesma cena,
mesmo binário, só o prepass forçado/livre). Cena `city_usercfg_taa1_bench.blend`
(2,9k materiais, RT/sombras/Fast GI off, TAA 1), trajetos still e rottrans, 3
capturas por trajeto, comparação pixel a pixel (byte + diff máxima/média por canal).

**Evidência (3 rodadas A/B):**

| Rodada | Causa encontrada | Resultado still (f0150) |
|---|---|---|
| r1 (skip do commit) | Geometria some: `df.gbuffer` e `fwd.opaque` usam `DRW_STATE_DEPTH_EQUAL` contra a profundidade do prepass; sem prepass, tudo falha no depth test | max 145, ~20% dos pixels ≥16 |
| r2 (fix denoise gate) | O denoise de sombras (`shd.temporal`+`shd.atrous*`) também lia `depth_tx`/`vector_tx` com sombras off (`denoise_synced_ = use_shadow_denoise_` ignorava `shadows.enabled()`) | idêntico ao r1 — não era a causa principal |
| r3 (gbuffer/fwd em `LEQUAL`+`WRITE_DEPTH`) | O caminho normal **regrediu** (a duna mudou de iluminação no braço com prepass: rejeição de fragmentos em `LEQUAL` por diferenças de rasterização) | inválido como A/B |

**Conclusão:** o prepass é dependência estrutural do pipeline EEVEE Next (contrato
`DEPTH_EQUAL` gbuffer/forward + stencil do `StencilClassify`), não uma otimização
early-z removível por gate de consumidores. O gate e o ramo de skip foram removidos
(`DeferredLayer::prepass_required()` deletado; comentário de rejeição no render()).
O §7.7 já antecipava que "merge de prepass no gbuffer é mudança arquitetural maior".

**Subproduto ADOTADO:** fix do denoise — `denoise_synced_ = use_shadow_denoise_ &&
inst_.shadows.enabled()` (`eevee_pipeline.cc`). Com sombras off o denoise não tem
sinal (afirmação do próprio gate) e agora não roda: ~1,2 ms de GPU (`shd.*` sumiram
do GPU profile) + submissão economizados por frame nessa configuração.

**Validação pós-rejeição (binário novo, cena original `city_usercfg_taa1.blend`):**
- Paridade byte a byte com o pipeline commitado (braço force r2 = prepass + EQUAL +
  denoise off): 5/5 screenshots idênticos, still e rottrans.
- `pass_groups` de volta a 5.015 prepass + 5.019 gbuffer (TAA 1 e TAA 64).
- Smoke (5 warm + 15 medidos, 1280×720, 2 reps): TAA 1 p50 34,6/34,7 ms (vs 36,4 ms
  de §7.8, −1,7 ms do denoise removido); TAA 64 p50 36,5/35,6 ms (vs 35,8 ms, sem
  regressão).
- Diferença residual vs binário commitado com denoise on (r1): still ≤ 3 LSB sem
  pixels ≥ 4; rottrans mean 0,6 (o a-trous filtrava radiância lisa — sem sinal).

**Decisão:** Fase 3b (2/3) **rejeitada**; fix do denoise **adotado**. Próximo alvo
de engine para cenas com milhares de materiais continua sendo o (3/3): batching/
instancing de display arrays com mesmo shader+textura (§7.6).

## 7.10 Fase 3b (3/3) — Merge de prepass por faixas contíguas de materiais (2026-12-16)

Objetivo: reduzir a submissão de draws do prepass sem pular o pass (§7.9) e sem alterar o
gbuffer. Para materiais opacos "plain" (deferred, sem transparência, sem refração de tela,
sem raycast, sem displacement real e não volume-only), o próprio EEVEE já substitui o shader
do prepass pelo shader default de superfície (`eevee_shader.cc:1571`), que escreve apenas
normal, object_id e velocity (`eevee_surf_depth.bsl.hh`). Logo, todos esses materiais podem
ser desenhados no mesmo sub-pass de prepass.

**Diagnóstico da primeira tentativa (interrompida em 15/dez):** um gate "tudo ou nada" por
objeto não reduziu nenhum draw (10.034). O log `BGE_PREPASS_MERGE_DEBUG=1` mostrou duas
causas: (1) `VelocityModule::object_has_velocity()` retorna `true` incondicionalmente no
código atual, então todos os objetos usam o bucket `Moving`; (2) cada distrito tem ~8–12% dos
slots com `Transparent BSDF`/refração (vidros), o que reprovava o objeto inteiro. Além disso,
`DrawMultiBuf::append_draw` agrupa por `(sub_pass, batch)`, então reutilizar o mesmo sub-pass
com batches por material não reduz `group_count_`.

**Solução implementada:**
- Classificador por slot em `SyncModule::sync_mesh` (`eevee_sync.cc`), agrupando slots
  consecutivos elegíveis com o mesmo backface culling em faixas `[first_mat, last_mat]`.
- Novo cache `DRW_mesh_batch_cache_get_surface_material_range` (`draw_cache_impl_mesh.cc`):
  cria um `Batch` com sub-range do IBO combinado (`GPU_indexbuf_create_subrange`) compartilhando
  os mesmos VBOs, invalidado junto com o `MeshBatchCache`. Na cena da cidade, 5.017 slots
  elegíveis viram **341 faixas** (4.426 slots mesclados).
- Buckets `Merged` em `DeferredLayer` para os dois modos: `MAT_PIPE_PREPASS_DEFERRED` e
  `MAT_PIPE_PREPASS_DEFERRED_VELOCITY`, usando o shader default de superfície.
- Gate de A/B: `BGE_PREPASS_MERGE=0` desliga o merge (ligado por padrão).

**Resultados A/B (mesma sessão, `city_usercfg_taa1_bench.blend`, 1280×720, 60 warm-up +
180 frames, `BGE_GPU_PROFILE=1`):**

| Métrica | Sem merge (`BGE_PREPASS_MERGE=0`) | Com merge (padrão) | Ganho |
|---|---:|---:|---:|
| Draw groups `prepass` (mediana) | 5.015 | **907** | **−82%** |
| Draw groups totais (mediana) | 10.034 | **5.926** | −41% |
| Frame GPU p50 (still / rottrans) | 36,14 / 36,95 ms | **30,28 / 29,05 ms** | **−6,8 ms (~18%)** |
| `render_graph_record` (média) | 5,19–5,50 ms | 4,34–4,57 ms | −0,9 ms |
| Regressão TAA 64 (`gpu_total` p50) | 49,87 ms | **43,17 ms** | −6,7 ms |
| Regressão atlas 1080p (22 mat, `city_atlas_low`) | ~15,5–16,7 ms (frames renderizados) | ~16,7 ms (sem regressão; wall 5,68 s → 5,37 s) | neutro |

**Paridade visual:**
- Câmera parada (`run_bench.py` `still`): f0060 **byte-idêntico**; f0150 **≤ 1 LSB** (diff
  médio 0,0055, zero pixels ≥ 4).
- Câmera em movimento (`rottrans`): posições de câmera idênticas nos logs; o diff maior em
  f0150 (média 3,18) é apenas deslocamento de 1 frame na captura assíncrona do backbuffer
  durante movimento (bordas de prédios/vegetação). Com câmera estabilizada após movimento
  (`fixed_step_shots.py`, f0130), a diferença cai para média **0,006/255** e apenas **9 pixels
  ≥ 16 em 921.600** (faíscas isoladas de silhueta por interpolação de profundidade no novo
  agrupamento de IBO). Sem artefatos de geometria ou materiais incorretos.

**Leitura:** o merge ataca com segurança metade da submissão (prepass) em cenas com milhares
de materiais opacos, sem mudar a imagem. O gbuffer continua com ~5.019 draws porque cada
material avalia seu próprio node tree — reforçando que o atlas (22 materiais, §7.4) segue
sendo a correção estrutural da amostra.

Artefatos: `areatest_tmp/perf_gpu/run_f3b3_parity.sh`, `fixed_step_shots.py`,
`out/f3b3_v2_{merge,nomerge}/`, `out/f3b3_fixed_{merge,nomerge}/` e `out/reg_taa64_{on,off}/`.



## 8. Arquivos e pontos de cÃ³digo


| Caminho | Papel |
|---|---|
| `samples/City Sample.blend` | Cena alvo (560 MB; 21.114 objetos; 12 visÃ­veis). |
| `source/gameengine/Converter/BL_DataConversion.cpp:340` | `BL_ConvertMesh`: converte malha avaliada, materiais e triÃ¢ngulos. |
| `source/gameengine/Converter/BL_DataConversion.cpp:382` | Lookup da UV ativa; usava `index_of()` (loop infinito se ausente), corrigido para `index_of_try()`. |
| `source/gameengine/Converter/BL_DataConversion.cpp:449` | PrÃ©-passe que marca slots usados e converte sÃ³ materiais referenciados (2026-12-13). |
| `source/gameengine/Converter/BL_DataConversion.cpp:499` | Loop de triÃ¢ngulos sem cache global de vÃ©rtices; resolve por `AddVertex`/display array (2026-12-13). |
| `source/gameengine/Converter/BL_DataConversion.cpp:304` | `BL_material_from_mesh`: cria/reutiliza material e bucket. |
| `source/gameengine/Converter/BL_DataConversion.cpp:1303` | `SETLOOPER`: itera apenas o view layer ativo. |
| `source/gameengine/Rasterizer/RAS_BucketManager.cpp:54` | `FindBucket`: agora via `std::unordered_map` (O(1)); antes busca linear (O(NÂ²)). |
| `source/gameengine/Rasterizer/RAS_MeshObject.cpp:90` | `GetMeshMaterialBlenderIndex`: agora via `std::unordered_map`; antes busca linear. |
| `source/gameengine/Rasterizer/RAS_MeshObject.cpp:116` | `AddMaterial`: cria `RAS_MeshMaterial`/display array por slot e popula o mapa de Ã­ndices. |
| `source/blender/blenlib/tests/BLI_vector_set_test.cc` | Teste de regressÃ£o `IndexTryMissingStringRefNull` para o lookup de UV ativa ausente. |
| `source/gameengine/Ketsji/KX_BlenderMaterial.cpp:104` | `OnConstruction`: inicializa texturas por material. |
| `source/gameengine/Ketsji/KX_GameObject.cpp:217` | `UpdateDepsgraphRequirement`: modifiers (GN) marcam depsgraph. |
| `source/gameengine/Ketsji/KX_GameObject.cpp:308` | `TagForTransformUpdate`: sÃ³ tagueia objetos dirty. |
| `source/gameengine/Launcher/LA_Launcher.cpp:541` | `EngineMainLoop`: main loop Python antes do primeiro frame. |
| `source/gameengine/Ketsji/KX_KetsjiEngine.cpp` | `NextFrame`, instrumentaÃ§Ã£o `BGE_RENDER_PROFILE`/`BGE_GPU_PROFILE`. |
| `areatest_tmp/perf_gpu/` | Harness, cenas e scripts de benchmark existentes. |
| `areatest_tmp/perf_gpu/out/city_atlas_final.blend` | Cena final da Fase 2 (atlas source-level, 22 mat usados, 453 MB). |
| `AppData/Local/Temp/opencode/city_atlas_sources.py` | Gerador do atlas source-level (coleÃ§Ãµes â†’ pÃ¡ginas â†’ UV2/UV3 â†’ remove `Bake`). |
| `AppData/Local/Temp/opencode/city_slots.py` | Auditoria de slots/UVs do mesh avaliado (valida 5.020 â†’ 52). |
| `AppData/Local/Temp/opencode/city_atlasgen.py` | Variante apply-GN (descartada; corrompe mesh grande no player). |
| `docs/RESULTADOS_PERFORMANCE_GPU.md` | Onde registrar os resultados medidos. |

## 9. Riscos e decisÃµes abertas

- **Asset vs. engine:** a correÃ§Ã£o principal provavelmente Ã© de asset (atlas/dedup). Uma
  correÃ§Ã£o sÃ³ de engine pode nÃ£o ser suficiente para 14,6k materiais.
- **Amostra de cidade:** refazer materiais/texturas Ã© trabalhoso e pode alterar a aparÃªncia.
  Definir se o objetivo Ã© otimizar a amostra ou apenas diagnosticar o limite da engine.
- **Player embutido vs. standalone:** a cena original foi validada no player standalone
  (2026-12-13) e chegou ao main loop em ~18 s de processo total, sem crash. O nÃºmero original
  de "3 fps" ainda precisa ser reatribuÃ­do ao contexto (embutido/1080p) para comparaÃ§Ã£o formal.
- **Travamento/crash do player:** resolvido o loop de `VectorSet::index_of` em `BL_ConvertMesh`
  (Â§4.8). O City Sample original com drivers foi executado no player standalone com sucesso em
  2026-12-13 (Â§7.2).
- **Arquivo grande:** o `.blend` de 560 MB nÃ£o deve ser commitado; usar cÃ³pias de teste em
  `areatest_tmp/`.

## 10. PrÃ³ximos passos imediatos

- [ ] Confirmar o contexto exato da mediÃ§Ã£o de 3 fps (embutido/standalone, resoluÃ§Ã£o, vsync).
- [x] Criar `city_1mat.blend` e `city_14kmat.blend` (seÃ§Ã£o 7), alÃ©m das fixtures por distrito.
- [x] Confirmar se o player trava ou crasha antes do main loop: era o loop de `index_of` em
      `BL_ConvertMesh`; corrigido e recompilado.
- [x] Ajustar o harness para medir fps real (clock externo, `BGE_RENDER_AHEAD=0`, janela visÃ­vel).
- [x] Rodar A/B de startup/fps e registrar os nÃºmeros: 1 mat â‰ˆ 6,04 ms vs. 14.614 mats â‰ˆ
      207,99 ms (p50).
- [x] Implementar otimizaÃ§Ã£o de engine de baixo risco: nÃ£o criar bucket/display array para
      material sem faces/vÃ©rtices (prÃ©-passe de slots usados). Feito em 2026-12-13 (Â§4.9, Â§7.2).
- [x] Corrigir o cache global de vÃ©rtices entre materiais, que deixava 480 display arrays vazios
      e Ã­ndices cruzados. Feito em 2026-12-13 (Â§4.9, Â§7.2).
- [x] Substituir as buscas lineares de `FindBucket`/`GetMeshMaterialBlenderIndex` por mapas hash.
      Feito em 2026-12-13 (ApÃªndice B).
- [x] Adicionar teste de regressÃ£o para o lookup de UV ativa ausente (`index_of_try` com
      `StringRefNull`); `BLI_test` passa em `vector_set.IndexTry*`.
- [x] Rodar o City Sample original no player standalone: chega ao main loop, sem crash, 0
      warnings de material vazio (Â§7.2).
- [x] Repetir o A/B 3Ã— e registrar p50/p95 com o perfil de GPU (`BGE_RENDER_PROFILE`/`BGE_GPU_PROFILE`).
      3Ã— na cena deduplicada e 1Ã— nas fixtures de controle; ordem de grandeza estÃ¡vel (Â§7.3).
- [x] Instrumentar startup com timestamps (`ConvertScene`, `BL_ConvertMesh`, `OnConstruction`,
      carga de texturas, primeiro frame) para isolar o ganho de startup (Â§7.3).
- [x] Fase 1 (parcial): dedup de materiais por assinatura de nÃ³ e de imagens por hash de bytes;
      `city_phase1.blend` com 2.917 materiais / 2.935 imagens (Â§7.3). Aplicar GN, remover
      coleÃ§Ãµes-fonte e recomprimir texturas continuam pendentes.
- [x] Decidir entre atlas de textura (Fase 2) e batching/lazy init de engine (Fase 3) para < 100
      materiais/draw groups. Atlas source-level escolhido e implementado (Â§7.4).
- [x] Implementar a Fase 2: 2.887 â†’ 22 materiais usados, 5.020 â†’ 52 slots, 20.064 â†’ 212 draw
      groups; p50 1080p ~22,8 ms (3,1Ã—) e 720p ~14,6 ms (Â§7.4).
- [x] Fase 3a (A/B de knobs de render em 1080p, 2026-12-14): RT SCREEN + Fast GI custam ~3 ms;
      com RT/Fast GI off + TAA 8 a cena fica em p50 12,2 ms / p95 14,0 ms — 1080p60 atingível
      sem mudança de engine (§7.5). Falta: paridade visual das variantes e validação formal
      3×600 da Fase 4.
- [x] Fase 3b (2/3): skip de prepass quando nenhum consumidor ativo (RT/TAA/motion blur/
      denoise-com-sombras/AO) — 10.034 → 5.019 draws, p50 36,4 → 28,0 ms na cena 2,9k mat
      com TAA 1; sem regressão com TAA 64 (§7.8). **REJEITADA em 2026-12-15 (§7.9):** o A/B
      de paridade visual mostrou que o gbuffer e o forward opaco usam `DRW_STATE_DEPTH_EQUAL`
      contra a profundidade do prepass — sem ele a geometria some. Gate e skip removidos;
      fix adotado: denoise de sombras não roda mais com sombras off (−1,7 ms p50, paridade
      byte a byte com o pipeline commitado).
- [x] Fase 3b (3/3): merge de prepass por faixas contíguas de materiais opacos "plain"
      (2026-12-16, §7.10): 5.017 slots elegíveis em 341 faixas; draws de prepass 5.015 → 907
      (−82%), total 10.034 → 5.926, GPU p50 −6,8 ms (~18%) na cena 2,9k mat com TAA 1 e
      −6,7 ms com TAA 64; paridade visual validada (cena parada byte-idêntica / ≤1 LSB).
      `BGE_PREPASS_MERGE=0` desliga. O gbuffer continua por material; atlas (22 mat) segue
      como correção estrutural da amostra.
- [ ] Validar com 3 repetiÃ§Ãµes formais de 600 frames em 1080p e atualizar
      `docs/RESULTADOS_PERFORMANCE_GPU.md` (checkpoint parcial jÃ¡ registrado).

## ApÃªndice A â€” Script de auditoria (referÃªncia)

Script usado para levantar triÃ¢ngulos, material slots e imagens da cena ativa:

```python
import bpy

scene = bpy.context.scene
view_layer = bpy.context.view_layer
depsgraph = bpy.context.evaluated_depsgraph_get()

total_tris = 0
total_slots = 0
mat_names = set()
img_names = set()

for obj in view_layer.objects:
    if obj.type != 'MESH':
        continue
    eval_obj = obj.evaluated_get(depsgraph)
    mesh = eval_obj.to_mesh()
    mesh.calc_loop_triangles()
    total_tris += len(mesh.loop_triangles)
    for mat in eval_obj.material_slots:
        if mat.material:
            total_slots += 1
            mat_names.add(mat.material.name)
            for node in mat.material.node_tree.nodes:
                if node.type == 'TEX_IMAGE' and node.image:
                    img_names.add(node.image.name)
    eval_obj.to_mesh_clear()

print("TRIANGLES", total_tris)
print("MATERIAL_SLOTS", total_slots)
print("UNIQUE_MATERIALS", len(mat_names))
print("UNIQUE_IMAGES", len(img_names))
```

## ApÃªndice B â€” MudanÃ§as aplicadas em 2026-12-13

Arquivos alterados (build Release de `blenderplayer` validado; `BLI_test` validado):

| Arquivo | MudanÃ§a |
|---|---|
| `source/gameengine/Converter/BL_DataConversion.cpp` | `BL_ConvertMesh` prÃ©-marca slots de material referenciados por face e sÃ³ cria material/bucket/display array para eles. Remove o cache global de vÃ©rtices e chama `AddVertex` por canto (resoluÃ§Ã£o por display array; corrige 480 materiais vazios e Ã­ndices cruzados). |
| `source/gameengine/Rasterizer/RAS_BucketManager.{h,cpp}` | `FindBucket` usa `std::unordered_map<RAS_IPolyMaterial*, RAS_MaterialBucket*>`; `RemoveMaterial` e `MergeBucketManager` mantÃªm o mapa coerente. Remove o O(NÂ²) de startup com milhares de materiais. |
| `source/gameengine/Rasterizer/RAS_MeshObject.{h,cpp}` | `GetMeshMaterialBlenderIndex`/`AddMaterial` usam `std::unordered_map` de Ã­ndice Blender â†’ `RAS_MeshMaterial`, eliminando a busca linear por material. |
| `source/blender/blenlib/tests/BLI_vector_set_test.cc` | Novo teste `vector_set.IndexTryMissingStringRefNull` cobrindo o caso da UV ativa ausente que travava `VectorSet::index_of`. |
| `source/gameengine/Converter/BL_StartupProfiler.h` | Profiler de startup gateado por `BGE_STARTUP_PROFILE`: acumula `ConvertScene`, `BL_ConvertMesh`, criaÃ§Ã£o de material, `OnConstruction` e primeiro frame; imprime resumo em stdout (2026-12-13). |
| `source/gameengine/Converter/BL_Converter.cpp` | `ConvertScene` mede o tempo total, marca o fim da conversÃ£o e imprime o resumo do startup (2026-12-13). |
| `source/gameengine/Converter/BL_DataConversion.cpp` | `BL_ConvertMesh` acumula tempo de conversÃ£o, criaÃ§Ã£o de material e `OnConstruction` no profiler (2026-12-13). |
| `source/gameengine/Launcher/LA_Launcher.cpp` | `EngineNextFrame` chama `BLStartupProfile::mark_first_frame()` após o primeiro `RenderEngine()` (2026-12-13). |
| `source/blender/gpu/GPU_timestamp.hh` + `intern/gpu_timestamp.cc` | API de atribuição de draw groups por pass (`GPUPerfPassLabel`, slots nomeados drenados por frame); novo campo `pass_groups` no `cpu_frame` (2026-12-14). |
| `source/blender/draw/intern/draw_command.cc` | `DrawMultiBuf::submit` reporta `group_count_` ao slot de pass corrente (2026-12-14). |
| `source/blender/draw/intern/draw_context.cc` | Emite `pass_groups` no JSON do `cpu_frame` (2026-12-14). |
| `source/blender/draw/engines/eevee/eevee_pipeline.cc` e módulos `eevee_*` | Labels de pass nos submits do caminho de render (prepass, fwd.*, df.*, film, shadow, volume, hiz, ao, light, velocity, rt.fast_gi) (2026-12-14). |
| `source/blender/draw/engines/eevee/eevee_pipeline.{hh,cc}` | `DeferredLayer::prepass_required()`: skip do prepass quando nenhum consumidor está ativo; stencil clear migrado para o gbuffer fb; `clear_aovs_ps_` preservado (2026-12-15). **Rejeitado e removido em 2026-12-15 (§7.9).** Em 2026-12-16 (§7.10): buckets `Merged` de prepass por classe de cull e movimento (`merged_prepass_sub_get`). |
| `source/blender/draw/engines/eevee/eevee_sync.{hh,cc}` | `sync_common_passes` aceita `skip_prepass`; `sync_mesh` classifica slots opacos "plain" e submete faixas contíguas mescladas ao prepass da camada opaca (2026-12-16). |
| `source/blender/draw/intern/draw_cache_extract.hh`, `draw_cache_impl.{hh,cpp}`, `draw_cache.{hh,cc}` | Cache de `Batch` para faixas contíguas de materiais (`MergedMaterialRange`), criados como sub-ranges do IBO combinado compartilhando os VBOs da malha (2026-12-16). |
| `source/blender/draw/engines/eevee/eevee_{motion_blur,ambient_occlusion,shadow}.hh` | Acessores públicos `enabled()` / `render_pass_enabled()` usados pelo gate do skip (2026-12-15). |

EvidÃªncia desta rodada:

- Build validado: target `blenderplayer` (`bin\Release\blenderplayer.exe`, 2026-12-13). Os smokes
  usaram esse binÃ¡rio; `blitzplayer_city.exe` Ã© uma cÃ³pia renomeada e precisa ser atualizada a
  partir dele antes do prÃ³ximo run de harness.
- `BLI_test.exe --gtest_filter=vector_set.IndexTry*` â†’ 2 testes, PASSED.
- `City Sample.blend` no `blenderplayer` standalone (1280Ã—720, vsync off, clock externo):
  13 objetos, 2.887 materiais usados, 0 warnings de material vazio (antes 480), sem crash,
  p50 â‰ˆ 80,8 ms/frame, processo completo â‰ˆ 17,9 s.
- `city_14kmat_nowd.blend`: p50 â‰ˆ 210,8 ms (inalterado; todos os 14.614 materiais sÃ£o usados de
  propÃ³sito), confirmando que a Fase 2 (atlas/dedup) Ã© o caminho para 60 fps.
- `city_one_14kmat.blend`: smoke OK, p50 â‰ˆ 15,4 ms, sem regressÃ£o.

PendÃªncias para fechar a fase: 3 repetiÃ§Ãµes formais com `BGE_RENDER_PROFILE`/`BGE_GPU_PROFILE`,
timestamps de startup isolados e decisÃ£o/implementaÃ§Ã£o da Fase 1/2 de asset.
