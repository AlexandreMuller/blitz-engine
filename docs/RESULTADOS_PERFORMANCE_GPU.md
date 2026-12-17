# Resultados — Performance GPU, Estabilidade e Escalabilidade (EEVEE/UPBGE)

> Resultados por fase do `PLANO_PERFORMANCE_GPU_ESCALABILIDADE.md`.
> Artefatos locais (JSONL brutos, traces, perfis, screenshots, fingerprints) ficam em
> `areatest_tmp/perf_gpu/out/`.

## Checkpoint Fase 4C — Authoring LOD e telemetria [PARCIAL] (2026-11-24)

**Escopo:** ferramenta local `areatest_tmp/perf_gpu/lod_authoring.py`, validação do campo
`lod_selection` com LOD ativo e correção do fechamento repetido do JSONL em `bench_tick.py`.

**Cena controlada:** cópia da City Street (`city_street_bench.blend`) com o objeto `Cube`.
Mesh avaliada base: 1.316 triângulos; níveis gerados com target final 0,5, distâncias 25/50 e
histerese 10%: 986 e 658 triângulos. O relatório do authoring não encontrou diferenças de
materiais, atributos, bounds ou flags de visibilidade.

**Validação de execução:** 3 repetições de 600 frames medidos + 120 warm-up em `still` e
`translate`, 1280×720, vsync OFF, Blender player Release, NVIDIA GeForce RTX 3060 / driver
621.24. Os 6 JSONL do controlador terminaram sem registros `error`; `gpu_dropped=0` e
`gpu_scopes_invalid=0`. Em amostras `cpu_frame`, `lod_selection` reportou nível 1
(`objects=1`, `mesh_triangles=986`) parado e nível 2 (`objects=1`, `mesh_triangles=658`) durante
translação.

**Limitação bloqueante:** o controlador encerrou após 600 frames de lógica, mas o profiler
registrou 256–558 frames renderizados por run. Apenas 136–215/600 amostras `still` e 438–466/600
amostras `translate` puderam ser correlacionadas pelo analyzer atual. O frametime de lógica e o
GPU total também divergiram, portanto os números não são um A/B válido nem evidência de ganho.
Não adotar LOD nem declarar aceite de performance com esses dados.

**Ponto de parada em 2026-11-24:** alinhar explicitamente frame lógico, câmera efetivamente
renderizada e `frame_id` GPU no harness; esse bloqueio foi fechado no checkpoint de 2026-11-26.
Os dados brutos desse primeiro lote permanecem em `areatest_tmp/perf_gpu/out/phase4c_lod/`.

## Checkpoint Fase 4C — Correlação por timestamp e matriz LOD [PARCIAL] (2026-11-26)

**Correção do harness:** removida a hipótese de que o frame de lógica `f` corresponde ao frame
GPU `f+1`. `bench_tick.py` grava `timestamp_ns` por tick e um evento `phase_end`;
`draw_context.cc` grava `frame_start_ns` monotônico por frame renderizado; ambos identificam
`clock_domain=monotonic_ns`. `analyze_bench.py` associa cada frame de render ao tick lógico mais
recente anterior, restringe os percentis GPU à fase medida e exclui frames posteriores ao marcador
de término. Arquivos antigos sem esses timestamps continuam sendo lidos, mas não recebem métricas
GPU correlacionadas.

**Validação:** build Release `blenderplayer` concluído com
`cmake --build K:\Blitz-Engine\build_windows_Release_x64_vc17_Release --target blenderplayer --config Release -- /m:4`.
Smoke real em player e fixture sintética confirmaram a associação muitos-para-um e a filtragem de
fase. Na cópia controlada da City Street com LODs, foram feitas 3 repetições por trajetória,
1280×720, vsync OFF, 120 ticks de warm-up e 600 medidos:

| Trajeto | Frames de perfil medidos/correlacionados por run | Amostras `gpu_total_ms` por run | p50 GPU total (ms) | p95 GPU total (ms) |
|---|---:|---:|---:|---:|
| still | 293–295 | 292–294 | 16,75–16,88 | 18,43–18,84 |
| translate | 579–582 | 578–581 | 8,35–8,46 | 10,40–10,51 |

Todas as seis runs terminaram com `gpu_dropped=0` e `gpu_scopes_invalid=0`. LOD selecionado nos
frames renderizados correlacionados: `still` manteve nível 1 (986 triângulos); `translate`
observou níveis 1 (986) e 2 (658). Um smoke separado, com câmera a 10 m do objeto, registrou
nível 0 (1.316 triângulos) em todos os frames medidos correlacionados. Os p50/p95 acima descrevem
trajetos diferentes e **não são um A/B nem evidência de ganho**; não houve run pareado sem LOD.
Esta matriz foi coletada antes da instrumentação adicional de 4C.2; não compare seus tempos
diretamente com os smokes posteriores de contadores.

**Validação visual 4C.3 [PARCIAL]:** em
`areatest_tmp/perf_gpu/out/phase4c_lod_visual_same_pose/`, os pares mantêm posição e orientação
final da câmera iguais; o estado inicial foi precondicionado para exercitar a histerese e manter
níveis distintos. O histórico temporal entre execuções pode variar:

| Comparação | Distância final | LOD confirmado no perfil |
|---|---:|---|
| [LOD 0](../areatest_tmp/perf_gpu/out/phase4c_lod_visual_same_pose/lod01_level0_f0120.png) × [LOD 1](../areatest_tmp/perf_gpu/out/phase4c_lod_visual_same_pose/lod01_level1_f0120.png) | 23,00 m | 1.316 × 986 triângulos |
| [LOD 1](../areatest_tmp/perf_gpu/out/phase4c_lod_visual_same_pose/lod12_level1_f0120.png) × [LOD 2](../areatest_tmp/perf_gpu/out/phase4c_lod_visual_same_pose/lod12_level2_f0120.png) | 52,25 m | 986 × 658 triângulos |

As sequências em `areatest_tmp/perf_gpu/out/phase4c_lod_transition_validated/` confirmam
transições nos dois sentidos: 1→0 a 22,5 m, 0→1 a 27,5 m, 2→1 a 47,5 m e 1→2 a 52,5 m.
Todos esses perfis terminaram com `gpu_dropped=0` e `gpu_scopes_invalid=0`. Na passagem 2→1,
uma execução registrou `gpu_total_ms=36,58`; duas repetições da mesma trajetória registraram
15,13 e 15,55 ms no frame de troca. O evento alto não foi recorrente nesta amostra, mas não
permite atribuir causalidade nem fechar o gate de ausência de hitch.

**Revisão visual 4C.3:** os pares na mesma pose e as capturas antes/depois das quatro transições
foram revisados; não há popping evidente nem perda de silhueta nas imagens. Isso é uma revisão
interna, não um aceite visual final. As capturas estáticas pareadas têm apenas uma amostra medida
cada e nenhum total GPU correlacionado, então não servem como A/B de desempenho.

**Repetição temporal 2→1 [SEM RECORRÊNCIA OBSERVADA]:** a primeira sequência registrou um frame
GPU de 36,579 ms na troca; duas repetições anteriores mediram 15,132 e 15,546 ms. Após rebuild
do alvo `blenderplayer` Release x64, foram feitas seis execuções adicionais, cada uma com
153 ticks de warm-up e 60 medidos, cruzando o limiar de 47,5 m. Em cada execução a telemetria
registrou exatamente uma troca de LOD 2 (658 triângulos) para LOD 1 (986), nos ticks 156–158.
Os tempos GPU da troca foram 15,742; 23,284; 13,337; 17,959; 16,413 e 26,111 ms. Nenhuma das
oito repetições posteriores ao outlier excedeu 33 ms; todos os perfis recentes terminaram com
`gpu_dropped=0` e `gpu_scopes_invalid=0`. A ocorrência inicial permanece isolada e sem causa
atribuída. Os dados não fecham p95/p99 nem demonstram ganho relativo ao baseline.
Artefatos: `areatest_tmp/perf_gpu/out/phase4c_lod_transition_repeat60/`.

**Status 4C.3:** a ferramenta, a revisão visual interna e a repetibilidade das transições estão
registradas; a fase permanece parcial até existir A/B pareado que meça ganho/regressão, aceite
visual final e validação em runtime do problema de FPS alto. Não adotar LOD nem declarar ganho
com as capturas atuais. A instrumentação objetos→protótipos→grupos→draws está concluída para
contagem global; a instrumentação por câmera/shadow view passou por smoke runtime e pelo gate CTest
Release `gpu`/`draw` concluído em 2026-12-03.

**Instrumentação 4C.4 [EM ANDAMENTO; build e CTest Release validados; smoke dos IDs pendente]:** a métrica é triângulos
submetidos após o culling de cada view, não primitivas rasterizadas. `DrawGroup` agora carrega a
topologia resolvida e a quantidade de triângulos por instância. O shader de command generation
acumula a geometria dos protótipos visíveis para cada bit da view e um ring de cinco SSBOs publica
os resultados com `read_if_ready()`, sem bloquear o frame. O JSONL `view_work` associa cada amostra
a `source_frame`, fase (`camera`/`shadow`), invocação, índice lógico e capacidade. Para sombras,
cada view ativa também carrega índice do tilemap na lista do frame, `light_resource_id`, ordinal
local do tilemap, tipo de projeção e LOD; `shadow_view_active` separa views reais dos slots de
capacidade não usados. Esses identificadores são próprios do frame/execução, não UUIDs persistentes.
O analyzer resume amostras válidas/inválidas, slots ativos/inativos e combinações luz/tilemap/
projeção/LOD; continua compatível com JSONL anterior que não inclui identidade.

O caminho de câmera é escopado por `ShadingView`; vistas panorâmicas mantêm o índice da face. O
escopo de sombra cobre a invocação multi-view. A identidade agora combina o índice global do
tilemap no frame, o resource ID do draw manager, o ordinal local do tilemap, a projeção e o LOD.
Ela permite correlacionar faces/cascatas/clipmaps dentro do frame, mas não é um UUID persistente
entre execuções ou reloads da cena. O teste `eevee_shadow_finalize` valida a escrita desses campos
para cada view ativa, a classificação dos slots inativos e o resultado-base dinâmico do readback.
Triângulos/listas e adjacency têm contagem definida; pontos/linhas contribuem zero.
Strips/fans não indexados agora contam `max(n - 2, 0)`; os indexados continuam inválidos, pois
comprimento e reinícios de primitiva não revelam quantas sequências de triângulos foram emitidas. Draws
diretos multi-view e indirect draws CPU-opacos também invalidam a atribuição por view em vez de
copiar uma contagem agregada ou inferir argumentos.
O build Release de `bf_gpu`, `bf_draw`, `bf_draw_shaders` e `blenderplayer` passou. Em 2026-11-28,
o smoke standalone repetiu a cena `city_street_bench.blend` da 4C.3, trajeto `translate`, 153
frames de warmup e 13 medidos, 1280×720. Esse JSONL é anterior à adição dos campos de identidade.
Após corrigir a liberação dos SSBOs no shutdown, o player
encerrou com código 0 e não reportou `VMA: UNFREED ALLOCATION`; o `totblock: 145` permanece na
mesma faixa dos logs da 4C.3 (144–145). O JSONL teve 114/114 amostras de câmera e 14.592/14.592
slots de sombra válidos, zero registros de drops, todos os `source_frame` associados a `cpu_frame`
e índices dentro da capacidade. Só 32 slots de sombra tiveram triângulos > 0; os demais são slots
da capacidade fixa, não views ativas confirmadas. O analyzer, limitado a 8 frames correlacionados,
registrou 8 amostras de câmera e 1.024 slots de sombra válidos. O resumo agora explicita “por slot”
para não interpretar capacidade de sombra como quantidade de views ativas. Essa amostra curta não
é A/B nem evidência de ganho de performance.

O teste ad hoc do analyzer cobriu registros válidos/inválidos, frames correlacionados e drops. Para
fechar o gate, o build separado foi configurado com `WITH_GTESTS=ON`,
`WITH_GPU_BACKEND_TESTS=ON` e `WITH_GPU_DRAW_TESTS=ON`. O alvo `blender_test` compilou em
`Release`. A descoberta CTest foi corrigida para expandir `GPU_TEST` e `DRAW_TEST` nos nomes de
suíte por backend; os filtros focados e a execução completa agora atingem os casos reais.

O primeiro CTest localizou a causa do `Memoryblock free: pointer not in memlist` no teardown:
`scope1`, `scope2` e `scope3` de `node.cc` eram criados por `MEM_new` durante inicialização estática,
antes de `testing_main.cc` selecionar o allocator guarded, e liberados depois pelo allocator
incompatível. A criação foi movida para `node_system_init()` e os ponteiros são zerados em
`node_system_exit()`. Os testes de readback também foram ajustados para permitir progresso dos
backends assíncronos entre polls e consumir a cópia pendente antes do caminho síncrono.

Em 2026-12-03, os testes focados de readback e o controle preexistente passaram; as suítes completas
CTest `gpu` (OpenGL/Vulkan) e `draw` também passaram em Release. Em 2026-12-05, após estender o
formato do readback com identidade de sombra, o teste `eevee_shadow_finalize` verificou os campos
escritos para cada view ativa e as mesmas suítes completas `gpu`/`draw` passaram novamente, ambas
com código 0. O CTest ainda emite aviso auxiliar de ausência de `DartConfiguration.tcl`, sem afetar
o resultado. Também foi corrigido `shader_tool.cc`: o depfile agora inclui headers BSL citados em
`metadata.dependencies`; o depfile regenerado lista `draw_command_shared.hh` e
`eevee_shadow_shared.hh`, evitando reutilizar create info gerado antes de alterações nesses headers.
O build Release de `blenderplayer` passou, mas o ambiente da ferramenta não permitiu iniciar o
executável para repetir o smoke; o runner `run_bench.py` agora substitui bytes inválidos ao decodificar
saída de subprocessos no Windows, mas os novos campos ainda não têm validação via JSONL runtime.
A 4C.4 permanece em andamento, com identidade frame-local e as limitações de topologias não
suportadas ainda registradas. Evidências do smoke anterior:
[saída do runtime 4C.4](../areatest_tmp/perf_gpu/out/phase4c4_runtime_20261128b/).

**Diagnóstico adicional — transformações com FPS de cena acima de 60 [CORREÇÃO COMPILADA; runtime pendente]:**
o caminho `RESTRICT_ANIMATION` comparava o tempo decorrido com `1/FPS` usando `>` e descartava
o resto do intervalo após cada atualização. Com passos físicos fixos de 1/120 s, a simulação do
agendamento reproduziu uma cadência irregular: 425/600 atualizações a 60 FPS e 580/600 a 61 FPS.
O código agora aceita a fronteira com tolerância numérica e preserva a fase; o mesmo modelo resulta
em 600/600 e 599/600, respectivamente. O alvo `blender` Release x64 compilou. Isto ainda não prova
que esse caminho causa o sintoma reportado: ele só se aplica com animações limitadas ao FPS, a
classe de objeto afetada é desconhecida e a opção correspondente não foi localizada pelo usuário.
Validar no jogo antes de fechar a aprovação visual; nenhum nível/distância LOD foi alterado.


**Instrumentação 4C.2 [CONCLUÍDA]:** `BGE_GPU_PROFILE` agora inclui `scene_counts` (objetos KX,
objetos iterados/populados, passes de câmera e samples), `work.draw_prototypes` (registros
`DrawPrototype` gerados), `work.draw_groups` (`DrawGroup` gerados) e os contadores Vulkan de draw
e instâncias. `analyze_bench.py` agrega médias apenas nos frames renderizados correlacionados à
fase measure.

O smoke de City Street LOD (120 warm-up + 120 ticks medidos) produziu 102 frames renderizados
correlacionados. Médias por frame correlacionado: `scene_counts.kx_objects=399`,
`objects_iter=403`, `objects_populated=403`; `work.draw_prototypes=2513`,
`draw_groups=2513`, `draws=26`, `draws_indexed=2`, `draws_indirect=2513` e `instances=222`.

**Fixture de repetição conhecida:** com uma única mesh compartilhada, controle de 2 objetos
reportou 8 protótipos, 8 grupos e 8 draws indirect médios; a mesma cena com 64 cópias vinculadas
(66 objetos no total) reportou 392 protótipos, 8 grupos e 8 draws indirect. Isso confirma que os
contadores distinguem o aumento de protótipos da agregação em grupos/draws no mesmo frame. O
counter Vulkan `instances` ficou em 189 nos dois casos; ele não representa a multiplicidade
embutida nos comandos indirect e não deve ser usado como contagem de instâncias dessa via.

4C.2 fecha a instrumentação e o smoke estrutural, não um ganho de performance. Os valores são
agregados entre câmera/shadow views e não localizam onde cada grupo foi gerado; essa atribuição e
triângulos por view permanecem no gate 4C.4. Evidências: `areatest_tmp/perf_gpu/out/phase4c_instancing_smoke/`
e `areatest_tmp/perf_gpu/out/phase4c_instancing_fixture/`.

## Entrega 4 — Fechamento de limitações da Entrega 3 + Fase 3: Bins de closure, presets e controles independentes (2026-11-15)

**Escopo executado:** fechamento das limitações registradas na Entrega 3 (cobertura no quit e
orçamento de escopos GPU) + §6.1 (número real de bins de closure), §6.2 (caracterização
eixo-a-eixo e preset combinado) e §6.3 (`screen_trace_max_steps` e
`shadow_denoise_atrous_iterations` em DNA/RNA).

**Configuração:** commit base `27578909e93` + diff local `97bf06c9860a` (18 arquivos, +221/-19);
binário `blitzplayer_e4.exe` / `blender.exe` Release x64 (build 2026-11-08); bench City
Street, 1280×720, warmup 120 + 600 frames medidos (`e4_baseline` e `e4_preset_perf_3r` com
3 reps; varredura de eixo único com 1 rep por variante em `variants/`).

### Mudanças

| Arquivo | Mudança |
|---|---|
| `gpu/GPU_timestamp.hh`, `gpu/intern/gpu_timestamp{.cc,_context_private.hh}`, `gpu/vulkan/vk_context.{cc,hh}` | `GPU_timestamp_flush()` / `VKContext::timestamp_flush()`: drain bloqueante apenas no shutdown (`wait_queue_idle()` + `poll_all()`) para publicar os frames em voo ao sair |
| `draw/intern/DRW_render.hh`, `draw/intern/draw_context.cc`, `KX_KetsjiEngine.cpp` | `DRW_game_gpu_profile_flush()` chamado em `KX_KetsjiEngine::StopEngine()`; deduplicação de escopos repetidos por camada (`#2`, `#3`) no JSONL para evitar colisão de chaves na camada de refração |
| `gpu/vulkan/vk_timestamp.{hh,cc}` | `MAX_SCOPES` elevado de 64 para 128 (~86 escopos/frame com 2 camadas deferred); sentinela `-1` em `scope_stack_` quando houver overflow para não dessincronizar escopos pais |
| `eevee_material.hh`, `eevee_raytrace.cc` | §6.1: `to_gbuffer_bin_mask()` + dimensionamento de `tile_raytrace_{denoise,tracing}_tx_` por `closure_bin_layers` real; `trace(..., false, ...)` mantido para bins inativos (preserva dummy/liberação de histórico); `wc.rt_closure_bins_active` conta bins reais (2 na City Street) |
| `DNA_scene_types.h`, `rna_scene.cc`, `eevee_raytrace{.cc,_shared.hh}`, `eevee_ray_trace_screen_lib.bsl.hh` | §6.3: `ray_tracing_options.screen_trace_max_steps` (1–512, default 255; arquivos antigos lêem 0 e caem no fallback 255) |
| `DNA_scene_types.h`, `rna_scene.cc`, `eevee_pipeline.cc` | §6.3: `eevee.shadow_denoise_atrous_iterations` (1–4, default 4; último passe ativo assume `atrous_final`; arquivos antigos caem no fallback 4) |
| `gpu/tests/storage_buffer_test.cc` | Adicionado `test_storage_buffer_read_if_ready` (§4.1) |

### Fechamento das limitações da Entrega 3

- **Cobertura no quit:** subiu para **99,8–99,9%** em todas as 6 runs de `e4_baseline`
  (719/720, 651/652, 655/656, 731/732, 720/721, 706/707 frames com `gpu_total_ms`; apenas o
  último frame sem `SwapBuffers` antes de `StopEngine()` fica fora).
- **Orçamento de escopos:** `MAX_SCOPES=128` eliminou o overflow silencioso da Entrega 3,
  revelando a decomposição real de `sv.deferred` (7,55 ms em `still`): `df.eval_light`
  (2,45 ms), `shd.temporal` + `shd.atrous0..3` (1,88 ms), `df.gbuffer` (1,55 ms),
  `rt1.*` (1,16 ms), `df.prepass` (1,14 ms) e `fastgi.*` (0,96 ms). `gpu_dropped=0` e
  `gpu_scopes_invalid=0` em todas as runs.
- **GTests (`WITH_GTESTS=OFF`):** segue pendente de execução em build com `WITH_GTESTS=ON`.

### A/B de performance — Baseline e varredura eixo-a-eixo (City Street, 1280×720, ms)

Defaults mantidos sem regressão (`e4_baseline`, 3 reps: `still` `frame_p50=8,422 ms`,
`gpu_p50=8,441 ms`, `gpu_p95=9,622 ms`; `translate` `frame_p50=7,629 ms`,
`gpu_p50=7,569 ms`).

| Variante (`still`) | Configuração alterada | `frame_p50` | `gpu_p50` | `gpu_p95` | `sv.deferred` | Passe alvo (mediana) |
|---|---|---:|---:|---:|---:|---|
| `e4_baseline` (3r) | defaults (bins=2 real) | 8,422 | 8,441 | 9,622 | 7,55 | — |
| `e4_atrous2` | `shadow_denoise_atrous_iterations=2` | 8,062 | 8,062 | 9,432 | 7,20 | `shd.*`: 1,88 → 1,23 ms (-34,6%) |
| `e4_steps64` | `screen_trace_max_steps=64` | 8,457 | 8,479 | 9,404 | 7,71 | `rt1.*`: 1,16 → 1,16 ms (sem cauda) |
| `e4_rt1_4` | `ray_tracing_options.resolution_scale='4'` | 8,430 | 8,425 | 9,588 | 7,54 | `rt1.*`: 1,16 → 0,99 ms (-14,7%) |
| `e4_fgi1_4` | `fast_gi_resolution='4'` | 8,107 | 8,146 | 9,353 | 7,24 | `fastgi.*`: 0,96 → 0,48 ms (-50,0%) |
| `e4_rt_nodenoise` | `ray_tracing_options.use_denoise=False` | 7,548 | 7,475 | 8,127 | 6,23 | `rt1.*`: 1,16 → 0,35 ms (-69,8%) |
| `e4_preset_perf_3r` (3r) | `atrous=2` + `steps=64` + `rt=1:4` + `fgi=1:4` | **7,721** | **7,729** | **8,630** | **6,47** | GPU p50 **-8,4%**, p95 **-10,3%** |

Em `translate` (3 reps), `e4_preset_perf_3r` obteve `frame_p50=7,605 ms` e
`gpu_p50=7,521 ms` (vs `7,629 / 7,569 ms` no `e4_baseline`).

### Regressão funcional

- `docs/test_shadow_denoise_ab.py` (`blender.exe --background --factory-startup`): **PASS**
  (`penumbra` high-pass std reduction = 47,9%; `highlight` grad_ratio = 1,023,
  peak_ratio = 1,000).

### Decisão e próximos passos (Fase 4)

- **Adotar** o código da Entrega 4 mantendo os defaults conservadores (`screen_trace_max_steps=255`,
  `shadow_denoise_atrous_iterations=4`), deixando os presets para opt-in por cena.
- A decomposição corrigida mostra que `df.eval_light` (2,45 ms) + `shd.*` (1,88 ms) +
  `df.gbuffer`/`df.prepass` (2,69 ms) dominam `sv.deferred` (7,55 ms), enquanto `rt1.trace`
  (0,13 ms) não é gargalo — guiando diretamente a priorização da Fase 4 (§7).

## Entrega 3 — Fase 2: Timestamps GPU Vulkan assíncronos, buckets de espera CPU e contadores de trabalho (2026-11-07)

**Escopo executado:** §5 (timestamps GPU assíncronos por frame, esperas CPU separadas por
bucket, contadores de trabalho GPU por passe; overhead ≤ 5% p50).

**Configuração:** commit base `74d07790e3b` + diff local `13db873023cb` (25 arquivos
modificados, +772/-26, + 6 arquivos novos); mesmo hardware/build das entregas 1-2; runs em
`out/e3_baseline` (sem `--gpu-profile`) e `out/e3_gpuprof2` (com `--gpu-profile`,
`BGE_GPU_PROFILE` ativo). Bench: City Street, 1280×720, warmup 120 + 600 frames medidos ×
3 reps por trajeto (still, translate).

### Mudanças

| Arquivo | Mudança |
|---|---|
| `gpu/GPU_timestamp.hh`, `gpu/intern/gpu_timestamp.cc` (novos) | API pública gated por `BGE_GPU_PROFILE`: `GPU_timestamp_frame_begin/end` + frame_id global de gravação (`GPU_timestamp_recording_frame_id()`) para amarrar múltiplos contextos ao mesmo frame |
| `gpu/vulkan/vk_timestamp.{hh,cc}` (novos) | `VKGpuTimestampRing`: ring de 8 slots × 128 queries (2 por escopo), keyed por frame_id; poll com `VK_QUERY_RESULT_WITH_AVAILABILITY_BIT` — nunca espera (`VK_NOT_READY` → slot segue PENDING); ring cheio → drop + contador `gpu_dropped`; reset só na reutilização do slot como primeiro nó do frame; registry estático multi-contexto (`poll_all`) com dedup de drop por frame |
| `gpu/vulkan/render_graph/nodes/vk_write_timestamp_node.hh` (novo) | nó do render graph que escreve o timestamp; ordem do scheduler preservada |
| `gpu/vulkan/render_graph/tests/vk_render_graph_test_timestamp.cc` (novo) | teste de ordem do scheduler (code-only: `WITH_GTESTS=OFF` neste build) |
| `gpu/vulkan/vk_context.{cc,hh}` | `frame_begin` preguiçoso no primeiro `timestamp_scope_begin` do frame; fechamento do frame no `end_frame()` (contexto offscreen) ou no swap handler (contexto da janela, após o blit); poll/totais via registry; **correção:** `deactivate()` não descarta mais a gravação em andamento |
| `gpu/intern/gpu_context_private.hh`, `gpu/CMakeLists.txt` | wiring da interface `GPUContext` de timestamps + build |
| `GHOST_ContextVK.cc` | buckets de espera CPU separados: `frame_slot_fence_wait`, `present_submit`, `swapchain_acquire`, `wait_for_submission`, `submit_enqueue`, `render_graph_build/record` |
| `draw/intern/draw_context.cc`, `DRW_render.hh` | `DRW_game_gpu_profile_begin/end_frame`; `gpu_total_ms` emitido apenas pelo registro que contém o escopo `frame_total` (contexto da janela) |
| `eevee_{pipeline,raytrace,shadow,view}.cc`, `eevee_shadow.hh` | escopos GPU nomeados por passe (`sv.*`, `df.*`, `rt*`, `shadow.*`, `shd.*`, `fastgi.*`) |
| `KX_KetsjiEngine.cpp`, `KX_GameObject.cpp` | ativação do perfil GPU no game loop quando `BGE_GPU_PROFILE` está definido |
| `areatest_tmp/perf_gpu/analyze_bench.py` | merge por frame_id dos registros de múltiplos contextos (união de escopos; `gpu_total_ms` do registro que o possui; soma de `scopes_invalid`) |

### Defeitos encontrados e corrigidos

1. **Discard no deactivate:** o game engine desativa o contexto da janela logo antes do
   present (`GPU_context_main_unlock`), e `VKContext::deactivate()` descartava a gravação
   em andamento — zerando silenciosamente a telemetria de todo frame. Corrigido deixando o
   ring intacto (a gravação é fechada e submetida depois, no swap handler, que flui o mesmo
   render graph).
2. **Render multi-contexto:** o DRW renderiza a cena EEVEE do jogo num contexto GPU
   offscreen compartilhado dedicado (O), diferente do contexto da janela (W) — todos os
   escopos EEVEE eram gravados no ring de O e descartados ao medir apenas W. Solução:
   frame_id global na thread principal + registry de rings; O fecha no `end_frame()`, W
   fecha no swap handler; merge por frame_id na análise. Diagnosticado via contadores de
   debug (`NO-RECORD` = 774 escopos/frame) em run curto instrumentado.

### Verificação do aceite (§5)

- **2 queries/escopo; ring 8 slots × 128 queries keyed por frame_id; reset só na
  reutilização como 1º nó do frame; ordem do scheduler preservada:** inspeção de código +
  gtest de scheduler (code-only neste build, `WITH_GTESTS=OFF`).
- **Poll nunca espera:** `WITH_AVAILABILITY` + `VK_NOT_READY` mantém PENDING; nenhum
  `GPU_finish()` adicionado; latência de publicação observada ~2 frames.
- **Cobertura:** 500-600 de 600 frames medidos com `gpu_total_ms` por run (83-100%); os
  frames ainda em voo no quit não resolvem — benigno. 44 escopos distintos cobrindo
  `sv.*`, `df.*`, `rt*`, `shadow.*`, `shd.*`, `fastgi.*`.
- **`gpu_dropped=0`, `scopes_invalid=0`** em todas as 6 runs (o ring de O usa 64 de 64
  escopos/frame — orçamento no limite, monitorar se o EEVEE adicionar passes).
- **`BGE_RENDER_PROFILE` inalterado:** formato dos `prof_*.txt` idêntico (valores de tempo
  diferem, como esperado).
- **Erros de harness:** 1-3 `ValueError: I/O operation on closed file` por run (flush no
  quit) são pré-existentes e aparecem igualmente no baseline.

### A/B de frametime (600 frames × 3 reps, mediana das medianas, ms)

| Trajeto | baseline p50 | gpu-profile p50 | Δ p50 | GPU p50 (novo) |
|---|---:|---:|---:|---:|
| still | 8,225 | 8,389 | +2,0% | 8,383 |
| translate | 7,559 | 7,618 | +0,8% | 7,536 |

Buckets de espera CPU (média/frame, `still_r1`): `wait_for_submission` 1,86 ms,
`render_graph_record` 1,72 ms, `frame_slot_fence_wait` 1,02 ms, `submit_enqueue` 0,41 ms,
`render_graph_build` 0,23 ms, `present_submit` 0,06 ms, `swapchain_acquire` 0,003 ms.

### Decisão

**Adotar.** Overhead de p50 ≤ 2% (abaixo dos 5% exigidos), zero drops/inválidos, e a
decomposição GPU por passe (`df.*`, `rt*`, `shadow.*`, `fastgi.*`, `shd.*`) fica disponível
para priorizar a Fase 3. Limitações conhecidas: cobertura de ~85-100% dos frames medidos
(cauda em voo no quit); orçamento de 64 escopos/frame no limite; gtest de scheduler
pendente de execução num build com `WITH_GTESTS=ON`.

## Entrega 2 — Fase 1: Readbacks Vulkan não-bloqueantes + estatísticas de sombra (2026-10-27)

**Escopo executado:** §4.1 (`read_if_ready()` Vulkan) e §4.2 (readback síncrono de
estatísticas de sombra no jogo).

**Configuração:** commit `85a4dfe5a88` + diff local `29ec854c3aba` (5 arquivos, +209/-68);
mesmo hardware/build da entrega 1; runs em `out/e2_new` (default) e `out/e2_legacy`
(`BGE_SHADOW_STATS_LEGACY_READ=1`).

### Mudanças

| Arquivo | Mudança |
|---|---|
| `vk_storage_buffer.cc`, `vk_vertex_buffer.cc` | `read_if_ready()` não chama mais `wait_for_timeline()`: consome apenas quando `submission_finished_timeline_get()` cobre a timeline pendente; sem resultado pronto retorna `false` **sem wait, sem flush e sem nova cópia** sobre o staging/mapped buffer em uso; `read_if_ready_timeline_`/`in_use_` só são limpos após consumo válido; invalidation de memória mapeada preservada |
| `DRW_gpu_wrapper.hh` | novo `StorageCommon::read_if_ready()` no wrapper DRW (usa `GPU_storagebuf_read_if_ready` já existente) |
| `eevee_shadow.cc` | no game render loop, `ShadowModule::init()` troca o `read()` síncrono por poll atrasado; warnings só com estatística válida (sem warning de dado obsoleto); o `async_flush_to_host()` do render loop é pulado nesse modo (o próprio poll submete a cópia do próximo frame — sem cópia+flush duplicados). `BGE_SHADOW_STATS_LEGACY_READ=1` restaura o comportamento antigo; F12/light bake e viewport DCC inalterados |
| `storage_buffer_test.cc` | testes `storage_buffer_read_if_ready` e `storage_buffer_read_if_ready_once` compilam e passam em Release nas variantes GPU suportadas; o teste deixa o backend concluir operações entre polls e drena a cópia agendada antes de chamar `GPU_storagebuf_read` |

### Verificação do aceite

- **Zero wait no caminho non-blocking:** `read_if_ready()` não contém mais nenhuma chamada a
  `wait_for_timeline()` (verificado estaticamente; o wait permanece apenas em `read_async`,
  fence e work-in-flight — caminhos explicitamente bloqueantes).
- **Imagem semanticamente neutra:** shot `translate_r0_f0420` legacy×novo: 99,95% dos pixels
  idênticos (0,045% > 0,05; TAA jitter), zero NaN.
- **Vulkan validation:** run de 150 frames com `-d gpu` — zero erros de validation, race ou
  assert (apenas warnings pré-existentes de meshes vazios da cena).
- **Warnings de sombra:** emitidos somente após o primeiro consumo válido do poll; cadência
  preservada pela swap-chain de 5 buffers (dados com a mesma idade de antes).

### A/B de frametime (City Street, 1280×720, 600 frames × 3 reps, mediana, ms)

| Trajeto | legacy p50/p95/p99 | novo p50/p95/p99 | Δ p50 |
|---|---|---|---:|
| still | 8,65 / 10,38 / 13,85 | 8,65 / 10,24 / 14,21 | -0,0% |
| translate | 7,83 / 14,51 / 15,28 | 7,57 / 14,76 / 15,46 | -3,4% |
| teleport | 8,56 / 13,81 / 14,97 | 8,32 / 10,58 / 15,71 | -2,7% |

O ganho de p50 é pequeno e dentro da variância inter-rep (~5% medida na entrega 1). O p95 do
trajeto teleport melhora ~23% (13,81 → 10,58 ms), coerente com a remoção de um wait de
timeline por frame, mas 3 repetições não bastam para declará-lo. Conforme o aceite do plano
(§4.2): "se o ganho for pequeno, a correção de contrato ainda permanece válida, mas sem
promessa de speedup".

### Decisão

**Adotar** como correção de contrato (o caminho documentado como non-blocking agora é de
fato non-blocking e não agenda cópias concorrentes), **sem** contabilizar speedup rumo às
metas de 30%. O fallback `BGE_SHADOW_STATS_LEGACY_READ=1` permanece disponível para A/B.
Próximo passo: entrega 3 (timestamps GPU Vulkan assíncronos e contadores de trabalho, §5),
que dará a decomposição por passe necessária para priorizar a Fase 3.

## Entrega 1 — Fase 0: Harness confiável e baseline interativa (2026-10-25)

**Escopo executado:** §3.1 (instrumentação da cadeia de câmera + contadores TAA separados),
§3.2 (controlador de benchmark com trajetos determinísticos, JSONL por frame, sumário
p50/p95/p99 e fingerprint de configuração) e §3.2 matriz em cena-proxy e City Street.

**Configuração:** commit `70d12c23837` + diff local `c5f8d5d0` (7 arquivos, +237/-19);
build Release x64; GPU NVIDIA GeForce RTX 3060 (driver 617.14); Windows 10 (26220);
vsync OFF; janela fixa 1280×720; sem `time.sleep()`; 120 frames de warm-up + 600 medidos,
3 repetições por trajeto. Player standalone (`blenderplayer.exe`), modo custom render loop
(`vp_render=0`).

### Ferramenta entregue (`areatest_tmp/perf_gpu/`)

| Arquivo | Papel |
|---|---|
| `bench_tick.py` | Controlador embarcado na cena: trajetos still/translate/rotate/rottrans/deocc/teleport por frame de lógica, JSONL por frame, término determinístico com `logic.endGame()` |
| `setup_bench_scene.py` | Injeta o controlador na câmera ativa de qualquer .blend, fixa `use_frame_rate=False` e `vsync='OFF'`, grava sidecar `*.eevee.json` com as opções EEVEE |
| `run_bench.py` | Driver: executa trajeto×repetição no player/embedded, grava fingerprint (commit, hash do diff, GPU/driver, flags `BGE_*`), sumariza com `analyze_bench.py` |
| `analyze_bench.py` | Sumário p50/p95/p99/máx/desvio por run (fase measure, teleportes separados) |

### Instrumentação entregue (C++, gated por env var, no-op quando desligada)

| Componente | Local | Ativação |
|---|---|---|
| `DRW_bge_cam_trace_begin_frame/stage` | `draw_context.cc` | `BGE_CAM_TRACE=<arquivo.jsonl>` |
| Estágios `frame_begin`, `kx_sg`, `ob_orig`, `ob_eval`, `rv3d`, `velocity` | `KX_KetsjiEngine.cpp`, `KX_Scene.cpp`, `eevee_instance.cc` | mesma env var; mesmo `frame_id` em todas as linhas |
| Contadores TAA separados (`cam_trigger`, `cam_reset`, `deg_trigger`, `deg_reset`) | `DRW_render.hh`, `eevee_instance.cc`, dump em `draw_context.cc` | `BGE_RENDER_PROFILE` (linha `[taa]`) |
| `--gpu-vsync <on\|off\|auto>` no blenderplayer | `GPG_ghost.cpp` | flag de linha de comando |

### Defeito encontrado e corrigido (§3.1, causa raiz)

O player standalone **ignorava a câmera ativa da cena** quando o layout salvo no .blend não
tinha o viewport em modo de câmera: `BL_DataConversion.cpp` só promove `scene->camera` a
câmera ativa do jogo se `rv3d->persp == RV3D_CAMOB`. No player isso vinha do layout salvo,
então o jogo renderizava a partir de uma `__default__cam__` **estática** derivada da posição
do rv3d — exatamente o sintoma "tick executa, posição muda no script, imagem não muda" e
`reset_camera 0.00` em movimento (o movimento não chegava ao `VelocityModule`).

Correção: `LA_PlayerLauncher::InitCamera()` agora força `rv3d->persp = RV3D_CAMOB` quando a
cena tem câmera ativa (o embedded preserva o comportamento de override de viewport de
`LA_BlenderLauncher`). Com isso o player standalone sempre renderiza de `scene->camera`.

Também corrigido nos scripts auxiliares: uso da API inexistente `KX_Scene.camera`
(`dbg_cam2.txt`) — a API é `active_camera`/`cameras`.

### Validação do aceite (§3.1)

Cadeia `KX SceneGraph → ob_orig → ob_eval → rv3d → VelocityModule` traçada com o mesmo
`frame_id` por frame. Métrica: fração de frames cuja matriz (hash FNV-1a quantizado a 1e-4)
mudou em relação ao frame anterior, por estágio:

| Trajeto (proxy ×3) | kx_sg | velocity | desalinhamento entre estágios |
|---|---:|---:|---:|
| still | 0.00/f | 0.00/f | 0 |
| translate | 0.57–0.59/f | idem | 0 |
| rotate | 0.55–0.56/f | idem | 0 |
| rottrans | 0.60–0.61/f | idem | 0 |
| deocc | 0.01/f | idem | 0 |
| teleport | 0.00/f (6 transições, todas com mudança de hash nos 5 estágios) | idem | 0 |

| Trajeto (City Street ×3) | kx_sg | velocity | desalinhamento |
|---|---:|---:|---:|
| still | 0.00/f | 0.00/f | 0 |
| translate | 0.93–0.94/f | idem | 0 |
| rotate | 0.95–0.97/f | idem | 0 |
| rottrans | 0.95–0.96/f | idem | 0 |
| deocc / teleport | 0.01–0.02/f | idem | 0 |

A razão <1.00 em trajetos contínuos é o **logic frame skipping** (a lógica roda a 60–120 Hz
mas a renderização entrega ~120 fps na proxy e ~125 fps na City Street a 1280×720): há frames
renderizados sem tick de lógica, e nesses a câmera não muda — comportamento correto.

- **Movimento Python e movimento por atuador nativo:** ambos propagam (atuador MOTION:
  0.47/f na proxy; o tick ativa o atuador em modo `BGE_BENCH_DRIVE=actuator` porque o
  controlador Python não dispara atuadores ligados sem `cont.activate()`).
- **Contadores TAA (City Street, última janela):** `cam_trigger` 0.93–0.95/f em movimento,
  **0.00/f parado**; `cam_reset` e `deg_reset` **0.00** sempre (B1 ativo); `deg_trigger` 0.00.
- **Screenshots de pontos distintos do trajeto:** translate f0120 × f0719 na City Street:
  75,6% dos pixels diferem >0.05, mean_abs_diff 0.21 — a imagem muda de verdade.
- **Repetibilidade:** p50 entre repetições varia <3% na proxy e <2% na City Street.

### Baseline de frametime (fase measure, p50/p95/p99 em ms)

Proxy scene (1280×720, 600 frames, 3 reps, melhor-mediana):

| Trajeto | p50 | p95 | p99 |
|---|---:|---:|---:|
| still | 8,39–8,52 | 10,2–12,2 | 12,3–15,7 |
| translate | 8,23–8,42 | 10,8–12,2 | 13,8–14,9 |
| rotate | 8,27–8,31 | 11,5–11,9 | 13,9–14,9 |
| rottrans | 8,44–8,55 | 11,4–11,6 | 14,3–15,4 |
| deocc | 8,42–8,51 | 11,2–11,8 | 13,8–14,9 |
| teleport | 8,35–8,39 | 11,2–12,1 | 14,3–15,2 |

City Street (1280×720, 600 frames, 3 reps):

| Trajeto | p50 | p95 | p99 | máx |
|---|---:|---:|---:|---:|
| still | 8,11–8,45 | 10,9–14,4 | 16,0–17,5 | 29,4–30,4 |
| translate | 7,69–7,83 | 15,3–15,5 | 15,9–16,6 | 24,8–25,1 |
| rotate | 8,17–8,34 | 10,6–14,0 | 16,7–17,2 | 27,3–55,4 |
| rottrans | 8,04–8,21 | 13,5–14,6 | 16,1–17,8 | 28,7–30,6 |
| deocc | 7,74–7,93 | 14,5–15,0 | 16,1–17,0 | 26,3–60,5 |
| teleport | 8,06–8,12 | 10,3–15,2 | 15,5–17,0 | 27,5–28,8 |

Observação: o p95 do caso "still" da City Street não é materialmente melhor que os trajetos
móveis — coerente com o relato anterior de que o pipeline completo re-renderiza a cada frame
no modo de jogo, convergência de TAA não reduz o trabalho por frame.

### Limitações abertas

1. **Modo embedded não fecha sozinho via `logic.endGame()`** quando executado de forma
   autônoma: o loop do launcher bloqueia o main loop do Blender e `bpy.ops.wm.quit_blender()`
   só roda depois do jogo sair. Além disso o embedded ignora vsync/geometry flags do player.
   Conforme o plano, **o player standalone é a referência** e a limitação do embedded
   permanece explicitamente aberta.
2. `blenderplayer.exe` desta máquina tem uma entrada IFEO no registro apontando para um
   debugger ausente (`C:\Program`), o que impede o lançamento por `CreateProcess`. Os runs
   usaram a cópia idêntica renomeada `blitzplayer_bench.exe` (mesmo diretório, mesmo build).
   Recomenda-se remover a chave IFEO.
3. O `dt_ms` do JSONL mede delta entre ticks de lógica (≈ frametime com frame skipping);
   buckets CPU separados (fence/acquire/submit/present) são Fase 2/3 do plano.
4. Fingerprint de GPU/driver no `fingerprint.json` veio "unknown" quando a consulta ao
   blender falhou; o trace C++ grava GPU/driver corretos no cabeçalho do camtrace.

### Decisão

**Adotar.** O gate do plano ("matrizes e imagens mudam de verdade; runs reproduzíveis") está
cumprido para o player standalone. Próximo passo recomendado: entrega 2 do plano (correção
dos readbacks Vulkan e estatísticas de sombra assíncronas, §4).

## Checkpoint City Sample — Otimizações de engine de baixo risco [PARCIAL] (2026-12-13)

**Escopo:** `PLANO_PERFORMANCE_CITY_SAMPLE.md`. Cena-alvo `K:\Blitz-Engine\samples\City Sample.blend`
(2.218.731 triângulos, ~14,6k slots de material, ~5k imagens). O gargalo confirmado é
material/draw group, não triângulo.

**Mudanças implementadas:**
1. `BL_ConvertMesh` só cria `KX_BlenderMaterial`/`RAS_MaterialBucket`/`RAS_MeshMaterial` para
   slots de material referenciados por alguma face. Na cena original isso reduz de ~14,6k slots
   para **2.887** materiais realmente usados.
2. Corrigido o cache global de vértices do conversor: ele era compartilhado entre materiais e
   atribuía cada vértice só ao primeiro display array, deixando outros materiais vazios e com
   índices cruzados. Agora a resolução é por display array (`AddVertex`).
3. `FindBucket` (`RAS_BucketManager`) e `GetMeshMaterialBlenderIndex` (`RAS_MeshObject`) passaram
   de busca linear para `std::unordered_map`, removendo o O(N²) de startup.
4. Teste de regressão `vector_set.IndexTryMissingStringRefNull` para o lookup de UV ativa
   ausente (bug de loop infinito em `VectorSet::index_of`, já corrigido para `index_of_try`).

**Medições de smoke (não substituem as 3 repetições formais):** `blenderplayer` Release,
1280×720, vsync OFF, `BGE_RENDER_AHEAD=0`, clock externo, 5 frames de warm-up + 15 medidos.

| Cena | Materiais | Warnings vazios | p50 | Observação |
|---|---:|---:|---:|---|
| `City Sample.blend` | 2.887 usados | 480 → **0** | **80,8 ms** | sem crash; processo completo ~17,9 s; screenshot sem artefatos grosseiros |
| `city_14kmat_nowd.blend` | 14.614 (todos usados) | 0 | 213,4 ms | inalterado; confirma material-bound |
| `city_one_14kmat.blend` | 852 | 0 | 11,6 ms | sem regressão |

`BLI_test.exe --gtest_filter=vector_set.IndexTry*`: 2 testes, PASSED.

**Leitura:** as otimizações removem trabalho desperdiçado (buckets/arrays vazios e índices
cruzados) e o O(N²) de startup, mas **não** substituem a consolidação de materiais/texturas. A
fixture com todos os 14.614 materiais usados permanece ~213 ms/frame. Próximo passo para 60 fps:
Fase 2 do plano (atlas/dedup para < 100 materiais e < 200 texturas), seguida de 3 repetições
formais com `BGE_RENDER_PROFILE`/`BGE_GPU_PROFILE`.

**Pendências:** timestamps de startup isolados (`ConvertScene`, `BL_ConvertMesh`,
`OnConstruction`, carga de texturas, primeiro frame) e A/B de 3 repetições.


## Checkpoint City Sample - Startup instrumentado e A/B 3x [PARCIAL] (2026-12-13)

**Mudancas:** novo `BL_StartupProfiler.h` gateado por `BGE_STARTUP_PROFILE` mede
`ConvertScene`, `BL_ConvertMesh`, criacao de material, `OnConstruction` e o primeiro
frame; `BL_Converter.cpp`, `BL_DataConversion.cpp` e `LA_Launcher.cpp` chamam o profiler.

**Correcao importante:** `samples/City Sample.blend` foi sobrescrito por um dedup anterior e
hoje tem 2.944 materiais / 2.958 imagens. A cena original de 560 MB esta em
`samples/City Sample.blend~`; os 14,6k materiais estao preservados nas fixtures
`city_14kmat*.blend`.

**Startup (1280x720, vsync off, `BGE_RENDER_AHEAD=0`):**

| Cena | ConvertScene | ConvertMesh | cria material | OnConstruction | 1o frame |
|---|---:|---:|---:|---:|---:|
| City dedup (2,9k mat) | 3,0-3,2 s | 1,24-1,37 s | 2-3 ms | 1,4-1,5 ms | 5,6-6,0 s |
| city_phase1 (2.917 mat) | 2,96 s | 1,22 s | 2,1 ms | 1,5 ms | 5,90 s |
| city_1mat_nowd (1 mat) | 3,36 s | 1,46 s | 0 ms | 0 ms | 1,47 s |
| city_14kmat_nowd (14.604 mat) | 3,28 s | 1,37 s | 8,4 ms | 4,1 ms | 12,42 s |

A criacao de material no conversor e desprezivel; o custo por material esta no primeiro frame
(~0,85-1,2 ms por material), ou seja, compilacao de shader e preparo de texturas na GPU.

**A/B 3x da cena deduplicada:** p50 65,8 / 75,5 / 63,8 ms (p95 71-104 ms, media 36-48 ms,
2.887 materiais). Controles (1x): `city_phase1` 68,6 ms; `city_1mat_nowd` 4,4 ms;
`city_14kmat_nowd` 210,5 ms. A ordem de grandeza se mantem (~15x de 1 mat para 2,9k;
~48x para 14,6k). Distribuicao bimodal; 3 repeticoes formais de 600 frames ainda pendentes.

**Fase 1 parcial:** `city_phase1.blend` = dedup de materiais por assinatura de no + dedup de
imagens por hash de bytes: 14.614 -> 2.917 materiais e 5.007 -> 2.935 imagens. Aplicar GN,
remover colecoes-fonte e recomprimir texturas continuam pendentes.

**Proximo passo:** decidir/implementar Fase 2 (atlas para < 100 materiais) ou Fase 3
(cache de shader por assinatura + lazy init + batching) para 60 fps.

## Checkpoint City Sample - Rejeicao do skip de prepass (Fase 3b) [2026-12-15]

**Contexto:** a Fase 3b (2/3) do plano City Sample (`docs/PLANO_PERFORMANCE_CITY_SAMPLE.md`
§7.8) adicionou um gate que pulava o geometry prepass do EEVEE Next quando nenhum
consumidor de suas saidas estava ativo, reduzindo a submissao de draws pela metade
(10.034 -> 5.019) e o frame p50 de 36,4 para 28,0 ms na cena de 2,9k materiais.

**Resultado do A/B de paridade visual (pendente de §7.8): DIVERGENTE — skip rejeitado.**
O gbuffer deferred e o forward opaco reconstróem a profundidade da cena com
`DRW_STATE_DEPTH_EQUAL` contra a saida do prepass; sem ele, toda a geometria opaca
falha no depth test e some da imagem (os ganhos medidos eram de um pipeline que
descartava metade dos draws). Uma tentativa de tornar o gbuffer autonomo
(`DEPTH_LESS_EQUAL` + `WRITE_DEPTH`) regrediu o caminho normal (rejeicao de fragmentos
por diferencas de rasterizacao), então a mudanca estrutural correta e maior do que o
gate. Detalhes e evidencias nas 3 rodadas A/B: `docs/PLANO_PERFORMANCE_CITY_SAMPLE.md` §7.9
(artefatos em `areatest_tmp/perf_gpu/out/out/ab_prepass{,_r2,_r3}/` e `pos_reject/`).

**Subproduto adotado:** `denoise_synced_ = use_shadow_denoise_ && inst_.shadows.enabled()`
(`eevee_pipeline.cc`). O denoise de sombras (temporal + 4x a-trous) lia `depth_tx` e
`vector_tx` mesmo com sombras desligadas; agora nao roda nessa configuracao
(~1,2 ms de GPU + submissao economizados por frame). Com sombras ligadas o comportamento
e identico ao commitado.

**Validacao pos-rejeicao (mesmo binario novo, cena `city_usercfg_taa1.blend`):**

| Config | §7.8 (binario commitado) | Pos-rejeicao (2 reps) | Leitura |
|---|---:|---:|---|
| TAA 1, p50 | 36,4 ms | 34,6 / 34,7 ms | −1,7 ms (denoise removido); sem regressao |
| TAA 64, p50 | 35,8 ms | 36,5 / 35,6 ms | sem regressao |

- Paridade byte a byte com o pipeline commitado em 5/5 screenshots (still + rottrans,
  referencia: braço force do A/B r2, pipeline identico).
- `pass_groups` de volta a 5.015 (prepass) + 5.019 (df.gbuffer) em TAA 1 e TAA 64.
- Diferenca residual vs commitado com denoise on: still ≤ 3 LSB, zero pixels ≥ 4;
  rottrans mean 0,6 (filtro a-trous sobre radiancia lisa, sem sinal com sombras off).

**Decisao:** skip de prepass rejeitado (removido do codigo); fix do denoise adotado.
Próximo alvo de engine para milhares de materiais: batching/instancing de display
arrays (Fase 3b 3/3). Correção estrutural da amostra continua sendo o atlas (Fase 2).


## Checkpoint City Sample - Merge de prepass por faixas (Fase 3b 3/3) [2026-12-16]

**Implementacao:** em vez de pular o prepass (rejeitado em 15/dez, §7.9 do plano City Sample),
o `SyncModule::sync_mesh` agora agrupa slots consecutivos de materiais opacos "plain"
(deferred, sem transparencia, refração de tela, raycast ou displacement real) em faixas
contiguas `[first_mat, last_mat]` com o mesmo cull. Cada faixa usa um `Batch` com sub-range
do IBO combinado da malha (`DRW_mesh_batch_cache_get_surface_material_range`), compartilhando
os VBOs originais, desenhado com o shader default de prepass em buckets `Merged` estatico e
com velocity. Na cena de 2,9k materiais, 4.426 slots elegiveis sao combinados em 341 faixas.
Toggle de A/B: `BGE_PREPASS_MERGE=0` (merge ligado por padrao).

**Resultados A/B (mesma sessao, `city_usercfg_taa1_bench.blend`, 1280x720, 60 warm-up +
180 frames):**

| Metrica | Sem merge | Com merge | Ganho |
|---|---:|---:|---:|
| Draw groups prepass (mediana) | 5.015 | 907 | −82% |
| Draw groups totais (mediana) | 10.034 | 5.926 | −41% |
| Frame GPU p50 (still / rottrans, TAA 1) | 36,14 / 36,95 ms | 30,28 / 29,05 ms | −6,8 ms (~18%) |
| Frame GPU p50 (TAA 64) | 49,87 ms | 43,17 ms | −6,7 ms |
| Cena atlas 1080p (22 mat, `city_atlas_low`) | ~15,5–16,7 ms | ~16,7 ms (wall 5,68s -> 5,37s) | sem regressao |

**Paridade visual:** cena parada byte-identica em f0060 e ≤ 1 LSB em f0150; em movimento,
posicoes de camera identicas e residual apenas de captura assincrona do backbuffer. Com
camera estabilizada apos movimento (`fixed_step_shots.py`), diff medio 0,006/255 e 9 pixels
≥ 16 em 921.600 (silhuetas subpixel de folhagem). Detalhes e artefatos em
`docs/PLANO_PERFORMANCE_CITY_SAMPLE.md` §7.10.

**Decisao:** Fase 3b (3/3) adotada. O gbuffer permanece com ~5.019 draws por frame (um por
material avaliado), mantendo o atlas (22 materiais, Fase 2) como correcao estrutural da amostra.
