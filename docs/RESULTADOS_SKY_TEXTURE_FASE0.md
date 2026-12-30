# Resultados — Sky Texture para jogos, Fase 0

> **Estado em 2026-12-06: PARCIAL.** O player standalone consome tags pendentes de shading do
> World/nó Sky Texture sem `view_layer.update()`. O cache exato reduz hitches de rotação/intensidade;
> o protótipo assíncrono passou smokes curtos, incluindo pausa após um pedido, com idade publicada
> abaixo de 500 ms. Mudanças contínuas de elevação/densidades ainda têm misses caros. O modo
> embedded foi validado por timer (§5) e a matriz longa foi executada (§5.1); o estresse sintético
> `all` **excede** o teto de 500 ms em alguns fallbacks síncronos. Não há validação de memória,
> outro backend ou captura HDR de referência. **Não é validação de ciclo diurno completo.**
> A Fase 1 (controlador em Python) está descrita em §7.

Este relatório complementa o [plano da Sky Texture](PLANO_SKY_TEXTURE_JOGOS.md). Os testes foram
diagnósticos e interrompidos ao descobrir o custo e o problema de propagação; o gate da Fase 0
continua aberto.

## 1. Ambiente e preservação

- Host: Windows 11 Pro Insider Preview, build 26220; Intel Core i5-12400.
- GPU registrada pelo profiler do player: NVIDIA GeForce RTX 3060, driver `NVIDIA 621.47`
  (versão Windows `32.0.16.2147`); timestamps GPU suportados.
- Binário usado: Blender/UPBGE `5.4.0 Alpha`, revisão
  `f4af3bbd2f2c24a940454170a1ebb0a0484a1d0e`, build de 2026-12-06, Release, em
  `K:\Blitz-Engine\build_windows_Release_x64_vc17_Release\bin\Release`.
- Fixture: [sky_phase0.blend](../areatest_tmp/perf_gpu/out/sky_phase0/sky_phase0.blend),
  gerada por [sky_phase0_setup.py](../areatest_tmp/perf_gpu/sky_phase0_setup.py). World de
  espalhamento múltiplo, um segundo nó Sky Texture não conectado, Background, câmera, objetos
  difuso/metálico, luz Sun, probe esférico, exposição fixa e 1280 × 720.
- Controlador e dados JSONL: [sky_phase0_tick.py](../areatest_tmp/perf_gpu/sky_phase0_tick.py)
  e [saídas locais](../areatest_tmp/perf_gpu/out/sky_phase0/). Os auxiliares e binários ficam
  no diretório local `areatest_tmp`; não foram adicionados à implementação do engine.
- `HEAD` não foi alterado. O worktree já continha modificações em testes/CMake e outros artefatos
  locais; foram preservados. Alterações desta etapa:
  [KX_Scene.cpp](../source/gameengine/Ketsji/KX_Scene.cpp),
  [eevee_view.cc](../source/blender/draw/engines/eevee/eevee_view.cc) e
  [node_shader_tex_sky.cc](../source/blender/nodes/shader/nodes/node_shader_tex_sky.cc).
- O `run_bench.py` existente falhou ao criar o player via Python `subprocess` (`WinError 2`) com
  o executável no drive `K:`. Para estes smokes, a invocação do player foi feita diretamente pelo
  PowerShell; o analisador existente foi usado sobre os JSONL resultantes.
- A captura pelo `gpu.platform` em modo background não conseguiu consultar o backend porque o
  módulo GPU ainda não estava inicializado. Não declarar backend Vulkan validado a partir desta
  execução; confirmar no runtime interativo antes de fechar o gate correspondente.

## 2. Fixture e comando reproduzível

Gerar a fixture:

```powershell
$blender = 'K:\Blitz-Engine\build_windows_Release_x64_vc17_Release\bin\Release\blender.exe'
$setup = 'K:\Blitz-Engine\blitz-engine\areatest_tmp\perf_gpu\sky_phase0_setup.py'
& $blender -b --factory-startup --python $setup
```

Exemplo de execução standalone com rotação solar, sem forçar o depsgraph nem chamar
`view_layer.update()`:

```powershell
$player = 'K:\Blitz-Engine\build_windows_Release_x64_vc17_Release\bin\Release\blenderplayer.exe'
$blend = 'K:\Blitz-Engine\blitz-engine\areatest_tmp\perf_gpu\out\sky_phase0\sky_phase0.blend'
$out = 'K:\Blitz-Engine\blitz-engine\areatest_tmp\perf_gpu\out\sky_phase0\precompute_timing_cache\sun_rotation_120'
$env:BGE_SKY_BENCH_MODE = 'sun_rotation'
$env:BGE_SKY_BENCH_FORCE_DEPSGRAPH = '0'
$env:BGE_SKY_PRECOMPUTE_PROFILE = '1'
$env:BGE_BENCH_WARMUP = '120'
$env:BGE_BENCH_FRAMES = '120'
$env:BGE_BENCH_OUT = "$out\bench_still_r0.jsonl"
$env:BGE_GPU_PROFILE = "$out\gpuprof_still_r0.jsonl"
$env:BGE_RENDER_PROFILE = "$out\prof_still_r0.txt"
$env:BGE_RENDER_PROFILE_INTERVAL = '60'
$env:BGE_SKY_BENCH_SHOTS = "$out\skyshot"
Remove-Item Env:BGE_FORCE_DEPSGRAPH -ErrorAction SilentlyContinue
& $player -w 1280 720 50 50 --gpu-vsync off $blend
```

Os smokes por propriedade usam os mesmos parâmetros, com `BGE_BENCH_WARMUP=30`,
`BGE_BENCH_FRAMES=60` e `BGE_SKY_BENCH_MODE` igual a `sun_elevation`, `air_density`,
`aerosol_density`, `ozone_density`, `sun_intensity` ou `all`. O modo `static` não escreve valores.
O controlador altera propriedades somente na fase medida. Análise de GPU:

```powershell
$python = 'C:\Users\alexa\AppData\Local\Programs\Python\Python313\python.exe'
$analyzer = 'K:\Blitz-Engine\blitz-engine\areatest_tmp\perf_gpu\analyze_bench.py'
& $python $analyzer 'K:\Blitz-Engine\blitz-engine\areatest_tmp\perf_gpu\out\sky_phase0\precompute_timing_cache\sun_rotation_120\bench_still_r0.jsonl'
```

Os tempos `update_cpu_ms` abaixo medem apenas a escrita RNA e o `view_layer.update()` opcional no
controlador Python. Não são frametime nem custo isolado do pré-cálculo atmosférico.

## 3. Evidência de propagação

No player standalone, o controlador viu `KX_Scene` sem atributo `world`
(`scene_has_world=false`), mas `bpy.context.scene` apontou para `Scene`, com `SkyWorld`, e
`bpy.data.worlds`/o nó `Sky Main` foram localizados. A escrita RNA teve sucesso e o valor lido
de volta coincidiu com o solicitado.

Antes do patch, a escrita RNA não era consumida pelo caminho lazy do game loop. `BGE_FORCE_DEPSGRAPH=1`
e `view_layer.update()` publicaram a alteração, mas ambos forçavam avaliações mais amplas. O patch
em `KX_Scene::RenderAfterCameraSetup` agora detecta flags pendentes de shading/sync/output no ID
World e no node tree do World e marca o depsgraph como dirty antes do gate existente. A avaliação
normal do depsgraph consome as tags; o caso estático continua lazy.

Build executado:

```powershell
cmake --build 'K:\Blitz-Engine\build_windows_Release_x64_vc17_Release' --target blenderplayer --config Release -- /m:4
```

Resultado: **passou**; o player Release final foi gerado em 2026-12-06 às 16:41. Smokes standalone foram
repetidos sem `BGE_FORCE_DEPSGRAPH` e com `BGE_SKY_BENCH_FORCE_DEPSGRAPH=0`.

| Caminho | Frames medidos | CPU escrita, p50/p95 | GPU total, p50/p95 | Observação |
|---|---:|---:|---:|---|
| Antes do patch: estático, sem flush | 120 | 0,011 / 0,015 ms | 2,67 / 3,20 ms | 348 frames GPU correlacionados; 0 views de sombra ativas. |
| Antes do patch: rotação, sem flush | 120 | 0,057 / 0,071 ms | 2,66 / 3,20 ms | 119 escritas; visualmente igual ao estático, dentro do ruído. |
| Estático, flush habilitado, sem escrita | 120 | 0,010 / 0,017 ms | 2,66 / 3,20 ms | 348 frames GPU correlacionados; 0 views de sombra ativas. |
| Rotação, `view_layer.update()` por escrita | 120 | 0,068 / 0,192 ms | 151,75 / 170,02 ms | Apenas 25 frames GPU correlacionados; 181 views de sombra ativas observadas. |
| Após patch: estático, tags automáticas | 120 | 0,011 / 0,017 ms | 2,64 / 3,15 ms | 350 frames GPU correlacionados; 0 views de sombra ativas. |
| Após patch: rotação, tags automáticas | 120 | 0,011 / 0,082 ms | 150,62 / 187,49 ms | 25 frames GPU correlacionados; 188 views de sombra ativas observadas. |

O A/B visual pareado após o patch compara screenshots do mesmo frame lógico (180): aproximadamente
**22,1%** dos pixels diferiram em mais de 2/255, e a sombra solar mudou visivelmente. No teste
`all`, sem flush manual, 358 escritas foram feitas em 60 frames medidos e o delta entre capturas
foi de **98,5%** dos pixels acima de 2/255. Isso confirma a propagação automática para rotação,
elevação, densidades e intensidade combinadas.

Antes do cache, o p95 GPU chegou a 187,49 ms na rotação e 170,58 ms na combinação, com amostras
correlacionadas pequenas. A tabela registra essa baseline do caminho sem cache; o smoke cacheado
abaixo reduz drasticamente o hitch quando a key atmosférica permanece igual.

### Cache exato da sky map

O profiling opt-in (`BGE_SKY_PRECOMPUTE_PROFILE=1`) mediu chamadas de
`SKY_multiple_scattering_precompute_texture` em aproximadamente **71,7 ms p50 / 78,5 ms p95**,
enquanto a cópia da imagem para o material levou cerca de **0,2 ms p50**. Na trajetória de teste
que altera somente `sun_rotation`, a key física da sky map não muda, mas antes do cache o mapa era
recalculado 26 vezes em 60 ticks; o smoke reportou uma única key.

Foi implementado um cache LRU exato de quatro mapas em
[node_shader_tex_sky.cc](../source/blender/nodes/shader/nodes/node_shader_tex_sky.cc), com key em
modelo, elevação simplificada, altitude e densidades Air/Aerosols/Ozone. Rotação, tamanho do disco
e intensidade solar não entram na key porque são parâmetros separados do shader. O limite é
aproximadamente **8 MiB** de pixels CPU (4 × 512 × 256 × RGBA float); nenhum valor é quantizado e
nenhuma aproximação visual foi introduzida.

No smoke pareado de `sun_rotation` (30 warm-up + 60 medidos):

| Métrica | Sem cache | Cache exato |
|---|---:|---:|
| Pedidos de sky map | 26 | 98, sendo 97 hits e 1 miss |
| p95 de intervalo entre ticks lógicos | 150,12 ms | 13,57 ms |
| máximo do intervalo entre ticks | 190,71 ms | 35,18 ms |
| p95 de `gpu_total_ms` correlacionado | 158,66 ms (14 amostras) | 11,61 ms (58 amostras) |

O maior número de chamadas no lado cacheado reflete mais frames renderizados no mesmo período:
quase todas foram hits. Sem logging de pré-cálculo, outro smoke cacheado mediu p95 de tick em
**14,98 ms**, máximo **16,48 ms** e p95 de GPU **10,52 ms**. Screenshots do mesmo frame lógico
antes/depois do cache diferiram em média **0,408/255**; **0,29%** dos pixels passaram delta
2/255, compatível com ruído temporal entre execuções, sem diferença visual evidente.

Os smokes de `sun_intensity` e `SINGLE_SCATTERING` também confirmaram hits sem recomputação
(101/102 pedidos foram hits na rotação do modelo simples) e não registraram erros. Essas
execuções não incluem A/B visual dedicado.

Para parâmetros que realmente mudam a map, o cache não elimina o miss. Em `air_density`, 13
valores distintos durante 60 ticks produziram 13 misses e 13 hits; o p95 de tick permaneceu
**83,24 ms**. No perfil combinado `all`, 13 hits/13 misses deram p95 de tick **79,96 ms** e GPU
**86,48 ms**. Logo, o cache resolve rotação/intensidade e chamadas duplicadas, mas **não** torna
viável por si só um ciclo contínuo que recompõe elevação e atmosfera a cada atualização.

Um escopo GPU dedicado `world_probe_capture` mede p95 de **2,2 ms** (13 capturas). A/Bs curtos
reduzindo resolução do probe a 128/256 ou desligando sombras solares ainda ficaram perto de
156–160 ms de p95, com amostras pequenas; probe e sombras não explicam sozinhos o hitch. O foco
seguinte é separar custo de compilação/sync do shader e waits entre contextos antes de escolher
budget ou interpolação.

### Protótipo assíncrono e limite de staleness

O mapa agora pode ser calculado por worker com key imutável e sem acesso a `bpy`, RNA ou GPU. O
game loop acompanha gerações prontas e marca o World para republicação. A idade é medida desde o
primeiro pedido sem mapa correspondente; a idade de criação de um fallback antigo não representa
quanto tempo ele ficou obsoleto e não é usada como relógio do limite. Aos **250 ms** o caminho tenta
recalcular sincronamente; se ainda houver trabalho pendente, a solicitação de reavaliação é repetida
a cada **100 ms**. O teto configurado continua em **500 ms**.

Build Release executado novamente após a integração do prazo e da idade pendente:

```powershell
cmake --build 'K:\Blitz-Engine\build_windows_Release_x64_vc17_Release' --target blenderplayer --config Release -- /m:4
```

Resultado: **passou**. No player standalone, sem `BGE_FORCE_DEPSGRAPH` nem
`BGE_SKY_BENCH_FORCE_DEPSGRAPH`, foram executados dois smokes curtos de 30 frames de warm-up:

| Smoke | Frames medidos | Frames com escrita RNA | Idade stale máxima registrada | Fallback síncrono | Resultado |
|---|---:|---:|---:|---:|---|
| `all` — seis parâmetros variando continuamente | 120 | 120 | 383 ms | 4 | `phase_end`, sem erro JSONL |
| `pause_after_change` — altera Air uma vez e mantém o tempo parado | 180 | 1 | 1 ms | 0 | `phase_end`, sem erro JSONL |

Ambos os processos retornaram código 0. No teste de pausa, o mapa final foi atendido por cache após
o worker completar, sem nova escrita dos parâmetros e sem fallback síncrono. O valor máximo medido
ficou abaixo do teto configurado, mas os smokes são curtos e não demonstram uma garantia universal.
Durante o encerramento o driver também imprimiu `VMA: UNFREED ALLOCATION` de 128 bytes. A
investigação posterior (§5.2) mostrou que o aviso aparece também sem qualquer alteração do céu.

## 4. Exercício individual dos parâmetros

Cada caso abaixo teve 30 frames de warm-up e 60 medidos, com flush explícito. Uma captura antes/depois
mostrou os valores de elevação e intensidade solares claramente afetando a imagem; Air, Aerosols e
Ozone tiveram diferença menor nesse intervalo estreito de 30 ticks. Isso não é uma avaliação
artística nem determina limites ou curvas para o produto.

| Modo | Escritas | CPU escrita, p50/p95 (ms) | Flush, p50/p95 (ms) | Pixels com delta > 2/255 |
|---|---:|---:|---:|---:|
| `sun_elevation` | 60 | 0,076 / 0,205 | 0,050 / 0,126 | 99,38% |
| `air_density` | 59 | 0,082 / 0,208 | 0,056 / 0,121 | 1,64% |
| `aerosol_density` | 60 | 0,078 / 0,178 | 0,052 / 0,114 | 0,27% |
| `ozone_density` | 60 | 0,075 / 0,164 | 0,046 / 0,097 | 0,19% |
| `sun_intensity` | 60 | 0,084 / 0,167 | 0,057 / 0,102 | 74,85% |
| `all` | 358 | 0,101 / 0,224 | 0,048 / 0,110 | 98,47% |

Os percentuais são da diferença entre duas capturas da mesma execução, não uma métrica de erro
contra uma referência. Não houve perfil GPU para todos esses smokes; não inferir seu custo por
parâmetro com esta tabela.

## 5. Execução embedded e gates pendentes

- As tentativas iniciais chamavam `game_start()` diretamente e não produziam ticks. O runner
  `areatest_tmp/perf_gpu/sky_embedded_runner.py` registra um `bpy.app.timers` (2 s), que chama
  `bpy.ops.view3d.game_start()` com `temp_override` (window/area VIEW_3D/region) depois que o host
  entra no event loop e encerra com `wm.quit_blender()`. **Validado:** a fixture rodou 90 frames
  (60 com escrita, 0 erros, `phase_end` presente), 2099×1369, tick_interval p50 0,23 ms, p95 25 ms,
  max 1427 ms (smoke curto); as capturas `shot_f0030.png` e `shot_f0090.png` diferem. O stderr
  mostra `Error: totblock` no encerramento (relatório de leak do Blender, não fatal).
- Ainda falta determinar por que cada alteração do World aciona tantas views de sombra/probe e
  instrumentar separadamente pré-cálculo Nishita, reconstrução de material, captura de probe,
  extração solar, upload e GPU.
- Não houve validação em outro backend, captura HDR linear de referência, teste de memória ou teste
  de worker falho/atrasado.

### 5.1 Matriz longa standalone

`areatest_tmp/perf_gpu/run_sky_matrix.ps1`: 4 modos × 3 repetições × 3600 frames medidos (60 de
warm-up), com `BGE_SKY_PRECOMPUTE_PROFILE=1`, `BGE_GPU_PROFILE` e
`BGE_SKY_BENCH_FORCE_DEPSGRAPH=0`; resumo via `analyze_sky_matrix.py`. Todas as 12 execuções
terminaram com código 0, `phase_end` e 0 erros. `tick_interval` em ms, por 3600 ticks:

| Modo | p50 | p95 | p99 | max | Observações |
|---|---:|---:|---:|---:|---|
| `static` | ~8,45 | ~8,8 | ~10 | 20–49 | 0 escritas |
| `pause_after_change` | ~8,45 | ~8,8 | ~10–11 | 39–62 | 1 escrita, pending máx. 1 ms, sem sync |
| `sun_rotation` | ~9,4 | 12,3–12,9 | ~15,9 | 26–35 | 3599 escritas: 1 miss, restante hits do cache |
| `all` (estresse sintético) | ~0,1 | 70–72 | 150–155 | 269–330 | ~1303–1314 misses, ~1155–1168 stale, 145–148 sync; ~40 s de parede |

O modo `all` altera elevação e todas as densidades a cada tick, o que é mais agressivo que um ciclo
diurno real. Nele, 19 eventos síncronos tiveram idade pendente acima de 500 ms (máximo 881, 807 e
768 ms por repetição). **O teto de staleness de 500 ms não é cumprido nesse pior caso sintético**;
isso fica como pendência da Fase 2 (orçamento temporal/LUT), e não deve ser declarado aprovado.
Memória não foi medida. O p50 de ~0,1 ms em `all` não é comparável aos demais modos (a causa não foi
investigada; distribuição bimodal com p95 de ~70 ms).

### 5.2 Aviso `VMA: UNFREED ALLOCATION`

Smokes `static`, `sun_rotation` e `all` imprimem o aviso no encerramento (40–43 linhas na matriz,
buffers pequenos), inclusive em `static`, sem nenhuma escrita no céu. Portanto **não é atribuível
ao cache/worker Sky**. É compatível com um vazamento de teardown do backend Vulkan preexistente,
mas não foi comparado com o binário anterior nem com um World sem Sky, então a causa não está
confirmada. Fica como observação separada.

### 5.3 Fase 2: compartilhamento de trabalho em andamento

Quando o caminho síncrono precisa de uma chave que o worker já está calculando, ele agora
aguarda essa geração em vez de iniciar um segundo cálculo da mesma chave. A espera libera o
mutex do cache, e a conclusão ou falha do worker acorda todos os interessados. Um hit no cache
não espera; chaves diferentes continuam independentes. O primeiro mapa e o modo sem worker
continuam síncronos. Esta alteração não cancela cálculos de chaves obsoletas nem impede que
chaves diferentes sejam calculadas simultaneamente.

O perfil `BGE_SKY_PRECOMPUTE_PROFILE` inclui `joined` e `completion_ms`; este último mede a
idade pendente global ao terminar o cálculo ou a espera, não a idade de apresentação na GPU.
O aviso do deadline distingue a tentativa síncrona aos 250 ms de ultrapassar efetivamente
500 ms. A idade é global ao cache, não por nó ou World, e portanto não demonstra um limite
individual em cenas múltiplas.

Uma repetição diagnóstica, usando a fixture da matriz da seção 5.1 com as mesmas 60 amostras
de aquecimento e 3600 medidas, resultou em:

| Modo | p50/p95/p99/max tick (ms) | Sync | Eventos de espera `joined=1` |
|---|---:|---:|---:|
| `static` | 8,78 / 9,66 / 11,48 / 40,76 | 0 | 0 |
| `sun_rotation` | 9,63 / 12,63 / 16,84 / 73,63 | 0 | 0 |
| `pause_after_change` | 8,85 / 9,98 / 10,83 / 329,02 | 0 | 0 |
| `all` | 0,12 / 70,15 / 164,84 / 275,44 | 141 | 0 |

Todas terminaram com código 0, `phase_end` e zero erros da fixture. Em `all` o máximo
`pending_ms` foi 1051 ms e houve 67 avisos de limite excedido no log. Nenhuma espera pela
mesma chave ocorreu nesse percurso, portanto ele **não demonstra redução de custo nem
aprovação do teto de 500 ms**. O relógio de pendência global e as invalidações sob alterações
contínuas precisam de investigação adicional; não foi introduzida quantização sem validação
visual HDR. Estes resultados não são um A/B completo: há uma repetição nesta etapa, sem
medição de memória nem comparação de imagem de referência.

Validação complementar: `cmake --build <build_GTests> --target nodes_tests --config Release --
/m:4` compilou os testes; os três testes `sky_texture_single_flight.*` passaram em um executável
GTest focalizado, ligado ao objeto de teste e à `extern_gtest.lib`. Eles exercitam espera,
liberação do mutex, múltiplos consumidores e chaves diferentes no helper, mas não simulam uma
falha real do worker nem comprovam a integração do cache inteiro. Após o build final de
`blenderplayer`, smokes de 300 frames `all` e `pause_after_change` terminaram com código 0,
`phase_end` e zero erros da fixture.

### 5.4 Diagnóstico da pendência global

O cache atual possui **uma** fila pendente, **uma** chave em cálculo e **um** relógio global.
Uma nova chave substitui a pendência anterior, inclusive quando vem de outro nó. Um resultado
síncrono só limpa o relógio se não houver outra pendência nem cálculo de chave diferente; além
disso, a computação síncrona é executada sob o mutex do cache e pode atrasar a publicação do
worker. Portanto o relógio pode continuar contando depois de uma chave específica ter sido
atendida. Isso explica como a idade global pode crescer com requisições contínuas, mas não
equivale a medir a idade do mapa apresentado por cada consumidor.

Com `BGE_SKY_PRECOMPUTE_TRACE=1`, o player registra eventos `BGE_SKY_TRACE` com IDs de
requisição e geração, relógio monotônico e parâmetros da chave. Os eventos separam pedido,
substituição de fila, início e fim de cálculo do worker, armazenamento, início e fim
síncronos, seleção de mapa e envio ao construtor GPU. `global_pending` registra por que o
relógio global foi mantido ou limpo. O `age_ms` é específico do evento: por exemplo, em
`worker_compute_end` é o tempo de cálculo; em `selected_map` é a idade desde a conclusão do
mapa; em `gpu_submit` é a duração desde o pedido. O envio ao construtor GPU **não comprova
apresentação no frame**. `BGE_SKY_TRACE_CONTEXT` fornece nomes de material e nó local apenas
para diagnóstico (em hexadecimal, para preservar caracteres especiais); não são identidades
persistentes. A causa original de uma invalidação RNA
não está disponível nessa instrumentação.

O isolamento por World/nó ainda **não foi implementado**: o shader usa uma árvore GPU
localizada e nomes ou endereços de suas cópias não são identificadores seguros após
reconstrução, remoção, undo ou reutilização. Na construção do material,
`inline_shader_node_tree` gera identificadores/nomes para as cópias e
`node_copy_with_mapping` cria um novo runtime; o ponteiro do nó recebido pelo callback GPU
não identifica por si só o nó original nem a instância do grupo. O fallback ainda seleciona um mapa compatível
global, e outros consumidores podem substituir pedidos uns dos outros. Não considerar essa
implementação segura para múltiplos Worlds/nós independentes até resolver identidade,
lifetime, filas e invalidação por consumidor e testá-los conjuntamente.

Um smoke standalone de 300 frames medidos (`all`, 120 warm-up), com trace ativado e sem
perfil GPU, terminou com código 0 e passou em
`python tests/python/sky/check_sky_trace.py <log> --expect-worker --expect-stale`.
Foram observados 58 pedidos enfileirados, 26 substituições, 32 gerações concluídas pelo
worker, 12 cálculos síncronos concluídos e 116 seleções stale. Houve 16 eventos
`global_pending` com motivo `other_work`; o intervalo entre fim do cálculo e armazenamento
do worker chegou a 74,7 ms (7 dos 32 acima de 20 ms). Esse intervalo inclui contenção e
agendamento, não apenas espera no mutex. O mesmo verificador passou no modo
`pause_after_change`. São smokes diagnósticos, não testes de falha/encerramento nem prova
de apresentação ou do limite de 500 ms.

Uma fixture com dois nós de espalhamento múltiplo ligados ao mesmo World altera ambos durante
180 ticks, efetua um salto de Ozone e pausa até o tick 240. O player retornou 0, o relatório
registrou `phase_end` e zero erros e o verificador de consistência dos IDs passou. Contudo, a
verificação de isolamento `--expect-independent` **falhou**: 118 das 236 seleções stale
registradas vieram de outro contexto diagnóstico de nó. O trace identificou dois contextos,
224 entradas na fila e 201 substituições. Como os nomes são gerados no inlining, esta é
evidência diagnóstica desta fixture, não uma identidade estável para uso pelo agendador.
Os scripts são `tests/python/sky/make_multi_sky_fixture.py`,
`tests/python/sky/game_sky_multi_tick.py` e `tests/python/sky/check_sky_trace.py`.
O teste não cobre Worlds distintos, falha do worker ou teardown concorrente.
Uma repetição após o último build terminou com 92 seleções stale de outro contexto entre 182
seleções stale; a verificação de isolamento também falhou nessa repetição.

### 5.5 Comparação longa A/B da instrumentação

Foram feitas 3 repetições por modo, com 120 frames de warm-up, 3600 medidos, 1280×720,
vsync off, perfil GPU e `BGE_SKY_PRECOMPUTE_PROFILE=1`, usando a mesma fixture e configuração.
A é o binário anterior à instrumentação; B inclui a instrumentação, com
`BGE_SKY_PRECOMPUTE_TRACE` **desligado**. Após a matriz B foi feita uma alteração adicional
somente na codificação dos nomes quando o trace está ligado; o build final recebeu smoke de
dois nós, mas não nova matriz longa. O agendamento não foi corrigido entre A e B. Todas
as execuções tiveram exit 0, `phase_end` e zero erros da fixture. O log também contém o
`Error: totblock` de encerramento já descrito na seção 5.

| Modo | A: p95 do tick (ms), faixa | B: p95 do tick (ms), faixa | Sync A / B, faixa |
|---|---:|---:|---:|
| `static` | 9,05–9,73 | 9,29–9,75 | 0 / 0 |
| `sun_rotation` | 12,94–13,37 | 11,91–13,35 | 0 / 0 |
| `pause_after_change` | 9,71–10,20 | 9,00–9,23 | 0 / 0 |
| `all` | 79,46–94,37 | 70,64–75,91 | 156–170 / 136–146 |

Em `all`, A teve 1105–1161 registros stale e B 1157–1225; o máximo `pending_ms`
global foi respectivamente 1012 e 1475 ms. B também teve máximo de tick de 919,82 ms em
uma repetição. A variação não demonstra ganho nem regressão causal: não foi alterado o
agendador e o ambiente não foi isolado; o trace detalhado foi desligado nessas medições.
Não há contagem de conclusões assíncronas na matriz A, nem idade por consumidor ou por
frame apresentado. O limite de 500 ms continua **não aprovado**.

Para repetir com cada binário e diretórios de saída vazios:

```powershell
& tests\python\sky\run_sky_matrix.ps1 -Player '<caminho-do-player>' -Blend '<fixture.blend>' -Output '<diretorio-vazio>'
python areatest_tmp\perf_gpu\analyze_sky_matrix.py '<diretorio-vazio>'
```

O runner valida saída, quantidade de frames, alvo e erros da fixture; foi exercitado com
quatro modos, 10 frames e uma repetição por modo. O mesmo `.blend` e backend devem ser usados
nos dois lados e os binários devem estar nas respectivas árvores de instalação. Ainda faltam
ensaios de memória, qualidade HDR, falha/atraso do worker, Worlds distintos e apresentação GPU.

### 5.6 Identidade candidata no inlining

O inliner registra no runtime da cópia do nó Sky o UID de sessão do proprietário original
e da árvore de origem, o identificador do nó original e o hash de 128 bits do contexto de
instâncias. O trace opt-in expõe esses campos como `owner_uid`, `tree_uid`, `node_id`,
`context_hi` e `context_lo`. São **dados diagnósticos**, não uma chave de agendamento:
UID zero significa identidade indisponível, hashes podem colidir e falta definir geração
ou invalidação para remoção, undo, troca de árvore, reload e encerramento. Os campos ocupam
espaço no runtime de todos os nós; seu impacto de memória ainda não foi medido.

O player Release foi reconstruído com
`cmake --build K:\Blitz-Engine\build_windows_Release_x64_vc17_Release --target blenderplayer --config Release -- /m:4`
(aprovado). Os dez testes do analisador passaram com
`python -m unittest discover -s tests\python\sky -p 'test_sky_trace.py' -v`.

Na fixture existente de dois nós, com trace ligado, houve 212 pedidos, dois contextos de
origem sem UID ausente, 25 cálculos assíncronos concluídos, 12 síncronos e 182 seleções
stale. Destas, 91 provinham de geração iniciada por outro contexto de origem; a verificação
`--expect-independent` continua **falhando**. A origem da geração não substitui o
rastreamento de propriedade do fallback: um mapa exato legitimamente compartilhado pode ser
posteriormente usado pelo consumidor que o adquiriu. O teste atual não cobre esse caso.

Uma fixture adicional, criada por `tests/python/sky/make_group_sky_fixture.py` a partir da
fixture de dois nós, conectou duas instâncias do mesmo grupo. O player terminou 240 ticks,
com `phase_end` e zero erros, e o analisador `--expect-group-instances` observou dois hashes
de contexto distintos para o mesmo World, árvore e nó, cada um duas vezes. Houve quatro
pedidos e um cálculo síncrono: esse smoke verifica a propagação e a reutilização exata no
cenário observado, não alterações contínuas do grupo nem estabilidade ao longo de undo ou
substituição de instâncias. A fixture altera os nós originais agora desconectados; não mede
atualizações atmosféricas nas instâncias do grupo.

Para reproduzir o smoke de grupo usando uma cópia da fixture de dois nós e caminhos próprios:

```powershell
& $Blender -b $MultiBlend --python tests\python\sky\make_group_sky_fixture.py -- $GroupBlend
$env:BGE_SKY_PRECOMPUTE_TRACE = '1'
$env:BGE_SKY_MULTI_OUT = $GroupResultJson
& $Player -w 1280 720 50 50 --gpu-vsync off $GroupBlend 2>&1 |
    ForEach-Object { $_.ToString() } | Set-Content -Encoding utf8 $GroupTrace
python tests\python\sky\check_sky_trace.py $GroupTrace --expect-group-instances
```

Não foi repetida a matriz longa A/B nesta etapa: o agendamento e o fallback não foram
alterados e ainda não há isolamento nem medição de idade por consumidor. A comparação da
seção 5.5 não comprova desempenho desta revisão. Permanecem pendentes os testes de Worlds
distintos, worker lento ou falho, remoção, undo, troca de cena e teardown concorrente.
Nenhum resultado demonstra apresentação GPU ou validação visual HDR; o limite de 500 ms
continua **não aprovado**.

### 5.7 Verificação de propriedade do fallback e risco em undo

O verificador de trace agora diferencia a **origem da computação** da propriedade do
fallback: um consumidor pode adquirir um mapa exato calculado por outro e depois usá-lo
como seu último mapa exato. A opção `--expect-independent` exige que cada seleção stale
seja a última geração exata observada para a identidade candidata do consumidor; falha
também quando não há dados de identidade para atribuir uma seleção stale. Os contadores de
origem permanecem disponíveis como diagnóstico e não são, por si sós, prova de violação.

No trace de dois nós da seção 5.6, a nova verificação falhou: **166 das 182 seleções stale**
não correspondiam ao último mapa exato observado para o consumidor, contra 91 seleções cuja
geração havia sido iniciada em outro contexto. A diferença não mede erro visual nem garante
que esses números sejam reproduzíveis em outra execução. A checagem depende da ordem de
`selected_map` no log e de um trace completo; colisões ou reutilização da identidade
candidata, remoção, undo e eventos concorrentes não são resolvidos por ela.

Uma nova execução da mesma fixture no player Release existente terminou com exit 0,
`phase_end` e zero erros em 240 ticks. O trace registrou 172 pedidos, 24 conclusões do
worker, 10 cálculos síncronos e 144 seleções stale. Destas, 136 não eram o último mapa
exato observado do consumidor e 73 tinham origem em outro contexto; portanto
`--expect-independent` falhou novamente. Com o verificador atualizado, a análise do
trace de grupo anterior ainda identificou duas instâncias observadas repetidamente.
O comando `python -m unittest discover -s tests\python\sky -p 'test_sky_*.py'`
passou com 84 testes, incluindo casos de compartilhamento exato legítimo, identidade
ausente e seleção stale com erro reportado. Não houve alteração de C++ nem rebuild
nesta etapa.

A leitura do código revelou um risco concreto para a vida útil da identidade candidata:
`readfile.cc` preserva UIDs de sessão em undo, enquanto `node_unique_id` em `node.cc`
gera o identificador a partir de `next_node_identifier_seed`, um campo DNA da árvore.
Se um estado anterior da árvore for restaurado e a sequência de criação for repetida, o
mesmo identificador pode voltar a ser gerado para outro nó. Isto é uma possibilidade
derivada do código, não um teste de integração de undo executado. UID do World mais ID do
nó e hash do contexto, sem invalidação ou época de vida, não devem ser usados como chave
persistente até que esse caso e a substituição de instâncias sejam tratados.

Não houve alteração do agendador nesta etapa e não foi executada nova matriz A/B: seguem
pendentes isolamento real, notificação por World, limite de memória e testes de falha,
atraso e teardown. A comparação da seção 5.5 não comprova desempenho desta revisão.

### 5.8 Agendador por consumidor, testes e A/B (Fase 2)

**Implementação.** O estado global (fila única, `in_flight`, `failed_key`, relógio e geração)
foi substituído por `SkyTextureScheduler` (`sky_texture_scheduler.hh`):

- **Identidade**: `SkyConsumerId = (owner_uid, tree_uid, node_id, hash do contexto de grupo)`,
  vinda do inliner (§5.6). Identidade inválida, async desligado ou ausência de fallback próprio
  levam ao caminho **síncrono de referência**.
- **Por consumidor**: uma vaga de fila (preserva `queued_since` ao substituir, evitando fome),
  relógio de staleness, último mapa exato e fallback. O fallback é **somente o último mapa
  exato do próprio consumidor**; capacidade 16 consumidores, TTL ocioso de 5 s.
- **Compartilhado**: apenas mapas exatos (LRU de 4) e uma única computação por chave
  (`computing_`); o cálculo síncrono agora ocorre **fora do mutex**. Consumidores que esperam a
  mesma chave têm a fila descartada ao publicar.
- **Por World**: `intern/sky` guarda geração, relógio pendente (o mais antigo entre os consumidores
  do owner) e época por `session_uid` do World; `KX_Scene` observa apenas o seu World e chama
  `SKY_sky_map_owner_invalidate` no destrutor/troca de World (troca de cena e encerramento).
- **Falha do worker**: é registrada, reportada uma vez e a chave é recalculada de forma síncrona;
  falha ao criar a thread cai no caminho síncrono. `shutdown()` acorda e descarta filas.
- Trace: eventos novos `queue_discard`, `consumer_age` e campos `consumer_*`; o verificador
  ganhou `--report-consumers/--report-json` (idade, stale e gerações por consumidor).

**Testes.** `blender_test --gtest_filter='SkySchedulerTest*'` (12 testes, repetido 20×, todos
passaram): referência/anônimo, Worlds distintos (fallback e relógio próprios), instâncias de
grupo, deduplicação de mapas exatos (1 cálculo para 2 consumidores), mudança contínua
(fila substituída), worker lento + salto após o prazo (síncrono forçado), pausa, falha do worker
(reportada uma vez + retry), época invalidada, capacidade/TTL e shutdown com worker ocupado.
Python: 85 testes passam. **Undo e remoção de nó não têm hook**: `-b` não permite
`ed.undo` e nenhum teste de integração cobre isso; a mitigação é a época por World (teardown),
TTL, compatibilidade de modelo/dimensão e o prazo de 250 ms. É limitação aberta.

**Integração (trace ligado).** Fixture de dois nós: exit 0, sem erros, `--expect-independent`
**passou** (antes falhava): 156 pedidos, 124 seleções stale, 0 `stale_not_last_exact`,
0 desconhecidas, 22 conclusões do worker, 13 síncronas, 40 descartes de fila. Idade por
consumidor (`ms`): ambos `max stale 242`, `max (pendente/conclusão)` 548 e 432; três
mensagens de "limite excedido" (513, 542, 548 ms) apareceram nessa execução, portanto o
limite **não** foi respeitado em todos os casos. Fixture de grupo: duas instâncias com
contextos distintos, sem stale (não varia atmosfera).

**A/B longa** (matriz de §5.5; 3×3600 frames, 120 warm-up, trace desligado, mesma fixture de um
World/um nó; A = binário anterior preservado, B = este; execuções sequenciais, ambiente não
isolado; saídas em `areatest_tmp/perf_gpu/out/sky_phase2_ab/{A_global,B_consumer}`):

| Modo | A p95 / p99 / max (ms) | B p95 / p99 / max (ms) | A sync / stale / pendência máx | B sync / stale / pendência máx |
|---|---|---|---|---|
| `all` | 67,2–68,9 / 143,7–146,4 / 238–264 | 65,2–65,3 / 170,0–174,2 / 250–296 | 138–143 / 1169–1209 / 811–894 ms | 95–97 / 1635–1680 / 320–345 ms |
| `static` | 9,68–9,84 / 10,2–10,3 | 8,82–9,01 / 9,7–10,5 | 0 / 0 | 0 / 0 |
| `pause_after_change` | 8,92–9,03 / 9,7–10,8 | 8,97–9,05 / 9,7–11,0 | 0 / 2 | 0 / 0 |
| `sun_rotation` | 11,2–11,6 / 13,1–14,1 | 11,6–13,0 / 15,0–16,2 | 0 / 0 | 0 / 0 |

Todas as execuções: 3600 frames, `phase_end`, 0 erros da fixture. Leitura honesta: a pendência
máxima por World caiu (≈811–894 → 320–345 ms) e o número de sínteses forçadas caiu, mas o p99
do tick em `all` **piorou** (≈145 → ≈172 ms) e `sun_rotation` p95/p99 também subiu em B; o
p95 de `all` melhorou pouco. Com 3 repetições e sem isolamento do ambiente, isso é
indicativo, não conclusivo. A pendência máxima medida (≤ 345 ms) vem do relógio lógico do
consumidor; **não é** idade apresentada na GPU, e a fixture tem um só consumidor, então não
exercita a interferência entre nós. O limite de 500 ms permanece **não aprovado**: faltam
apresentação GPU, validação visual HDR e a execução de dois nós atingiu 548 ms.

## 6. Próximas ações

1. Medir idade **apresentada** (frame GPU) por consumidor e validar visualmente em HDR; só então
   avaliar o teto de 500 ms (a execução de dois nós ainda excede com 513–548 ms).
2. Investigar por que a conclusão/seleção ultrapassa o prazo de 250 ms em dois nós (retry de
   100 ms do `KX_Scene` e reavaliação do material) e o aumento de p99 em `all`.
3. Hook de remoção de nó/undo no editor (hoje apenas época por World, TTL e compatibilidade).
4. Teste de integração com Worlds/cenas distintos no mesmo player e de troca de cena.
5. Projetar orçamento visual ou LUT interpolada somente se o item 1 mostrar necessidade, com erro
   visual medido.
6. Repetir a matriz com memória e outro backend.

## 7. Fase 1 — controlador persistente de data, localização e perfil

Implementado como pacote Python puro, sem addon, C++, DNA ou RNA novos:
[`scripts/modules/bge_extras/sky/`](../scripts/modules/bge_extras/sky). Importável pelo player e
pelo Blender sem registrar nada.

| Módulo | Conteúdo |
|---|---|
| `solar.py` | Posição solar (NOAA/Meeus, escrita do zero; o GPL-3 do Sun Position não foi copiado), polos exatos via `atan2`, refração, norte, DST, `day_status` (dia/noite polar). |
| `clock.py` | `SimClock`: data como ordinal inteiro + segundos do dia, pausa, `time_scale`, duração do dia, saltos, estado serializável, saturação em 0001/9999. |
| `profile.py` | `Curve` PCHIP monótona periódica (hora) ou por elevação (graus); `Channel` FIXED/CURVE com `base × multiplicador × curva`, limitado a [0, 1000]; presets `neutral_v1` e `day_cycle_v1` (artísticos, não calibrados). |
| `config.py` | `SkyConfig`/`SunObjectConfig`, JSON versionado na ID property `bge_sky` do World (vai no `.blend`), validação com `Issue`, chaves desconhecidas ignoradas. |
| `controller.py` | `SkyController`: dono único por nó, escrita só de valores alterados, detecção de driver/action (conflito = ERROR), sync opcional do objeto Sun (posição/rotação, nunca a energia), API de jogo `set_time/date/paused/time_scale/day_length`, `jump_*`, `set_location`, `set_channel`, `to_state/restore_state`. Falhas em runtime desativam o controlador e registram Issue em vez de levantar exceção. |
| `game.py` | `start/update/tick(cont)/stop/get/issues` para controlador Python de módulo; `dt` determinístico `timeScale/logicTicRate`. |

Config ausente ou `automatic=False` não escreve nada no nó. `sky_type` aceito:
`SINGLE_SCATTERING` e `MULTIPLE_SCATTERING` (Preetham/Hosek ignoram Air/Aerosols/Ozone e são
rejeitados com mensagem).

### Testes e resultados

Todos executados em 2026-12-06 neste repositório:

| Comando | Resultado |
|---|---|
| `python -m unittest discover -s tests/python/sky -p "test_sky_*.py"` | 69 testes OK (relógio, solar, curvas, config, controlador com fakes) |
| `blender.exe -b --factory-startup --python tests\python\sky\bl_sky_controller.py` | 12 aprovados, 0 falhas, 0 skips: nó real e valores RNA exatos, extremos 0/1000, round-trip de `.blend` e cópia do World, driver e action reais detectados, nó removido, dois Worlds, sync do Sun, comparação com o Sun Position instalado em 16 casos (pior separação angular 0,0045°) |
| `blender.exe -b --factory-startup --python tests\python\sky\make_game_fixture.py -- <dir>` + `blenderplayer.exe <dir>\sky_game_on.blend` / `sky_game_off.blend` (check em `tests/python/sky/game_sky_check.py`, relatório em `$BGE_SKY_CHECK_OUT`) | standalone: 9/9 checagens com config e 2/2 sem config |
| mesma fixture via `blender.exe <blend> --python sky_embedded_runner.py` (timer) | embedded: 9/9 e 2/2 |

As checagens de jogo cobrem: início, nó igual ao controlador, mudança contínua, pausa sem escritas,
`set_time`, objeto Sun sobre a esfera de distância configurada, energia da luz intocada, ausência
de erros de runtime e World sem config intocado. O pacote precisa estar em
`<build>/bin/Release/5.4/scripts/modules/bge_extras/sky` (cópia feita pelo install/build; a cópia
manual foi usada neste teste).

### Pendências da Fase 1

- O painel de authoring agora está em `scripts/startup/bl_ui/properties_world.py`: cria a
  configuração, aplica os perfis `Neutral`/`Day Cycle`, mostra localização/data/canais e permite
  ativar ou desativar atualizações. Não há integração de UI com o Sun Position, e o addon continua
  opcional.
- O painel ainda não edita interativamente todos os pontos das curvas; a edição detalhada continua
  disponível pela API Python (`config.save`).
- Não testados: undo/redo, dados linkados/library override, várias cenas simultâneas no jogo,
  hot-reload de módulo, memória e overhead medido do controlador por tick.
- Os presets são artísticos e não foram validados visualmente contra referência.
- O gate "addon ausente preserva comportamento" é coberto pelo design (nenhuma dependência) e pelo
  teste sem config, mas o Sun Position só foi usado como referência numérica.

## 8. Erro HDR das aproximações numéricas (Fase 2, passo 1)

**Objetivo.** Quantificar o erro de cada aproximação da tabela do §4.2 do plano contra a
implementação de referência (passos 64/64, transmitância 256×64, ozônio log-normal, perfil
molecular `powf`, amostras uniformes, multiescatering por amostra), antes de qualquer
histerese/quantização.

**Método.** `source/blender/nodes/intern/sky_hdr_error_tests.cc` reimplementa o modelo com uma chave
por aproximação (ablação) e a configuração de produção. Teste `sky_hdr_error.production_matches_runtime`
(sempre executado) confirma que a configuração de produção do harness reproduz
`SKY_multiple_scattering_*` (p99,9 < 0,01 stop no mapa; disco < 0,1%). O relatório
(`sky_hdr_error.report`) só roda com `BGE_SKY_HDR_REPORT=<json>`; resumo por
`tests/python/sky/summarize_hdr_error.py <json> [--cells]`.

```powershell
$env:BGE_SKY_HDR_REPORT='K:\Blitz-Engine\blitz-engine\docs\sky_hdr_error_report.json'
blender_test.exe --gtest_filter='sky_hdr_error.*'     # ~190 s (CPU, Release)
python tests\python\sky\summarize_hdr_error.py docs\sky_hdr_error_report.json --cells
```

Matriz: 108 cenários = elevação solar {60, 30, 10, 3, 0, −3, −6, −12, −18}° × atmosferas {neutra, limpa
(aerosol 0,25), turva (aerosol 4), ozônio 3×, sem ozônio, ar 2×} × altitude {1 m, 3000 m}; mapa
512×256 (`GPU_SKY_*`), disco com 0,0095 rad. Fases: dia (≥10°), sol baixo (0–10°), crepúsculo (<0°).
Regiões por elevação do pixel: zênite (≥30°), meio (10–30°), horizonte (0–10°), abaixo do horizonte,
auréola (<10° do Sol). Erro em **stops** = |log2((Y_teste+0,001)/(Y_ref+0,001))| sobre a luminância XYZ
linear (piso 0,001 ignora quase-preto); croma = distância xy CIE onde ambos têm Y ≥ 0,01. Sem
tonemapping, sem exposição.

**Limiares (propostos e fixados no código antes da primeira medição; sem revisão humana ainda):**
média ≤ 0,02 stop, p99 ≤ 0,10, p99,9 ≤ 0,25, p99 de croma ≤ 0,005; disco ≤ 0,05 stop e 0,005 de croma.
Percentis vêm de histograma (resolução ~2,3%).

> **Nota de 2026-12-29 sobre o harness:** os arquivos `sky_hdr_error_tests.cc` e
> `summarize_hdr_error.py` citados acima não estavam no histórico git nem em disco (só restavam
> `.pyc` antigos em `tests/python/sky/__pycache__`). Foram recriados a partir da especificação desta
> seção e registrados no CMake (ver §9). Os números históricos de 2026-12-08 abaixo ficam preservados
> sem alteração; as comparações de antes/depois da correção de base usam a baseline **re-medida** pelo
> harness recriado na mesma máquina (§9).

### Resultado (pior célula de cada métrica, contra a referência 64/64)

| Aproximação isolada | média (stops) | p99 | p99,9 | croma p99 | disco (stops / croma) | Veredito |
|---|---:|---:|---:|---:|---:|---|
| Passos 12/8, amostras uniformes | 0,91 | 3,63 | 3,98 | 0,138 | 1,16 / 0,018 | **reprovado** (15/15 células) |
| Amostras quadráticas, 64/64 | 0,07 | 0,21 | 0,22 | 0,007 | 0 | reprovado (5 células, perto) |
| Passos 12/8 + quadráticas | 0,10 | 1,12 | 1,12 | 0,038 | 1,16 / 0,018 | reprovado (13 células) |
| Transmitância LUT 64×16 | 0,22 | 1,38 | 2,69 | 0,195 | **3,86 / 0,107** | **reprovado** (14 células) |
| Disco da LUT 256×64 | 0 | 0 | 0 | 0 | 0,73 / 0,022 | reprovado só no disco |
| Multiescatering LUT 32×32 | 0,10 | 0,20 | 0,20 | 0,009 | 0 | reprovado (9 células, crepúsculo) |
| `max(cos,0)` no termo do solo | 0,0000 | 0,0005 | 0,0014 | 0,0001 | 0 | **aprovado** |
| Ozônio tent | 0,11 | 0,31 | 0,32 | 0,031 | 0,34 / 0,018 | reprovado (15 células) |
| Molecular `exp(-h/8)` | 0,14 | 0,62 | 0,79 | 0,051 | 0,50 / 0,017 | reprovado (15 células) |
| **Produção (todas juntas)** | **0,52** | **2,00** | **3,16** | **0,214** | **4,80 / 0,103** | **reprovado** (15/15 + disco) |

Pior caso da produção: auréola em sol baixo (média 0,52 stop, máx. 2,8) e crepúsculo (p99,9 3,16 stops,
croma 0,21); disco com sol baixo/crepúsculo até 4,8 stops (a LUT 64×16 subestima a extinção perto do
horizonte). Em dia aberto, média 0,06–0,08 stop e p99 de 0,1–0,4 stop. Nenhum pixel negativo.

Perfis (independente do renderer): coluna de ozônio do tent = **79,8%** da log-normal (pico da
log-normal em 22,95 km, não 25 km; diferença máxima = 26% do pico); coluna molecular de `exp(-h/8)` =
**93,9%** da de `powf`, com diferença relativa de até 170% onde a densidade de referência ainda
> 1e-3 (alta atmosfera). Ou seja, esses dois itens mudam a profundidade óptica total, não só a forma.

**Controle da referência.** Uma solução convergida (256/512 passos) difere da referência 64/64 em até
0,32 stop (p99) e 0,39 (p99,9), principalmente na auréola e abaixo do horizonte em dia aberto; disco
0,07 stop. Logo a referência 64/64 também reprova os limiares em 6 células e o erro "contra
referência" de itens pequenos (quadrática, MS LUT) é parcialmente erro de quadratura da própria
referência. O JSON traz ambas as comparações (`variants` e `variants_vs_converged`); as conclusões
acima valem para as duas, exceto quadrática 64/64, cujo erro contra a convergida é 0,30 (p99) e que
não pode ser separada do ruído de quadratura.

**Limites desta medição.** Só CPU e só o mapa XYZ linear/disco; sem exposição, tonemapping, reflexos,
superfícies nem sequência temporal; sem revisão visual humana, e os limiares ainda não foram
aprovados. Não mede o jitter/TAA (removido) nem a interação com a rotação. A "convergida" é uma
quadratura mais fina do mesmo modelo, não uma referência física independente (Cycles/path tracer).

### Conclusões e ações propostas (ainda não aplicadas ao código de produção)

1. A configuração de produção atual **não cumpre** os limiares propostos; não declarar equivalência
   visual (§6.3). Qualquer histerese/quantização (passo 2 do plano) **fica bloqueada** até corrigir
   o erro de base.
2. Maiores contribuições: (a) passos 12/8 uniformes seriam inaceitáveis, a distribuição quadrática
   recupera a maior parte; (b) a **LUT de transmitância 64×16** domina o erro do disco e do
   crepúsculo; (c) ozônio tent e `exp(-h/8)` alteram a coluna óptica em 20% e 6%.
3. Ordem sugerida de reversão/ajuste, cada passo remedido com este mesmo harness: ozônio log-normal e
   `powf` (custo de CPU a medir, só entram no passo de transmitância, que já é pré-calculado por LUT);
   transmitância do disco por ray marching direto (2 amostras por mapa, custo desprezível) em vez da
   LUT; LUT de transmitância em parametrização não linear (mais amostras perto do horizonte) ou
   256×64; só depois reavaliar passos/MS LUT. O `max(cos,0)` já é equivalente e pode ficar.
4. Rodar o relatório de novo após cada mudança; comparar custo de CPU contra a baseline (§4.1) antes
   de aceitar.

## 9. Erro HDR pós-correção de base (passo 1 da ação recomendada, 2026-12-29)

### Harness recriado e registro no CMake

- **Arquivos recriados e registrados no CMake:** `source/blender/nodes/intern/sky_hdr_error_tests.cc`
  (em `source/blender/nodes/CMakeLists.txt`: `TEST_SRC`, `TEST_INC` com `intern/sky/include` e
  `intern/sky/source`, `TEST_LIB` com `bf_intern_sky`) e `tests/python/sky/summarize_hdr_error.py`. Sem
  mudança de layout DNA/RNA nem de API pública fora de `intern/sky`.
- **Modelo do harness:** classe `Model` parametrizada por `ApproxConfig`. A **referência 64/64** usa
  passos uniformes 64/64, LUT de transmitância 256×64, ozônio log-normal, perfil molecular `powf`,
  multiescatering analítico por amostra (sem MS LUT, como em `6df8a450bfb~1`) e disco por ray marching
  direto de 64 passos (como o `SKY_multiple_scattering_precompute_sun` original). A **convergida** usa
  passos 256/512 uniformes (demais parâmetros de referência). As fórmulas restauradas foram conferidas
  contra as razões de coluna de §8: coluna do tent / log-normal = **79,79%**, pico da log-normal em
  **22,93 km** e coluna `exp(-h/8)` / `powf` = **93,89%**.
- **Matriz e métricas:** 108 cenários (9 elevações {60, 30, 10, 3, 0, −3, −6, −12, −18}° × 6 atmosferas ×
  2 altitudes {1 m, 3000 m}), mapa 512×256 (stride 4) e disco 0,0095 rad. Cinco células por cenário:
  zênite (≥30°), meio (10–30°), horizonte (0–10°), abaixo do horizonte (<0°) e auréola (<10° do Sol,
  sobreposta às faixas). Stops = |log2((Y_t+0,001)/(Y_r+0,001))| na luminância Y de XYZ linear; croma =
  distância xy CIE onde ambos Y ≥ 0,01. Percentis via histograma log-espaçado (4096 bins), diferente do
  histograma de ~2,3% do script original. Resumo de cada variante = máximo entre as 540 células de
  média/p99/p99,9/croma p99 e máximo entre os 108 cenários de disco (máx. entre borda inferior e superior
  para stops e croma). O JSON contém `variants` (contra 64/64), `variants_vs_converged` (contra 256/512),
  `controls.reference_vs_converged`, `phases`, `cpu_ms` por variante e `runtime_cpu` medido nas funções
  reais `SKY_multiple_scattering_*`.
- **Testes GTest:** `sky_hdr_error.production_matches_runtime` (sempre executado; compara o
  `production_config()` do harness contra `SKY_multiple_scattering_precompute_texture` e
  `SKY_multiple_scattering_precompute_sun`, exigindo p99,9 < 0,01 stop no mapa e erro relativo < 0,1% no
  disco) **passou nas 5 execuções**. `sky_hdr_error.report` só calcula/escreve o JSON com
  `BGE_SKY_HDR_REPORT=<json>` e passa; a avaliação dos limiares fica em `summary.pass` e na tabela do
  script Python, para não quebrar CI enquanto os limiares não têm aprovação humana.
- **Como foi executado:** a build tree `build_windows_Release_x64_vc17_GTests` não tinha nenhum `.exe` de
  teste compilado (compilar `bf_nodes` + `blender_test` levaria horas). Compilou-se o **mesmo**
  `sky_hdr_error_tests.cc` isoladamente com MSVC `/O2 /Ob2 /DNDEBUG /MD` + `WITH_TBB` + TBB pré-compilado
  (`lib/windows_x64/tbb`) + `extern/gtest`, linkando `sky_multiple_scattering.cpp` real a cada passo
  (script local `areatest_tmp/sky_hdr/build_runner.bat`, não commitado). Cada matriz levou ~218–245 s.
  JSONs e resumos por etapa em `areatest_tmp/sky_hdr/` (`baseline_before.json`, `step1.json`,
  `step2.json`, `step3_lut256.json`, `step4_final.json` e `*_summary.txt`).

### Comparação com 2026-12-08 (§8) e controle da referência

O harness recriado **não reproduziu os agregados absolutos** da tabela de §8 (o script original perdido
tinha diferenças de agregação/máscaras que não conseguimos recuperar integralmente). Na baseline
re-medida na mesma máquina/compilador, a produção antiga deu **média 1,392, p99 3,652, p99,9 3,921, croma
0,3115, disco 16,84/0,214** (contra 0,52/2,00/3,16/0,214/4,80 em §8). Os **discos** das ablações de
passos (1,16/0,018), ozônio tent (0,34/0,018), molécula `exp(-h/8)` (0,50/0,017), quadrática (0) e
`max(cos,0)` (0) e vários **p99** (quadrática 0,217 vs 0,21; 12/8+quadrática 1,119 vs 1,12; MS LUT 32×32
0,205 vs 0,20) bateram com §8. Por isso o antes/depois abaixo usa **somente** a baseline re-medida no
mesmo harness e máquina, sem misturar absolutos da medição antiga.

**Piso de quadratura da referência:** contra a convergida 256/512, a própria referência 64/64 tem
**média 0,202, p99 0,435, p99,9 0,435, croma p99 0,0113** e reprova **99/540** células nos limiares
propostos. A referência com amostras quadráticas (`quadratic_64_64`) tem p99 0,404 contra a convergida.
Logo os limiares propostos (média 0,02, p99 0,10, croma 0,005) são **mais apertados que o próprio erro de
quadratura da referência 64/64 contra a convergida**: precisam de revisão humana (referência convergida
e/ou limiares relativos ao piso de quadratura, além do A/B visual de §6.3).

### Resultado por etapa de correção (pior célula de 540; disco máx. sobre 108)

- **Baseline (produção antiga):** passos 12/8 (uniforme na LUT de transmitância, quadrático no mapa),
  LUT 64×16, MS LUT 32×32, ozônio tent, molécula `exp(-h/8)`, disco pela LUT.
- **Passo 1:** ozônio log-normal + perfil molecular `powf` restaurados.
- **Passo 2:** transmitância do disco por ray marching direto de 64 passos (`SUN_TRANSMITTANCE_STEPS`)
  em `sun_transmittance` (substitui `lookup_sun_transmittance`), sem usar a LUT; mantém o snapshot de
  densidades do mapa publicado via `SkyLutCache`.
- **Passo 3a:** LUT de transmitância **256×64 linear**, mantendo passos 12/8 e MS LUT 32×32.
- **Final (passos 3a + reavaliação):** passos **32/32**, MS LUT **64×64**, LUT 256×64, distribuição
  quadrática e `max(cos,0)` mantidos.

| Etapa | média (stops) | p99 | p99,9 | croma p99 | disco (stops / croma) | Células reprovadas (mapa / disco) |
|---|---:|---:|---:|---:|---:|---|
| Baseline re-medida | 1,392 | 3,652 | 3,921 | 0,3115 | 16,84 / 0,2137 | 489/540 mapa; 61/108 disco |
| Passo 1 (log-normal + `powf`) | 1,179 | 3,217 | 3,486 | 0,3002 | 16,42 / 0,2013 | 462/540; 50/108 |
| Passo 2 (+ disco RM 64 direto) | 1,179 | 3,217 | 3,486 | 0,3002 | **0,000 / 0,0000** | 462/540; **0/108** |
| Passo 3a (+ LUT 256×64 linear; 12/8, MS 32×32) | 0,789 | 1,119 | 1,119 | 0,0606 | **0,000 / 0,0000** | 420/540; 0/108 |
| **Final (LUT 256×64, passos 32/32, MS 64×64)** | **0,215** | **0,220** | **0,221** | **0,0112** | **0,000 / 0,0000** | **149/540; 0/108** |

Controle de quadratura (referência 64/64 **contra a convergida**): média 0,202, p99 0,435, p99,9 0,435,
croma 0,0113 (99/540 células; disco 0,07/0,002). Produção final **contra a convergida**: média **0,194**,
p99 **0,405**, p99,9 **0,410**, croma p99 **0,0151**, disco **0,000/0,0000**, 124/540 células fora dos
limiares propostos — ou seja, no piso de quadratura da referência contra a convergida. Por fase na
produção final contra ref 64/64: dia média/p99 0,215/0,220, sol baixo 0,107/0,195 e crepúsculo
**0,100/0,101** (na baseline: crepúsculo 0,938/3,652 e sol baixo 1,392/2,713). Nenhum pixel negativo.

### Reavaliação de LUT não linear, passos e MS LUT

- **LUT não linear vs 256×64 linear:** testada parametrização não linear concentrando texels perto do
  horizonte e do solo (expoente 2 em `u` e `v`, com inversa exata no lookup) em 256×64: média 0,822, p99
  1,123, croma p99 0,0709 — **não melhorou** a linear 256×64 (0,789/1,119/0,0606) e adicionaria `powf` por
  amostra no laço interno. Escolhida a **256×64 linear** (bilinear inalterada, mesma resolução da
  referência).
- **Passos 12/8 e MS LUT 32×32 depois da LUT 256×64** (linhas da matriz final; todas com log-normal,
  `powf` e disco RM 64 direto):

| Config | média ref | p99 ref | croma ref | p99 conv | células fora (ref / conv) | LUT p50 harness (ms) | Mapa p50/p95 harness (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|
| LUT 256×64, passos 12/8, MS 32×32 | 0,789 | 1,119 | 0,0606 | 1,187 | 420 / 447 | 1,95 | 9,73 / 18,37 |
| LUT 256×64, passos 32/32, MS 32×32 | 0,215 | 0,221 | 0,0152 | 0,405 | 337 / 326 | 4,92 | 34,42 / 66,62 |
| **LUT 256×64, passos 32/32, MS 64×64 (final)** | **0,215** | **0,220** | **0,0112** | **0,405** | **149 / 124** | **4,52** | **33,47 / 66,18** |
| LUT 256×64, passos 64/64, MS 64×64 | 0,210 | 0,217 | 0,0126 | 0,404 | 141 / 89 | 8,54 | 67,03 / 122,51 |

Conclusão: manter passos 12/8 deixava p99 de mapa 1,12 stop (vs ref e 1,19 vs convergida), ~6× o piso de
quadratura — base ruim para receber histerese. Passos **32/32** capturam praticamente todo o ganho (subir
para 64/64 muda p99 de 0,220 para 0,217 contra ref e 0,405 para 0,404 contra convergida, dobrando o custo
do mapa). A MS LUT **64×64** não mudou o tempo de mapa (mesmo lookup bilinear) e melhorou croma
(0,0152 → 0,0112) e células reprovadas contra ref (337 → 149). Mantém-se `max(cos,0)` (já equivalente) e
a distribuição quadrática com jitter 0,5.

### Custo de CPU e memória

Medido chamando `SKY_multiple_scattering_*` diretamente no binário standalone do harness (MSVC `/O2` +
TBB), **não** dentro do `blender.exe` completo — os 71,7 ms p50 de §3 foram medidos no binário Blender
em outro contexto e não servem de denominador direto. Mapa quente = `precompute_texture` 512×256 com
snapshot em cache (varia elevação solar, que não entra na key da LUT); LUT fria = construção do snapshot
via `precompute_sun` com densidades únicas; miss frio total = LUT fria + 1º mapa.

| Etapa | Mapa quente p50 / p95 (ms) | LUT fria p50 (ms) | Miss frio total p50 / p95 (ms) | Disco quente p50 / p95 (µs) |
|---|---:|---:|---:|---:|
| Baseline | 5,06 / 12,13 | 0,11 | 5,35 / 10,13 | 0,1 / 0,2 |
| Passo 1 (log-normal + `powf`) | 7,73 / 10,95 | 0,20 | 8,08 / 10,31 | 0,1 / 0,2 |
| Passo 2 (+ disco RM 64) | 7,65 / 13,06 | 0,21 | 8,32 / 10,90 | 5,9 / 6,5 |
| Passo 3a (LUT 256×64; 12/8, MS 32) | 8,58 / 13,25 | 1,58 | 9,08 / 15,62 | 8,1 / 8,4 |
| **Final (32/32, LUT 256×64, MS 64×64)** | **27,17 / 32,88** | **4,08** | **33,53 / 41,73** | **5,8 / 8,4** |

- Ozônio log-normal e `powf` **também** custam no laço de `get_inscattering` (via
  `get_atmosphere_collision_coefficients`), não só no pré-cálculo da LUT como supunha §8: subiram o mapa
  quente de ~5,1 para ~7,7 ms p50.
- O disco por ray marching direto custa **~6–8 µs por chamada** (contra ~0,1 µs da LUT): desprezível na
  thread principal. Entre execuções, o p50 desse timer variou de 5,8 a 8,1 µs (ruído de timer).
- Passos 32/32 multiplicam o custo de CPU do mapa (~8,6 → ~27,2 ms p50 no mapa quente), mas o miss frio
  total continua em **~33,5 ms p50 / ~41,7 ms p95**, bem abaixo do prazo de fallback síncrono de 250 ms
  (`SKY_MAP_CACHE_SYNC_DEADLINE_MS`) e do teto de 500 ms. O efeito em `all` no agendador (com worker e
  contenção) ainda precisa ser medido nos smokes do player — não inferir aprovação de 500 ms aqui.
- **Memória por snapshot de `SkyLutCache`:** passa de 32 KiB (16 KiB LUT T + 16 KiB MS) para **320 KiB**
  (256 KiB LUT T 256×64 + 64 KiB MS 64×64). Com capacidade 8, o teto do cache sobe de ~256 KiB para
  **~2,5 MiB**. Comentário de tamanho em `sky_multiple_scattering.cpp` atualizado.

### Build Release e smoke do binário rebuildado

- Build incremental oficial via MSBuild 17.14 (VS 2022, `Configuration=Release`, `Platform=x64`,
  `VC_ExecutablePath_x86_x64` apontando para MSVC 14.44.35207 HostX64 como em `blitz_make.bat`) dos
  projetos `bf_intern_sky`, `blender` (`source/creator/blender.vcxproj`) e `blenderplayer` na build tree
  `K:\Blitz-Engine\build_windows_Release_x64_vc17_Release`: **0 erros, 0 avisos** no `bf_intern_sky` e
  links concluídos (`blender.exe` e `blenderplayer.exe` regenerados em `bin/Release/`).
- Smoke headless EEVEE (`blender.exe -b --factory-startup`, script local
  `areatest_tmp/sky_hdr/smoke_sky_release.py`): World com `ShaderNodeTexSky`
  `sky_type='MULTIPLE_SCATTERING'`, `sun_disc=True`, `sun_size=0,0095`, renders 64×64 OPEN_EXR em
  sol baixo (5°), crepúsculo (−3°) e atmosfera turva/ozônio 3× (air=2, aerosol=4, ozone=3). Os três
  renders terminaram com exit 0 e pixels finitos não pretos (`SMOKE_OK`; primeiro render 1845 ms com
  compilação de shaders, seguintes ~251 ms e ~253 ms — tempos de frame completos, não só do mapa).
  Build do target CMake `blender_test` completo (requer `bf_nodes` inteiro) e smoke do player standalone
  **não foram executados** nesta rodada.

### Estado dos gates

- **Limiares seguem SEM aprovação humana** e a produção final ainda não cumpre os valores propostos
  (0,02/0,10/0,25/0,005), embora tenha atingido o piso de quadratura da referência contra a convergida e
  erro zero no disco. A escolha de limiares (e da referência de comparação do gate) é decisão humana.
- **Histerese/quantização (passo 2 do plano) não foi implementada** e continua bloqueada até a aprovação
  humana dos limiares + revisão visual HDR. Também seguem pendentes idade apresentada na GPU ≤ 500 ms com
  dois nós e memória/backend/Worlds distintos.

Comandos (Git Bash, uma linha cada):

- Relatório via `blender_test` (após build do target `blender_test` na config com `WITH_GTESTS=ON`):
  `BGE_SKY_HDR_REPORT=K:/Blitz-Engine/blitz-engine/areatest_tmp/sky_hdr/report.json blender_test.exe --gtest_filter='sky_hdr_error.*'`
- Resumo do JSON:
  `python tests/python/sky/summarize_hdr_error.py areatest_tmp/sky_hdr/report.json --cells`

## 10. Limiares aprovados, normalização de key e idade apresentada (2026-12-29)

Esta seção cobre a segunda rodada do passo 2 do plano: aprovação humana dos limiares, normalização da
key do mapa com a mesma normalização nos valores da LUT, A/B no player e medição da idade apresentada
com dois nós. Não implementa compute GPU nem interpolação de texturas entre mapas (passos seguintes da
árvore de decisão da Fase 2).

### 10.1 Limiares aprovados (registro explícito)

O usuário aprovou os limiares em 2026-12-29 seguindo a recomendação de ancorá-los na referência
**convergida 256/512** e no piso de quadratura da referência 64/64 (os números antigos de 08-12 —
média 0,02, p99 0,10, croma 0,005, disco 0,05 — reprovam a própria referência 64/64 contra a
convergida, cujo controle medido é média 0,202, p99 0,435, croma 0,0113 e disco 0,07 stops). Valores
fixados agora em `sky_hdr_error_tests.cc` e gravados no JSON:

| Limiar aprovado | média (stops) | p99 | p99,9 | croma p99 | disco (stops / croma) |
|---|---:|---:|---:|---:|---|
| Valor | 0,25 | 0,50 | 0,50 | 0,02 | 0,10 / 0,005 |

Avaliado tanto em `variants` (contra ref 64/64) quanto em `variants_vs_converged` (contra convergida).
`thresholds_approved_by_human` passou para `true` e o JSON preserva os valores antigos em
`proposed_thresholds_2026_12_08`. O teste `sky_hdr_error.report` agora falha (GTest `EXPECT_TRUE`) se a
variante `production` não passar nesses limiares em ambas as comparações. Segue recomendada revisão
visual humana de sequências HDR (§6.3) para popping/ghosting/bandas.

### 10.2 O que mudou no código

- **Disco sem LUT e sem tocar em `SkyLutCache`:** a transmitância do disco usa a função pura
  `ray_march_sun_transmittance` (64 passos, `SUN_TRANSMITTANCE_STEPS`) diretamente com as densidades e
  a elevação **contínuas exatas atuais** em `SKY_multiple_scattering_precompute_sun`. Antes, o disco
  ray-marchava via snapshot `sms->sun_transmittance` (que fazia `SkyLutCache::acquire` com as
  densidades do mapa publicado). Como o disco não lê LUT de transmitância desde a etapa anterior, remover
  o `acquire` elimina mutex, lock de cache e possíveis builds/evicções de LUT provocadas pelo disco na
  thread principal, e impede que a quantização de densidades do mapa perturbe o brilho do disco.
- **Normalização de key compartilhada:** `SkyMapKeyQuantization`, `sky_quantize_angle`,
  `sky_quantize_density` e `normalize_sky_map_key` em `sky_texture_scheduler.hh` (header-only).
  Aplicada aos **valores** da key em `node_shader_tex_sky.cc` antes de `sky_texture_cache_acquire`:
  - `parameters[0]` (elevação usada só para construir o mapa): passo de **0,1°** (`round`);
  - `parameters[2..4]` (densidades Air/Aerosols/Ozone): grade geométrica relativa de **3%**
    (`exp(round(log(d)/log(1,03)) * log(1,03))`; 0 continua 0);
  - `parameters[1]` (altitude) fica **inalterada**;
  - `sun_elevation` lógico local (posição do disco via `sun_params`), `sun_rotation` do shader, relógio
    e posição lógica solar **não** são quantizados.
- **Consistência key/LUT e isolamento DCC:** como `normalize_sky_map_key` altera os valores da key e
  `sky_texture_map_compute(key)` passa esses mesmos floats a `precompute_texture` (que chama
  `SkyLutCache::acquire` com eles), a chave da LUT é bit-idêntica aos floats normalizados da key do
  mapa. O mapa `SkyLutCache` não faz arredondamento próprio para chaves externas (evita snapshot
  construído com valor diferente da chave). A normalização só ocorre quando
  `SKY_sky_map_async_enabled()` é verdadeiro (caminho de jogo ativado por `KX_Scene`): o viewport DCC
  não habilita async e continua com keys exatas. Opt-out em jogo por `BGE_SKY_KEY_QUANT=0` (padrão ligado
  no caminho de jogo; adoção global da Fase 2 continua sujeita aos gates do plano).
- **Trace opt-in de apresentação:** `gpu_submit` passou a incluir `&consumer_id` (antes `consumer_*` ia
  zerado); `KX_KetsjiEngine.cpp` emite `BGE_SKY_FRAME_PRESENT t_ms=...` logo após `SwapBuffers()` (em
  `SwapBuffersNow` e no ramo sem render-ahead de `EndFrame`), somente quando `BGE_SKY_PRECOMPUTE_TRACE`
  está definido. Sem `GPU_finish`, sem readback e sem flush extra.

### 10.3 Escolha dos passos de quantização medida em HDR

Armadilha evitada na primeira matriz de teste: as elevações inteiras originais (60°, 30°, 10°, ...) caíam
exatamente sobre os degraus 0,25°/0,5°/1° e tornavam a quantização no-op. A matriz passou a usar
elevações fora da grade (`{60.13, 30.19, 10.11, 3.23, 0.19, -3.17, -6.11, -12.29, -18.13}°`) e o disco
com parâmetros contínuos exatos. Resultados (piores células, contra ref 64/64 / contra convergida):

| Passo testado | média ref / conv | p99 ref / conv | croma p99 ref / conv | Resultado |
|---|---:|---:|---:|---|
| Elev 0,25° só | 0,216 / 0,213 | 0,231 / 0,405 | **0,027** / **0,027** | Reprovado (croma > 0,02) |
| Elev 0,5° + dens 3% | 0,370 / 0,351 | 0,590 / 0,588 | 0,048 / 0,044 | Reprovado |
| Dens 3% só (elev exata) | 0,218 / 0,198 | 0,224 / 0,408 | 0,011 / 0,015 | Aprovado (mas não gera hit quando elev muda) |
| **Elev 0,1° + dens 3% (escolhido)** | **0,218 / 0,176** | **0,225 / 0,408** | **0,010 / 0,014** | **Aprovado, margem boa** |
| Elev 0,15° + dens 3% | 0,219 / — | 0,256 / — | 0,0194 / — | Aprovado, mas perto do limite de croma |

Escolhido **0,1° / 3%** pela folga nos dois tipos de referência (0,15° deixa croma em 0,0194, perto de
0,02). Resultado final da produção com esses passos em `final_quant_prod.json` (`sky_hdr_error.*` =
2 testes PASSARAM):

- `production` (32/32, LUT 256×64, MS 64×64, log-normal, `powf`, disco RM 64 direto, quant 0,1°/3%):
  - contra ref 64/64: média **0,218**, p99 **0,225**, p99,9 **0,225**, croma **0,0100**, disco
    **0,000 / 0,000** — **0/540 células e 0/108 discos fora**;
  - contra convergida 256/512: média **0,176**, p99 **0,408**, p99,9 **0,410**, croma **0,0139**, disco
    **0,07 / 0,002** — **aprovado**;
  - `production_matches_runtime`: PASSOU (p99,9 < 0,01 stop e disco < 0,1% contra `SKY_*` real).
- Controle sem quantização (`production_unquant`) também passa (ref 0,215/0,220; conv 0,199/0,405).
- **Alternativa 12/8 + MS 32×32 com mesma quantização foi REPROVADA** pelos limiares aprovados: média
  **0,752**, p99 **1,075**, croma **0,057** (mesmo tendo mapa de harness ~3,8× mais barato: p50 7,92 ms
  contra 30,34 ms do 32/32). Portanto **12/8 não foi restaurado**: violaria a aprovação de qualidade.

### 10.4 Custo de CPU e memória após a rodada

Em `SKY_multiple_scattering_*` no binário standalone do harness (MSVC `/O2` + TBB):

| Métrica | Antes da rodada de qualidade (12/8 + LUT 64×16 + tent/exp8) | Final 32/32 + quant + disco sem LUT |
|---|---:|---:|
| Mapa quente p50 / p95 | 5,06 / 12,13 ms | 24,48 / 28,22 ms |
| Miss frio total (LUT+mapa, cache limpo) p50 / p95 | 5,35 / 10,13 ms | 28,69 / 35,90 ms |
| Disco (`precompute_sun`) p50 / p95 | ~0,1 µs (LUT) | **4,7 / 8,2 µs** (ray march puro) |

No player real (`BGE_SKY_PRECOMPUTE_PROFILE=1`), por rebuild de material: `map` (chamada ao scheduler)
p50 ~0,02 ms e p95 ~0,03–0,09 ms (main thread quase nunca espera o worker); `sun` ~0,012–0,013 ms;
`upload` (`GPU_image_sky`, cópia de 2 MiB) ~0,14–0,16 ms. Memória por snapshot `SkyLutCache` continua
320 KiB (~2,5 MiB para 8 entradas); pixels LRU de mapas = 4 × 2 MiB = 8 MiB de CPU. Não foi medido RSS de
processo completo.

### 10.5 A/B no player: hits e intervalos (A-B-B-A pareado)

Executado em `blenderplayer_bench.exe` (cópia de `blenderplayer.exe` — ver nota IFEO abaixo), fixture
`sky_phase0_base.blend` (de `sky_phase0.blend1`), 120 warm-up + 900 frames por modo, `sky_phase0_tick.py`
recuperado do `.blend1`. Dois pares por config intercalados (ordem OFF, ON, ON, OFF); valores = média das
2 repetições de `tick_interval_ms`:

| Modo | OFF p95 / p99 | ON p95 / p99 | OFF misses/rebuilds | ON misses/rebuilds | Comentário |
|---|---:|---:|---:|---:|---|
| `static` | 10,33 / 12,42 ms | 10,29 / 12,91 ms | ~1/2 rebuilds totais | ~1/2 | Igual (2 rebuilds em 900 frames) |
| `sun_rotation` | 14,75 / 16,76 ms | 14,71 / 17,39 ms | ~2 misses (99,8% hits) | ~2 misses | Neutro (rotação já era fora da key) |
| `sun_elevation` | 45,20 / 57,52 ms | 40,35 / 56,58 ms | 498,5 / 575 | 506 / 586 | p95 melhora modesta; p99 estatisticamente igual |
| `air_density` | 29,07 / 33,92 ms | 29,59 / 32,91 ms | 281,5 / 1344 | 285 / 1365 | Neutro no limite do ruído |
| `all` | 40,86 / 75,40 ms | 39,94 / 75,03 ms | 567 / 596 | 561,5 / 593 | **Quantização na key não resolveu `all`** |

Leitura honesta do A/B:
- **Por que a key quantizada quase não muda `all`?** Em `all`, o player continua marcando o nó/World via
  RNA a cada escrita, o material é reconstruído independentemente de hit de key (`rebuilds` ≈ 596 OFF e
  593 ON), e o consumidor passa a maior parte do tempo em `stale_fallback` (`map_acquire` na thread
  principal fica em ~0,02 ms). Além disso, a curva sintética de `all` muda elevação a ~0,37°/tick no pico
  (~22,5°/s a 60 fps): um passo de 0,1° é cruzado várias vezes por segundo de forma a quase toda
  atualização ter bin diferente. Reutilizar o mesmo mapa em trajetórias rápidas exigiria passos ≥0,5° que
  reprovaram nos limiares HDR aprovados. Este é o resultado negativo medido que a árvore de decisão da
  Fase 2 previa como critério para avançar (interpolação de LUTs/estados ou compute GPU).
- **Ciclo diurno com ritmo realista** (fixture nova `sky_daycycle_fixture.blend`, dt lógico fixo 1/60 s):
  - Dia de **120 s**: p95/p99 tick OFF 37,35/58,34 ms → ON 35,0/52,4 ms (ganho modesto ~6–10% no p99).
  - Dia de **600 s** (10 min): mesmo sem quantização, 98,3% dos rebuilds já eram hits (LRU de 4 entradas)
    e p95/p99 OFF era **14,37/21,22 ms** (ON 14,09/23,10 ms) — ciclo lento já está em ritmo confortável.

### 10.6 Idade apresentada com dois nós (teto de 500 ms)

Fixture `sky_multi_fixture.blend` construída por `make_multi_sky_fixture.py` (reconstruído de `.pyc`
com bytecode `co_code` e constantes idênticos, verificado com Python 3.11) e `game_sky_multi_tick.py`
(idem). Player com `BGE_SKY_PRECOMPUTE_TRACE=1`. Novo analisador `tests/python/sky/analyze_presented_age.py`
(sem `bpy`, stdlib): para cada consumidor acompanha o último `gpu_submit` (geração ligada no material e
flag `stale_fallback` vs `exact_map`) e cruza com cada `BGE_SKY_FRAME_PRESENT` (ordem garantida: no
render-ahead, `SwapBuffersNow` do frame seguinte corre antes do novo `RenderAfterCameraSetup`/material
build da próxima frame). Métricas por consumidor:
- `logical_to_exact_present_ms`: do timestamp do primeiro pedido lógico do episódio stale até o primeiro
  `SwapBuffers` após seleção de material com mapa **exato** (`stale=false`) — janela total do pedido até
  estar apresentado;
- `select_to_exact_present_ms`: da seleção do mapa exato no `gpu_submit` até o primeiro `SwapBuffers`
  com ele;
- `max_stale_span_ms`: intervalo entre o primeiro e o último `SwapBuffers` dentro da sequência stale.

Resultados em **3 repetições OFF + 3 ON** (mais 2 execuções iniciais = 8 totais):

- **Todas as 8 passaram** no critério ≤500 ms (`presented_age_pass=true` e `max-ms=500`):
  `max_logical_to_exact_present_ms` entre **372,4 e 389,5 ms** nos 6 runs da matriz (pior = **389,5 ms**;
  runs iniciais 376,4 e 376,9 ms); `select_to_exact_present_ms` máximo entre **15,3 e 52,9 ms**.
- Em todos: exit 0, `phase_end=true`, `errors=[]`, **`over_limit_msgs` = 0** (nenhuma mensagem de limite
  excedido), `check_sky_trace.cpython-311.pyc --expect-worker --expect-independent` **exit 0** (o checker
  `.pyc` original rodou com Python 3.11.15 do `uv` e passou isolamento por consumidor).
- `consumer_age` (relógio lógico máximo do evento) ficou entre **367 e 384 ms** (contra 513–548 ms em
  2026-12-08); `max_stale_age_ms` ≤ 247 ms (prazo de 250 ms respeitado).
- Distribuição de `present_interval` (diferença entre timestamps `BGE_SKY_FRAME_PRESENT` nos runs com
  trace ligado): p50 ~3,0 ms (lógica em rajadas), p95 ~32,7–37,9 ms, p99 ~85–115 ms, máx. ~110–126 ms.
  Trace ligado adiciona escrita stderr por evento (8 linhas por `acquire`) — não usar esses percentis
  como tempo puro de render sem trace; os modos de benchmark acima medem sem trace.
- **Limitação da medição:** `BGE_SKY_FRAME_PRESENT` é timestamp **CPU** logo após o retorno de
  `SwapBuffers()` — ponto de entrega da fila de apresentação, sem readback bloqueante (proibido a 60 fps
  pelo AGENTS.md), e não timestamp de scanout de fotão na tela. "Apresentado" é modelado como a última
  geração ligada por `gpu_submit` antes do swap para aquele consumidor. É evidência muito mais forte que
  o relógio lógico, mas não substitui medição de fotão/latência GPU externa nem teste em outro backend.

### 10.7 A/B visual de imagem pós-tonemapping (estado estático convergido)

Estado fixo não-grid aplicado e mantido por 100+ frames até convergência total (mapa e disco):
`air=1,437`, `aerosol=1,213`, `ozone=1,387`, `elevation=0,1234 rad`, `rotation=0,37 rad`. Capturas PNG de
1280×720 via `bge.render.makeScreenshot` no frame 100 (script/fixture local em `areatest_tmp/sky_hdr/fix_off`
e `fix_on`). Comparação pixel a pixel dos pixels PNG 8 bits:
- diferença média **0,358 / 255** (0,14%);
- fração de pixels com diferença máx. por canal > 2/255: **0,098%**;
- diferença máxima pontual: **17 / 255** (região localizada).

Como referência de ruído, o próprio plano (§3) citava diferença média 0,408/255 e 0,29% >2/255 entre
execuções do cache exato. Este A/B ficou abaixo dessa referência de ruído. As imagens estão salvas para
revisão visual humana (a aprovação humana dada nesta rodada foi de limiares numéricos; o parecer visual
final sobre a sequência continua sendo do usuário).

### 10.8 Problema de ambiente encontrado: chave IFEO quebrada do `blenderplayer.exe`

Ao tentar executar `bin/Release/blenderplayer.exe` recém-lincado, Windows retornava WinError 2 / exit 127
("arquivo não encontrado") mesmo com o arquivo presente e íntegro. Causa identificada por consulta de
registro: existe a chave `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution
Options\blenderplayer.exe` com `Debugger = "C:\Program"` (caminho inexistente/incompleto) e
`GlobalFlag = 0x02000000`. O loader do Windows tentava lançar `C:\Program` como debugger e falhava.
**Não alteramos o registro do usuário.** Para todos os smokes/benchmarks usamos uma cópia do executável
recém-lincado chamada `blenderplayer_bench.exe` no mesmo diretório `bin/Release` (mesmas DLLs). Para rodar
pelo nome padrão `blenderplayer.exe`, o usuário precisa corrigir/remover essa chave IFEO manualmente se
quiser.

### 10.9 Testes executados nesta rodada e pendências abertas

- GTests compilados e executados via runners standalone MSVC `/O2` + GTest de `extern/gtest` (o target
  CMake `blender_test` completo, que exige compilar `bf_nodes` inteiro, **não** foi construído):
  - `sky_hdr_error.*`: 2/2 PASSOU em `final_quant_prod.json` (inclui `production_matches_runtime` e
    assertions de limiares aprovados contra ref 64/64 e convergida);
  - `SkyKeyNormalization.*` em `source/blender/nodes/intern/sky_texture_scheduler_tests.cc`: 4/4 PASSARAM
    (normalização só toca parâmetros da key do mapa e é idempotente, hits em mesmo bin, redução de
    rebuilds em trajetória contínua, posição lógica inalterada). Ambos registrados em `TEST_SRC` de
    `source/blender/nodes/CMakeLists.txt`.
- Rebuild Release oficial MSBuild (`blender` e `blenderplayer`, `bf_intern_sky`, `bf_nodes_shader`,
  `ge_ketsji`): **0 erros, 0 avisos**; `blender.exe` e `blenderplayer.exe` regenerados.
- Smoke EEVEE headless no `blender.exe` rebuildado (viewport DCC, `MULTIPLE_SCATTERING` + disco, sol baixo
  5°, crepúsculo −3° e air=2/aerosol=4/ozone=3): 3/3 `SMOKE_OK`, pixels finitos e não pretos; caminho DCC
  não normaliza keys (`async_enabled` falso).

**Gates ainda abertos (não declarar Fase 2 concluída):**
1. Metas de frame do §1 no estresse rápido `all`/`air_density`/`sun_elevation` sintético (p95 de
   `all` ~40 ms, p99 ~75 ms): continuam acima da meta de não ter stalls recorrentes >33 ms e +1 ms no p99
   contra baseline. Segundo a árvore de decisão da Fase 2 (item 3+), só avançar para interpolação de
   estados/LUTs ou compute GPU se o objetivo for otimizar essa trajetória rápida sintética — e com erro
   medido nos limiares já aprovados (0,25/0,50/0,50/0,02, disco 0,10/0,005).
2. Revisão visual humana de sequências (nascer, crepúsculo, horizonte, ghosting/crossfade se houver).
3. Idade apresentada medida apenas por timestamps CPU pós-swap (ver §10.6); validar em Vulkan/outro
   backend, Worlds/cenas distintos e medição de memória real do processo; undo/remoção de nó continua sem
   hook específico (mitigado por época de World/TTL).
4. Reprodução em `blender_test` oficial (após build do alvo `blender_test`) para fechar CI com
   `SkyKeyNormalization` e `sky_hdr_error` dentro do binário único do CMake.
