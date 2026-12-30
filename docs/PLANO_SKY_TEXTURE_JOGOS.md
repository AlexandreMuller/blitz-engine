# Plano — Sky Texture dinâmica e eficiente para jogos

> **Estado (2026-12-08):** Fase 0: propagação standalone corrigida, embedded validado por timer e
> matriz longa executada; sem validação de memória, outro backend ou HDR de referência. Fase 1:
> controlador em Python (`bge_extras.sky`), API de jogo, testes e painel de authoring em
> `properties_world.py`; undo/redo, dados linkados e várias cenas ainda pendentes. Fase 2:
> `SkyTextureScheduler` por consumidor (fila, relógio e fallback próprios, single-flight e época por
> World) com cache exato e worker assíncrono; o estresse sintético `all` ainda excede o teto de
> 500 ms em alguns casos (513–548 ms em dois nós) e o p99 piorou, então o gate **não** está aprovado.
> **Corrigido em 2026-12-08:** a corrida de dados da LUT (cache global mutável) foi substituída por
> snapshots imutáveis em cache single-flight (§2.2/§4.2); o disco usa a atmosfera do mapa apresentado;
> o código morto de Sky-View e o backup com espaço no nome foram removidos.
> **Erro HDR e limiares (atualizado 2026-12-29):** após correção de base (relatório §9: ozônio
> log-normal, `powf`, LUT 256×64, passos 32/32, MS 64×64 e disco por ray marching de 64 passos), os
> limiares foram **aprovados por humano** em 2026-12-29 ancorados na convergida 256/512 e no piso de
> quadratura: média ≤ 0,25, p99 ≤ 0,50, p99,9 ≤ 0,50, croma p99 ≤ 0,02, disco ≤ 0,10 stop / croma 0,005
> (relatório §10.1). A normalização da key do mapa e dos valores da LUT (elevação de mapa 0,1°, densidades
> grade geométrica de 3%; altitude e posição lógica do Sol intactas) foi aplicada **só no caminho de jogo**
> (`SKY_sky_map_async_enabled()`; DCC usa keys exatas; opt-out `BGE_SKY_KEY_QUANT=0`) e a produção passa
> nos limiares aprovados tanto contra ref 64/64 quanto contra a convergida (relatório §10.3). O disco passou
> a integrar transmitância direto sem ler LUT nem `SkyLutCache`. Com dois nós, a idade do primeiro pedido
> até o primeiro swap com mapa exato mediu ≤ 389,5 ms (< 500 ms) em 6/6 execuções de matriz.
> **Ainda pendente nos gates:** metas de frametime do §1 no estresse rápido `all` (p95 ~40 ms, p99 ~75 ms;
> a normalização de key sozinha teve efeito neutro — ver árvore de decisão), revisão visual humana de
> sequências HDR, memória RSS de processo/outro backend/Worlds distintos e alvo `blender_test` oficial.
> Consulte [RESULTADOS_SKY_TEXTURE_FASE0.md](RESULTADOS_SKY_TEXTURE_FASE0.md).
> **Escopo inicial:** World com Sky Texture de espalhamento simples ou múltiplo, EEVEE e
> runtime UPBGE/Blitz; priorizar Vulkan sem presumir que os demais backends funcionem.
> **Relação com o trabalho existente:** complementar o
> [plano de performance GPU](PLANO_PERFORMANCE_GPU_ESCALABILIDADE.md), reaproveitando seu
> harness, instrumentação e regras de A/B quando aplicáveis. Não alterar seus resultados nem
> assumir que a City Street represente o custo de um céu dinâmico.

## 1. Objetivo

Permitir ciclos de dia e noite para jogos com posição solar orientada por data, horário e
localização, e com controle independente de **Air**, **Aerosols**, **Ozone** e **Sun Intensity**
ao longo do ciclo. O sistema deve oferecer direção artística e uma trajetória solar coerente,
sem exigir uma reconstrução síncrona cara a cada frame. Deve manter coerentes céu visível,
iluminação, reflexos e sombras, com degradação de qualidade explícita quando necessário.

Metas propostas, não resultados medidos:

- manter os arquivos e a aparência existentes inalterados com o recurso desligado;
- em comparação A/B pareada, reduzir em **pelo menos 30%** o p95 do custo CPU de atualização
  do céu no cenário dinâmico e evitar regressão superior a **5%** no frame total de céu estático;
- após o warm-up, não introduzir stalls recorrentes acima de **33 ms** e não aumentar o p99
  de frametime em mais de **1 ms** em relação à baseline pareada;
- registrar também GPU total, memória, latência e qualidade. Se a baseline já não permitir os
  limites, registrar o bloqueio e propor uma revisão com dados, não declarar o gate aprovado.

Esses objetivos não justificam piorar a qualidade silenciosamente nem mudar o comportamento da
viewport DCC. A adoção default depende dos gates das etapas.

## 2. Diagnóstico baseado no código atual

### 2.1 O que já existe

- O Sun Position instalado, versão **4.4.0**, usa latitude, longitude, data, horário, fuso,
  horário de verão, norte e opção de refração; calcula azimute e elevação e pode orientar um
  objeto solar. Em `sun_calc.py::move_sun`, localiza a Sky Texture pelo nome no World e atualiza
  elevação e rotação apenas quando considera os valores alterados. Para modelos legados também
  escreve a direção. `__init__.py` registra um `frame_change_post`; atualizações de propriedades
  também chamam o cálculo. A extensão instalada é referência de comportamento de authoring,
  **não uma dependência de runtime comprovada**.
- [`node_shader_tex_sky.cc`](../source/blender/nodes/shader/nodes/node_shader_tex_sky.cc)
  já expõe os quatro controles no nó e inicializa cada um em 1. O modelo padrão neste código é
  espalhamento múltiplo; há também espalhamento simples e os modelos legados Preetham e
  Hosek/Wilkie. Os controles atmosféricos propostos aqui se aplicam aos dois primeiros, não
  devem ser apresentados como disponíveis nos modelos legados.
- As propriedades RNA em
  [`rna_nodes_shader.cc`](../source/blender/makesrna/intern/rna_nodes_shader.cc) possuem
  intervalo rígido de 0 a 1000 para as quatro grandezas e usam `rna_Node_update`. A UI pode
  oferecer intervalos mais úteis, mas não deve restringir silenciosamente arquivos existentes.
- No caminho GPU do nó, o mapa Nishita de **512 × 256** é pré-calculado em CPU e enviado ao
  material; elevação, altitude e as três densidades entram no cálculo. A rotação solar é
  aplicada na consulta ao mapa. O espalhamento múltiplo ainda calcula uma LUT de transmitância.
  Isso identifica trabalho potencialmente caro, **não prova que todo frame do jogo o refaça**:
  invalidação, compilação, upload e frequências reais precisam ser medidos.
- No [`shader de céu`](../source/blender/gpu/shaders/material/gpu_shader_material_tex_sky.bsl.hh),
  `sun_intensity` multiplica o **disco solar**, não a radiância de todo o céu. O disco é
  desenhado separadamente do mapa. A força do Background, uma luz Sun e a exposição são controles
  distintos: não chamar `sun_intensity` de brilho global da atmosfera nem multiplicá-los duas
  vezes implicitamente.
- [`eevee_world.cc`](../source/blender/draw/engines/eevee/eevee_world.cc) verifica recálculo
  do World, sincroniza o probe e obtém o material; o caminho de probes inclui captura e
  atualização da irradiância. A propagação efetiva de mudanças feitas durante o jogo, inclusive
  suas consequências em reflexos e iluminação, permanece a confirmar.

Referência inspecionada: `C:\Users\alexa\AppData\Roaming\UPBGE\Blender\5.4\extensions\blender_org\sun_position`
(`blender_manifest.toml`, `properties.py`, `sun_calc.py`, `ui_sun.py` e `__init__.py`).
Se houver reutilização de código, preservar autoria e requisitos GPL da extensão; preferir uma
integração sustentável no repositório, sem editar a instalação local do usuário.

### 2.2 Arquitetura atual e mapa de arquivos

O estado implementado em 2026-12-08 já vai além do “cache LRU local + protótipo”. O mapa é
agendado por consumidor e publicado na thread principal, com estado por World:

| Componente | Arquivo | Papel |
|---|---|---|
| Agendador por consumidor | [`sky_texture_scheduler.hh`](../source/blender/nodes/shader/nodes/sky_texture_scheduler.hh) | Fila, relógio de staleness, fallback e single-flight por `SkyConsumerId`; cache exato LRU (4); worker único; `Config{sync_deadline=250 ms, TTL=5 s, capacidade=16}`. |
| Estado por World | [`sky_map_cache_state.cpp`](../intern/sky/source/sky_map_cache_state.cpp) e [`sky_nishita.h`](../intern/sky/include/sky_nishita.h) | Geração, relógio pendente (mais antigo entre consumidores do owner), época e fluxo `acquire/release`; constantes `MAX_STALENESS_MS=500`, `SYNC_MARGIN_MS=250`, `DEADLINE_RETRY_MS=100`. |
| Integração do nó | [`node_shader_tex_sky.cc`](../source/blender/nodes/shader/nodes/node_shader_tex_sky.cc) | `sky_texture_map_compute` (worker), `sky_texture_cache_acquire`, montagem da key + `normalize_sky_map_key` no caminho de jogo (`BGE_SKY_KEY_QUANT=0` desliga) e `precompute_sun` com `sun_elevation` contínuo no `gpu_fn`; trace opt-in. |
| Propagação no player | [`KX_Scene.cpp`](../source/gameengine/Ketsji/KX_Scene.cpp) | Detecta tags de shading do World/node tree, observa geração/pendência do World e invalida no teardown; `eevee_view.cc` mede `world_probe_capture`. |
| LUT/ray marching | [`sky_multiple_scattering.cpp`](../intern/sky/source/sky_multiple_scattering.cpp) | `SkyMultipleScattering` é um snapshot **imutável** (transmitância 256×64 linear, multiescatering 64×64, calculados no construtor; passos 32/32 com amostras quadráticas no mapa; ozônio log-normal e perfil molecular `powf`; ~320 KiB por snapshot). O disco faz ray marching direto de 64 passos (`ray_march_sun_transmittance`) com densidades e elevação contínuas exatas atuais, sem ler LUT nem chamar `SkyLutCache`. `SkyLutCache` (8 entradas, chave = bits exatos das densidades recebidas, single-flight, mutex) entrega `shared_ptr<const>` ao mapa e a Cycles. |
| Erro HDR | [`sky_hdr_error_tests.cc`](../source/blender/nodes/intern/sky_hdr_error_tests.cc), [`summarize_hdr_error.py`](../tests/python/sky/summarize_hdr_error.py) | Ablação por aproximação contra a referência 64/64 e contra solução convergida 256/512; 108 cenários; `sky_hdr_error.production_matches_runtime` sempre roda e `sky_hdr_error.report` grava JSON só com `BGE_SKY_HDR_REPORT` (ex.: em `areatest_tmp/sky_hdr/`; não commitar JSON de ~5 MB). |
| Testes | [`sky_texture_scheduler_tests.cc`](../source/blender/nodes/intern/sky_texture_scheduler_tests.cc), [`sky_hdr_error_tests.cc`](../source/blender/nodes/intern/sky_hdr_error_tests.cc), [`tests/python/sky/`](../tests/python/sky) | Presentes no repo nesta revisão: 4 GTests `SkyKeyNormalization.*` e 2 GTests `sky_hdr_error.*` (ambos compilados e rodados via runner standalone MSVC/GTest). `summarize_hdr_error.py`, `analyze_presented_age.py`, `game_sky_multi_tick.py` e `make_multi_sky_fixture.py` recriados (bytecode conferido). As suítes históricas `sky_lut_cache_tests.cc` (3 testes) e os 12 testes antigos de agendador **não** estavam no histórico/disco (só restavam `.pyc` parciais em `tests/python/sky/__pycache__/`). |

Correções aplicadas em 2026-12-08 aos pontos levantados na revisão do código:

- **LUT global mutável [CORRIGIDO]:** `g_cached_sms` foi removido. Cada conjunto exato de densidades
  gera um `SkyMultipleScattering` imutável (LUTs calculadas no construtor, métodos `const`), guardado
  em `SkyLutCache` (mutex, 8 entradas LRU, builds fora do lock, single-flight por chave). Worker,
  thread principal e Cycles recebem `shared_ptr<const>`; a eviction não invalida leitores. Três GTests
  (`sky_lut_cache.*`: build único sob contenção, resultados concorrentes bit-idênticos à referência
  serial com eviction forçada, disco sem rebuild) passaram, 200 repetições. Nota: o teste só
  detecta corrupção por comparação de resultados; não foi executado com TSan.
- **Rebuild duplicado em `precompute_sun` [CORRIGIDO]:** o disco busca o mesmo snapshot por chave
  exata (hit ou espera do build em curso). O nó passa ao disco altitude e densidades do **mapa
  efetivamente publicado** (`actual_key`, que pode ser fallback stale), mantendo elevação, tamanho e
  intensidade correntes; mapa e disco da mesma geração leem a mesma LUT.
- **Sky-View morto [REMOVIDO]:** `SKY_multiple_scattering_precompute_skyview` (`update_stride`,
  jitter/TAA) foi eliminado; o único chamador usava stride 1, sem jitter. A amostragem usa jitter
  0,5 fixo. O backup `intern/sky/source/. sky_multiple_scattering.cpp` foi apagado.
- **Comparação da key/LUT:** a LUT agora usa a mesma comparação **exata** da key do agendador (o eps
  `1e-6` do `ensure_luts` foi removido). Normalização/histerese continua pendente (§4.2 item 2).
- Dimensões reais vêm de `GPU_SKY_WIDTH`/`GPU_SKY_HEIGHT` e entram na key; o texto antigo sobre
  “resolução global fixa” (§4.2 item 6) não descreve mais o caminho em uso.

### 2.3 Questões em aberto

1. Quais caminhos do player standalone e do jogo embedded propagam mudanças do World e do nó?
   O handler do addon é chamado, em que frequência, e com qual cena/contexto?
2. Uma alteração de cada propriedade invalida apenas valores, material, LUT, probe ou tudo?
   Há recompilação, upload, espera de GPU ou reset temporal? Medir cada um separadamente.
3. Qual é a latência entre posição solicitada, céu apresentado, Sun, sombras e probes? Como se
   comportam GI/probes estáticos ou pré-calculados? Não presumir que se atualizem sozinhos.
4. Qual o erro visual e temporal de reduzir frequência, resolução ou precisão? Que custos aparecem
   em máquinas e backends distintos? As respostas definem prioridades, não o contrário.

## 3. Contrato funcional e controles

### 3.1 Relógio e posição solar

- Oferecer **Manual** e **Automático**, com modo automático explicitamente opt-in. No manual,
  manter os valores atuais do nó e não escrever neles periodicamente.
- No automático, configurar data inicial, hora local, latitude, longitude, offset UTC em horas,
  horário de verão manual, norte, refração e duração de um dia de jogo em segundos reais.
  Não inferir fuso ou regras históricas automaticamente a partir das coordenadas.
- Definir o relógio de simulação como fonte de verdade; pausa, escala de tempo, avanço,
  retrocesso e salto de data devem ser determinísticos. Documentar como seed, estado e tempo
  são salvos/restaurados. Preservar precisão com tempo acumulado suficiente para sessões longas.
- Usar conversões consistentes: latitude/longitude em graus; ângulos internos e RNA em radianos;
  fuso com sinal documentado, horário civil convertido a UTC uma única vez. Validar troca de
  dia/ano, ano bissexto e fusos fracionários; não duplicar a compensação do horário de verão.
- Comparar azimute/elevação com o Sun Position para um conjunto fixo de entradas, incluindo
  norte e refração ligados/desligados. Tratar explicitamente regiões polares e dias sem nascer ou
  pôr do sol; nenhuma divisão pela duração do dia ou pressuposto de dois cruzamentos do horizonte.
- Investigar a dependência de `bpy.context.scene` no cálculo do addon antes de reutilizá-lo:
  a cena em avaliação deve ser explícita, inclusive com múltiplas cenas. A seleção de World/nó
  deve validar tipo, existência e pertencimento; evitar depender apenas de nome frágil.

### 3.2 Perfil atmosférico

Cada canal possui valor base editável, modo **Fixo** ou **Curva** e multiplicador independente:

| UI | Propriedade do nó | Papel e orientação |
|---|---|---|
| Air | `air_density` | Escala de densidade molecular; não é luminosidade. |
| Aerosols | `aerosol_density` | Escala de aerossóis; permite direção artística de névoa/cor. |
| Ozone | `ozone_density` | Escala de ozônio; afeta absorção e cor. |
| Sun Intensity | `sun_intensity` | Escala apenas o disco no caminho de shader atual. |

- No modo Fixo, usar o valor base; no modo Curva, avaliar `base × multiplicador × curva(x)`.
  A curva é não negativa e periódica quando `x` é hora normalizada em `[0, 1)`. Atravessar
  23:59 → 00:00 continuamente, com tangentes compatíveis; prevenir overshoot negativo e
  saltos. Exibir valor resultante e sinalizar entradas não finitas ou fora do intervalo RNA,
  usando validação explícita e feedback ao usuário, sem falhas silenciosas.
- Permitir alternativamente avaliar uma curva pela **elevação solar**, inclusive abaixo do
  horizonte. O domínio e unidades devem ser exibidos; não impor periodicidade a essa opção.
  Hora civil permite manhã e tarde diferentes; elevação adapta transições a estação e latitude.
  Uma curva por canal, sem regras ocultas associando densidade à hora.
- Densidades 1 e multiplicadores/curvas 1 constituem ponto de partida neutro, não uma afirmação
  de que a atmosfera física muda automaticamente em função do relógio. Presets de amanhecer,
  dia, crepúsculo e noite devem ser explicitamente **artísticos**, editáveis e versionados.
  O usuário decide se altera densidades ou somente posição/intensidade.
- Fornecer preview das curvas e valores em horários selecionados, bem como botão de restaurar
  perfil neutro. Alterar um perfil não modifica outros Worlds que não o compartilhem
  intencionalmente. Definir regras para dados compartilhados, duplicação, undo/redo e arquivos
  vinculados antes de implementar escrita em dados de origem.
- Não exigir luz Sun. Quando existir sincronização opcional de objeto Sun, separar sua energia
  da intensidade do disco; deixar explícita a possibilidade de iluminação solar duplicada por
  extração do World. Posição, energia e ativação da luz devem ter controles independentes.
  Background Strength e exposição permanecem independentes.
- Nenhum destes controles cria automaticamente estrelas, Lua, nuvens ou um modelo físico de
  céu noturno. Avaliar uma transição opcional para um World noturno autorado, com limites e
  propriedade claros; sem ela, documentar o comportamento real abaixo do horizonte.

### 3.3 Integração e prioridade de escrita

- O addon é referência para authoring; a funcionalidade de jogo deve funcionar no player sem
  depender de `bpy.context`, overlays ou callbacks de viewport. Investigar primeiro o caminho
  existente de lógica e avaliação do jogo; decidir entre integração nativa e adaptador
  registrado após o spike da etapa 0. Não instalar ou modificar a extensão local.
- A configuração deve persistir no `.blend` e ter API de jogo para consultar/ajustar relógio,
  localização e perfil, além de pausar e saltar no tempo. Definir uma interface versionada e
  exemplos somente após confirmar as APIs runtime disponíveis.
- Um único controlador é dono dos parâmetros automáticos de cada World/nó. Na ativação,
  informar conflitos com animações, drivers, scripts ou Sun Position; oferecer transferência
  explícita de controle, não sobrescrever silenciosamente. Ao desligar, parar de escrever e
  preservar os valores atuais; não restaurar valores antigos sem ação explícita.
- Se não houver World, nós habilitados, Sky Texture válida ou modelo compatível, comunicar o
  erro no authoring e no runtime por mecanismos existentes; manter a cena funcional sem fingir
  que o controle está ativo. Tratar renomeação, exclusão, troca de World/cena, múltiplos nós e
  instâncias, encerramento/reinício do jogo e recurso ausente no carregamento.

## 4. Estratégia de desempenho

### 4.1 Medir antes de modificar

Adicionar instrumentação opt-in, sem leitura síncrona de GPU no frame crítico:

- CPU: avaliação solar/curvas, notificações RNA/depsgraph, construção de material, pré-cálculo
  de mapa e de disco, preparação de upload, sincronização do World e demais custos da atualização.
- GPU: timestamps válidos para upload onde suportado, renderização do World, captura/convolução
  de probes e custo total; contagens de invalidações, reconstruções, uploads, captures, resets e
  drops de timestamps. Separar escopos contidos dos exclusivos, sem somá-los indevidamente.
- Em cada frame: tempo de simulação, ângulos e canais solicitados/apresentados, ID de geração,
  idade do mapa/probe, motivo de invalidação, hit/miss/evicção de cache, memória CPU/GPU,
  submissão CPU e p50/p95/p99 de frametime. Registrar modo, resolução, backend e hardware.
- Verificar individualmente mudanças de azimute, elevação, cada densidade, tamanho/intensidade
  do disco, altitude e demais entradas; medir também mudanças combinadas, desativação do disco,
  nó compartilhado e mais de um nó. A chave de invalidação será baseada em dependências reais,
  não em suposições.
- Medir a **idade apresentada** (frame GPU) por consumidor, não apenas o relógio lógico de
  pendência; registrar geração do mapa, do disco e da iluminação apresentadas no mesmo frame.
- Medir memória de pico e estacionária (mapas LRU, LUTs, entradas de consumidor, pixels por nó) e
  o **overhead do trace** ligado/desligado.
- Teste de concorrência: worker ativo + ciclo de elevação/densidades + `precompute_sun` na thread
  principal + leitura concorrente por Cycles (`image_sky.cpp`), verificando ausência de corrida e
  de flicker. Repetir com Worlds/cenas distintos.

**Baseline medida (referência, 1280×720, RTX 3060, Release):** números do relatório §5.1/§5.5/§5.8.
Estes são os valores que a Fase 2 precisa bater sem regressão; não são promessa.

| Modo | p95 tick | p99 tick | máx | Observação |
|---|---:|---:|---:|---|
| `static` | ~8,8–9,8 ms | ~10–11 ms | 20–49 ms | 0 escritas |
| `sun_rotation` | ~12–13 ms | ~14–16 ms | 26–74 ms | 1 miss; restante hits |
| `all` (sintético) | ~65–72 ms | ~145–172 ms | ~250–330 ms | 500 ms excedido (513–548 ms em dois nós) |

### 4.2 Atualização por importância e orçamento

Após caracterização:

1. Separar estado **solicitado** de estado **publicado**. Consolidar alterações no mesmo tick e
   evitar escritas RNA ou invalidações quando o valor efetivo não mudou. Azimute é candidato a
   atualização de parâmetro sem reconstruir o mapa; comprovar todo o caminho de material e probe
   antes de anunciar o ganho. A intensidade do disco também é candidata a parâmetro dinâmico.
2. Usar limiares com histerese e intervalo máximo configuráveis para alterações de elevação e
   densidades. Os limiares são propostos apenas após medir erro em HDR e sequências; não
   quantizar o relógio nem a posição solar lógica. Ao pôr/nascer do sol, ajustar o orçamento à
   sensibilidade visual, não assumir um passo uniforme suficiente.
3. Em salto, reversão, alteração manual, troca de cena ou invalidação estrutural, descartar ou
   cancelar trabalho obsoleto e iniciar uma geração nova. Enquanto aguarda, manter o último
   estado válido, indicar atraso e limitar idade; não publicar resultado antigo sobre o novo.
   Definir um caminho síncrono seguro para primeira imagem e troca de recurso, medindo seu custo.
4. Considerar pré-cálculo assíncrono somente depois de demonstrar segurança de threads:
   captura imutável de parâmetros na thread apropriada, worker sem acesso a `bpy`/RNA/GPU nem a
   estado global mutável de LUT (snapshot imutável), upload e publicação na thread/contexto GPU
   corretos, cancelamento e descarte no teardown.
   Limitar trabalhos pendentes e memória; se falhar, notificar e manter último recurso válido,
   sem marcar o pedido como concluído. Não pressupor que APIs atuais sejam thread-safe.
5. Cache limitado por orçamento, com chave incluindo modelo, versão/algoritmo, dimensões,
   altitude, elevação e densidades efetivas e qualquer outra dependência identificada; chaves
   para disco e mapa podem ser distintas. Contemplar espaço de cor/conversão e backend caso
   o recurso armazenado dependa deles. Não incluir rotação/intensidade no mapa se testes
   confirmarem independência. Definir precisão, colisões, concorrência, lifetime e eviction.
   A key atual **não** carrega versão/algoritmo; incluí-la antes de hot-reload ou mudança de
   algoritmo, e aplicar a mesma normalização/histerese na key e no rebuild da LUT.
6. Alternativa condicionada a medições: LUTs pré-calculadas por perfil ou interpolação entre
   estados vizinhos. Contabilizar tempo de geração, armazenamento, custo de memória e erro
   interpolado; mudanças contínuas de três densidades podem tornar cache de chaves exatas
   ineficaz. Compute GPU ou outro modelo atmosférico só após prova de benefício e compatibilidade.
   As dimensões do céu vêm de `GPU_SKY_WIDTH`/`GPU_SKY_HEIGHT` e entram na key; qualquer mudança de
   resolução deve tratar materiais com múltiplas camadas e ser validada, não presumida equivalente.

**Checkpoint Fase 2 — agendador por consumidor [PARCIAL]:** cache exato LRU de quatro mapas com
key composta por modelo, dimensões (`GPU_SKY_WIDTH`/`GPU_SKY_HEIGHT`), elevação simplificada,
altitude e Air/Aerosols/Ozone. Rotação, disco e intensidade permanecem parâmetros de shader e não
invalidam a key. O agendamento é por consumidor (`owner/tree/node/contexto`), com fila, relógio de
staleness e fallback próprios, single-flight por chave e época/relógio por World; ver §2.2. Em
smoke de rotação, 97/98 pedidos foram hits (p95 de tick 13,57 ms, p95 de GPU 11,61 ms) e a imagem
diferiu em média 0,408/255, sem diferença visível. Em `air_density` e `all` a key varia e o p95
permaneceu ~80–83 ms. Tamanho estimado de pixels: 8 MiB (4 × 512 × 256 × RGBA float), **sem
medição real de memória**. Ainda faltam eviction, sequência longa, HDR no amanhecer/crepúsculo,
apresentação GPU e a correção de concorrência abaixo; não declarar adoção aprovada.

**Pendências bloqueantes do checkpoint:**

- ~~**Corrida de dados nas LUTs.**~~ **[RESOLVIDO 2026-12-08]** Snapshots imutáveis em `SkyLutCache`
  (single-flight) substituem `g_cached_sms`; teste de concorrência `sky_lut_cache.*` (resultado
  concorrente bit-idêntico ao serial, eviction forçada). Falta rodar com TSan/ASan e incluir o
  Cycles real (`image_sky.cpp`) no teste, que hoje cobre apenas as funções `SKY_*` que ele chama.
- ~~**Disco acoplado ao rebuild de LUT.**~~ **[RESOLVIDO 2026-12-08]** O disco usa o snapshot da
  atmosfera do mapa publicado (`actual_key`), sem rebuild. Falta validar visualmente o disco com
  mapa stale (elevação corrente, densidades da geração publicada).
- **Normalização de key vs. histerese [APLICADA NO JOGO EM 2026-12-29, relatório §10]:** a key do mapa usa
  `float` exato e agora também normalizada (`normalize_sky_map_key`, 0,1°/3%) quando
  `SKY_sky_map_async_enabled()`. Os **valores** normalizados alimentam mapa e LUT (`SkyLutCache` chaveia os
  mesmos bits), nunca relógio/posição lógica/`sun_rotation`/disco. Resultado: passa nos limiares HDR
  aprovados, mas em `all` rápido os misses/rebuilds continuam (árvore de decisão item 3 permanece aberta
  para orçamento de frametime).
- **500 ms: medido e aprovado em janela CPU-pós-swap (2026-12-29, relatório §10.6), com ressalvas.** Em 6/6
  execuções de matriz de dois nós (mais 2 iniciais), o intervalo do primeiro pedido lógico ao primeiro swap
  com mapa exato ficou entre 372,4 e 389,5 ms e não houve mensagem de limite excedido nem falha em
  `--expect-independent`. Limitação: timestamp CPU após `SwapBuffers` (sem fotão/scanout, sem outro backend).
  O p99 de `all` no benchmark 900-frame ficou ~75 ms (meta de §1 ainda não fechada).
  Falta idade apresentada na GPU, validação HDR, hook de undo/remoção e Worlds/cenas distintos.
- ~~**Código morto de Sky-View.**~~ **[REMOVIDO 2026-12-08]** Função, jitter/TAA e `update_stride`
  eliminados; backup `intern/sky/source/. sky_multiple_scattering.cpp` apagado.

**Aproximações numéricas introduzidas [MEDIDAS 2026-12-08: REPROVADAS NA MAIORIA]:** as otimizações mudaram a matemática, não
apenas o custo. Antes de aprovar qualidade visual, comparar contra a implementação de referência
(passos 64/64, transmitância 256×64, ozônio log-normal, perfil molecular `powf`) com sequências HDR
lineares e thresholds definidos antes do A/B (§6.3).

| Mudança | Antes | Depois | Risco principal |
|---|---|---|---|
| Passos de ray marching | 64 / 64 | 12 / 8 | Isolado e uniforme: média 0,91 stop, p99 3,6 (reprovado); com amostras quadráticas p99 1,1. |
| Transmitância LUT | 256×64 | 64×16 | **Reprovado:** p99,9 2,7 stops, croma 0,195; disco até 3,9 stops no sol baixo. Maior contribuinte do erro. |
| Multiescatering | por amostra | LUT 32×32 + bilinear | Reprovado no crepúsculo (média 0,10, p99 0,20 stop); sem erro no disco. |
| Perfil de ozônio | log-normal | tent linear (centro 25 km, meia-largura 15 km) | Reprovado (p99 0,31 stop, croma 0,031); coluna 79,8% da original, pico da log-normal em 22,95 km. |
| Perfil molecular | `powf(h, 1.1636)` | `exp2` com escala 8 km | Reprovado (p99 0,62 stop, croma 0,051); coluna 93,9% da original. |
| Distribuição de amostras | uniforme | quadrática (jitter/TAA removido) | Isolada com 64/64: p99 0,21 stop (perto do limiar); a referência 64/64 tem 0,32 stop de erro de quadratura contra a convergida. |
| `max(cos,0)` no termo do solo | sem clamp | clamp | Aprovado (p99 0,0005 stop). |
| **Produção (todas)** | referência | configuração atual | **Reprovado:** média 0,52, p99 2,0, p99,9 3,2 stops, croma 0,21, disco 4,8 stops. |

Os itens de cache/interpolação/GPU do §4.2 permanecem condicionados a essas medições; sem erro
HDR quantificado não se introduz quantização nem interpolação.

**Atualização 2026-12-29 (ver relatório §9):** a tabela acima é o histórico de 2026-12-08. A configuração
de produção atual tem: ozônio log-normal, perfil molecular `powf`, disco por ray marching direto de 64
passos (erro de disco 0,000 stop / 0,000 croma contra ref), LUT de transmitância 256×64 linear (LUT não
linear u²v² não melhorou e foi descartada), passos 32/32 e MS LUT 64×64. Na baseline re-medida do harness
recriado, o mapa passou de média/p99/p99,9 1,392/3,652/3,921 stops e croma 0,3115 para **0,215/0,220/0,221**
e **croma 0,0112** contra ref 64/64 (e 0,194/0,405 contra a convergida). Custo: mapa quente standalone
passou de ~5,1 ms p50 (12/8) para ~27,2 ms p50, com miss frio total ~33,5 ms p50 / ~41,7 ms p95; snapshot
da LUT ~320 KiB (8 entradas ≈ 2,5 MiB). Limiares propostos continuam **sem aprovação humana** (e abaixo do
próprio piso de quadratura da referência 64/64 contra a convergida).

**Subpasso assíncrono [INTEGRADO AO AGENDADOR]:** misses com fallback mantêm o último mapa válido
enquanto um worker calcula pixels CPU a partir de uma key imutável; a publicação continua pelo
caminho de reavaliação do World no game loop. O prazo é contado desde o primeiro pedido pendente
(não desde a criação antiga do mapa em cache); em 250 ms começa a tentativa de fallback síncrono,
repetida em intervalos de 100 ms até a publicação. Smokes curtos `all` e `pause_after_change`
observaram idade máxima publicada de 383 ms e 1 ms, respectivamente, sem erro no controlador.
Isso não fecha o limite para runtimes/backend diferentes nem os gates de estabilidade, memória,
latência e concorrência de LUT.

**Single-flight [SUPERSEDIDO pelo agendador]:** o mecanismo de espera por um cálculo já iniciado
foi incorporado ao agendador por consumidor (`computing_`); chaves diferentes continuam podendo
calcular, mas o worker é único. A repetição longa antiga que não acionava a espera não serve mais
como evidência do estado atual; ver §5.8 do relatório para os testes de deduplicação.

**Identidade e isolamento [IMPLEMENTADO/PARCIAL]:** o inliner propaga `owner/tree/node` e o hash
de contexto, e o `SkyTextureScheduler` usa essa identidade para filas, relógio e fallback por
consumidor; fila e relógio globais foram removidos. O trace continua sendo diagnóstico e não mede
apresentação GPU. Permanece o risco de vida útil/undo da identidade (ver abaixo) e a falta de
teste de integração com Worlds/cenas distintos.

O verificador passou no trace de dois nós após o agendador por consumidor, mas a análise de undo
mostra que a identidade candidata ainda precisa de hook/invalidação ou época de vida antes de ser
tratada como persistente; ver
[relatório §5.7](RESULTADOS_SKY_TEXTURE_FASE0.md#57-verificação-de-propriedade-do-fallback-e-risco-em-undo).

**Agendador por consumidor [PARCIAL]:** fila, relógio e fallback agora são por consumidor
(`owner/tree/node/contexto`), com relógio e época por World, deduplicação de mapas exatos e
teardown por cena; 12 GTests e o verificador de isolamento de dois nós passam. A A/B longa
(um nó) reduziu a pendência máxima de ≈811–894 para ≈320–345 ms, mas o p99 de `all` piorou e
a execução de dois nós ainda registrou 513–548 ms. **500 ms continua não aprovado**: faltam
apresentação GPU, validação HDR, hook de undo/remoção e teste com Worlds/cenas distintos.
Ver [relatório §5.8](RESULTADOS_SKY_TEXTURE_FASE0.md#58-agendador-por-consumidor-testes-e-ab-fase-2).

### 4.3 Coerência temporal e qualidade

- Definir atomicamente a geração apresentada do mapa, parâmetros de disco e iluminação associada.
  Atualizações mais frequentes de rotação/Sun são permitidas apenas com erro angular máximo
  medido e aprovado; documentar diferença temporária entre mapa, disco, sombra e probe.
- Publicar um **snapshot imutável de LUT** junto com o mapa e usar o mesmo snapshot em
  `precompute_sun`; disco, mapa e iluminação da mesma geração não podem ler LUTs diferentes nem
  reconstruir a LUT na thread principal enquanto o worker calcula. A LUT global mutável
  `g_cached_sms` deve ser substituída por estado imutável/por thread ou protegido.
- Não correlacionar geração de LUT apenas por valores de densidade “quase iguais” sem a mesma
  normalização da key: erros de epsilon podem publicar mapa e disco de gerações incompatíveis.
- A captura do probe pode ter orçamento próprio, mas precisa de idade máxima e invalidação após
  saltos ou mudanças relevantes. Medir reflexos, irradiância e extração de luz; registrar o que
  permanece estático/baked. Não prometer sincronismo de GI para caminhos sem suporte.
- Se interpolação/crossfade for usada, testar em espaço linear HDR e evitar dupla energia,
  duplicação do disco, ghosting e vazamentos ao alternar gerações. Não interpolar ângulos
  atravessando 0/2π pelo caminho longo.
- **Decisão de comportamento (2026-12-06):** usar geração assíncrona com o último mapa válido
  enquanto o próximo é calculado; teto inicial de staleness **500 ms** (escolhido a pedido do
  usuário). A conclusão deve ser publicada na thread principal e o limite deve ser verificado
  também quando o ciclo pausa. O worker não acessa `bpy`, RNA nem GPU. Se o prazo não puder ser
  cumprido, reportar explicitamente o estado; não declarar o mapa atual como atualizado.
- Presets **Qualidade**, **Equilibrado** e **Performance** são opt-in enquanto não aprovados:
  definem orçamento de atualizações e erro permitido, nunca mudam o modelo físico sem indicar.
  Os valores concretos serão derivados dos testes; oferecer modo de referência sem aproximação.

## 5. Etapas e gates

Fase 0 está **CONCLUÍDA COM RESSALVAS**; Fase 1 está **PARCIALMENTE CONCLUÍDA** (núcleo, API,
exemplos, testes e painel de authoring; undo/redo e dados linkados ainda não foram validados); Fase
2 está **PARCIAL** (agendador por consumidor, cache exato e worker assíncrono; sem orçamento
aprovado para elevação/densidades e com pendências de concorrência e HDR); Fase 3 está **NÃO
INICIADA**. As durações dependem das evidências; não são promessa.

### 0 — Baseline e prova de integração

1. Criar cena reproduzível com World, duas Sky Textures para teste de seleção, luz Sun opcional,
   superfícies difusa e metálica, sombras, probe e exposição fixa. Preparar variante com World
   compartilhado e outra sem Sun. Registrar versão do binário, commit/diff, configurações e GPU.
2. Instrumentar o caminho de jogo e confirmar onde alterações realmente chegam ao EEVEE,
   standalone e embedded. Comparar Sky Texture estática, rotação isolada, elevação isolada,
   cada densidade e todos juntos. Se RNA em jogo não propagar, registrar mecanismo necessário.
3. Registrar baseline em JSONL e relatório dedicado em `docs/`, com comandos exatos e resultados;
   aproveitar o harness existente quando suportar estes casos, estendendo-o somente se necessário.

**Gate:** atribuição reproduzível dos custos e diagrama de propagação com evidência para ambos os
modos; quando um modo/backend não puder ser executado, marcá-lo bloqueado, não presumir paridade.

**Checkpoint Fase 0 (2026-12-06) — PARCIAL:** uma fixture controlada e um controlador JSONL
foram criados sob `areatest_tmp/perf_gpu/`. A avaliação standalone lazy não consumia tags RNA de
World; `KX_Scene::RenderAfterCameraSetup` agora detecta tags de shading/sync/output no World e
no node tree e marca o depsgraph dirty. O build Release e os smokes confirmaram que mudanças de
rotação e do perfil combinado chegam ao frame sem flush manual. A Fase 2 iniciou um cache LRU
exato de até quatro mapas Nishita: atualizações somente de rotação/intensidade agora reutilizam o
mapa, com p95 de tick de **13,57 ms** no smoke versus **150,12 ms** sem cache. A elevação e as
densidades mudam a key e ainda podem produzir p95 de **80–83 ms**; não adotar ciclo contínuo até
orçar esses misses. Atualização posterior (ver relatório §5/§5.1): o modo embedded foi validado
por timer e a matriz longa foi executada, mas memória, outro backend e HDR de referência seguem
pendentes. Evidências, comandos e resultados:
[relatório da Fase 0](RESULTADOS_SKY_TEXTURE_FASE0.md).

### 1 — Controlador solar e perfil

Implementar configuração persistente, validação, relógio, seleção segura de alvo, integração de
authoring e API de jogo do contrato da seção 3. Iniciar com atualização de referência correta,
sem cache ou aproximação obrigatórios. Formalizar regras de domínio de curvas e conflitos antes
de alterar dados existentes. Integrar UI à localização, data e norte existentes quando isso for
compatível, sem tornar o addon instalado obrigatório.

**Gate:** testes numéricos e de persistência aprovados; addon ausente e recurso desligado
preservam comportamento anterior; exemplos executam em standalone e embedded.

**Situação:** núcleo, persistência, API de jogo, painel de authoring e testes concluídos (relatório
§7). **Gate parcial:** undo/redo, dados linkados e várias cenas não foram testados.

### 2 — Atualizações eficientes e coerentes

Priorizar, em ordem de ganho medido, consolidação de mudanças e separação de parâmetros;
introduzir orçamento, cache e assíncrono apenas quando demonstrados seguros e úteis. Adicionar
telemetria de gerações e mecanismos de invalidar/reconstruir. Testar falhas, cancelamento,
esgotamento de orçamento, reload e múltiplos materiais. Oferecer comparação com referência.

**Gate:** cumprir metas da seção 1 na matriz relevante e limites visuais da seção 6; não introduzir
recompilação, upload ou captura extra no caso estático. Ausência de ganho encerra a hipótese,
não força sua inclusão.

**Definição de “done” da Fase 2 (proposta):** o gate só fecha quando, na matriz relevante e com
3 repetições: (a) o caso estático não regride além de 5%; (b) `sun_rotation` mantém p95 de tick
próximo da baseline (~12–13 ms); (c) memória de pico/estacionária medida e dentro de orçamento;
(d) nenhuma corrida de dados no caminho de LUT (teste de concorrência worker + `precompute_sun` +
Cycles); (e) idade **apresentada** por consumidor ≤ 500 ms, inclusive com dois nós, e não apenas
o relógio lógico; (f) erro HDR quantificado e aprovado na seção 6.3. Enquanto (d) e (f) não forem
satisfeitos, a adoção default permanece **opt-in**.

Status de (a)–(f) em 2026-12-29 (relatório §10): **(f) atendido nos limiares aprovados** (humanos aprovaram
0,25/0,50/0,50/0,02 e disco 0,10/0,005; produção passa e GTest verifica); **(e) atendido na janela medida**
(3+3 repetições de dois nós, máx. 389,5 ms do pedido até swap com mapa exato, ressalva CPU-pós-swap); (a)
estático p95 10,33 → 10,29 ms (sem regressão); (b) `sun_rotation` p95 ~14,7 ms na janela de 900 frames
(acima da banda histórica 12–13 ms de 3600 frames; p99 ~16,8–17,4 ms, ressalva de janela/amostra); (c) custo
estático conhecido (~2,5 MiB LRU de LUT + 8 MiB LRU de mapas + 320 KiB por snapshot), mas **RSS de processo
não medido**; (d) sem TSan/Cycles real re-executados nesta rodada e `precompute_sun` agora nem toca
`SkyLutCache` (reduz superfície de corrida do disco). Como (b), (c), (d) e metas de §1 em `all` ainda têm
pendências, adoção default do pacote Fase 2 continua **opt-in** / gate aberto.

**Árvore de decisão para o custo contínuo de elevação/densidades:**

1. Medir erro HDR das aproximações atuais contra a referência sem cache/quantização.
2. Se o erro couber no orçamento visual, introduzir histerese/quantização **na key e na LUT** para
   elevação e densidades e re-medir hits/p95. **[EXECUTADO 2026-12-29 — relatório §10]** Aplicada
   normalização stateless de 0,1° na elevação de mapa e 3% nas densidades nos valores da key e da LUT
   (só jogo). Passou nos limiares HDR aprovados; em `all` rápido o efeito em p95/p99 foi neutro e os
   rebuilds de material continuaram (~596), porque escritas RNA invalidam material independentemente
   do hit de key e o passo de elevação aprovado é menor que o deslocamento angular por tick.
3. Se ainda houver misses caros, avaliar interpolação de LUTs vizinhas (armazenamento e erro
   medidos) ou cache de LUTs por densidades quantizadas. Cache de LUTs por densidades quantizadas já está
   ativo implicitamente via `SkyLutCache` (densidades normalizadas na key). **Próximo passo condicional**
   se o alvo continuar sendo reduzir `all`/`air_density` sintéticos para as metas do §1: avaliar redução de
   invalidação/rebuild de material por escrita (item 1 do §4.2 — ex.: separar uniformes/disco/probe do
   rebuild de textura) **ou** interpolação entre mapas/estados vizinhos com blend em espaço linear HDR e
   erro medido nos limiares já aprovados; medir custo de memória (duas camadas por mapa) e ghosting.
4. Só então avaliar compute GPU ou outro modelo atmosférico, com prova de benefício e
   compatibilidade por backend.
5. Qualquer etapa que não demonstre ganho encerra a hipótese; não introduzir aproximação sem
   thresholds de qualidade aprovados.

### 3 — Polimento, presets e entrega

Criar presets artísticos validados, documentação de fluxo de authoring e exemplo de API
efetivamente implementada. Documentar iluminação noturna, riscos de luz duplicada, limites de
probes e trade-offs de qualidade. Avaliar habilitação default somente depois de evidências
cross-backend e revisão de compatibilidade; caso contrário permanecer opt-in.

**Gate:** exemplos reproduzíveis, testes e relatório A/B completos, revisão de UX e aprovação
visual; caminhos indisponíveis e limitações conhecidos devem estar documentados.

## 6. Matriz de validação

### 6.1 Correção funcional

- Comparar azimute e elevação com Sun Position instalado, usando tolerância inicial de
  **0,01°** nos casos não singulares; descrever exceções polares e tolerância própria para
  refração. Casos: equador, hemisférios norte/sul, latitudes altas, solstícios/equinócios,
  meios-dias e horizonte, virada de data/ano, bissexto, fuso fracionário, DST e norte deslocado.
  Usar referências externas independentes para pontos conhecidos; a comparação com o addon
  não deve replicar cegamente eventuais erros.
- Verificar cada curva em nós, pontos intermediários, limites, continuidade da meia-noite,
  modo fixo, multiplicadores, valores extremos, dados inválidos e elevação negativa. Testar
  dia polar/noite polar, saltos e passagem por 0/2π.
- Verificar exatamente os quatro valores finais no nó/estado apresentado, incluindo 0 e 1,
  e confirmar que `sun_intensity=0` desliga o disco, não necessariamente o céu ou a luz Sun.
  Testar round-trip `.blend`, undo/redo, dados vinculados/compartilhados, múltiplas cenas,
  drivers concorrentes, troca e remoção do nó.
- Conferir direção do disco versus luz e sombra, com e sem refração e norte; comparar estado
  lógico, publicado e apresentado. Validar erros e fallback quando há recurso ausente.

### 6.2 Desempenho e robustez

- Para cada configuração, executar **3 repetições**, com **120 frames de warm-up e pelo menos
  3.600 frames medidos**, mesma cena, resolução, trajetória, seed, backend e binário para A/B.
  Desativar vsync/pacing durante a medição de desempenho; registrar variações de frequência
  e hardware. Usar relógio determinístico e ciclos lentos e acelerados, com saltos e reversão.
- Cenários: céu estático, ciclo completo, crepúsculo, movimento rápido, alterações de clima,
  múltiplos nós/Worlds, câmera parada/móvel e mudança de cena. Incluir casos **elevação-só**,
  **densidades-só**, material único, instâncias de grupo, dois Worlds/cenas no mesmo player,
  troca de cena, undo/remoção de nó, worker lento/falho e EEVEE + Cycles simultâneos. Comparar
  espalhamento simples e múltiplo, presets e referência; testar standalone e embedded. Vulkan é
  obrigatório para o primeiro gate; demais backends declarados suportados precisam de smoke e
  validação apropriada.
- Reportar p50/p95/p99, CPU/GPU por fase, custo total, número de updates, hits/misses, memória
  de pico e estacionária, stalls e idade de mapa/probe **e idade apresentada por consumidor**;
  medir o overhead da instrumentação ligado/desligado. Soak sem crash, corrupção, crescimento
  monotônico de memória ou starvation de atualização. Não atribuir ganhos a GPU a partir de timers
  apenas de CPU.
- Teste de concorrência dedicado ao caminho de LUT: worker ativo + `precompute_sun` na thread
  principal + leitura por Cycles, com verificação de dados e ausência de flicker/corrupção.
- Definir e registrar, após baseline, limites quantitativos de idade em frames/ms para mapa,
  probe e divergência angular, com caso de exceção para salto de tempo e prazo de convergência.
  Até esses limites serem aprovados, o gate da etapa 2 permanece aberto.

### 6.3 Qualidade visual

- Capturar sequências HDR lineares determinísticas com exposição fixa e imagens pós-tonemapping:
  nascer, meio-dia, pôr, crepúsculo, noite e transição 23:59 → 00:00; incluir superfícies de
  rugosidades variadas, sombras e rotações da câmera. Comparar com referência sem aproximação
  sob os mesmos parâmetros; separar ruído de amostragem de erro da otimização.
- Quantificar erro por região do céu, horizonte, disco, reflexos e superfícies, além de diferenças
  temporais entre frames. Estabelecer thresholds e máscaras **antes** do A/B final, com revisão
  visual humana para popping, cintilação, bandas, cores, energia duplicada e ghosting. Sem
  thresholds aprovados e sequências arquivadas, não declarar equivalência visual.
- Comparar explicitamente a implementação otimizada com a referência (passos 64/64, transmitância
  256×64, ozônio log-normal, perfil molecular `powf`) e com a tabela de aproximações do §4.2;
  cada linha da tabela deve ter erro medido e aprovado (ou reversão para o valor de referência).

## 7. Riscos e decisões pendentes

| Risco | Mitigação / decisão |
|---|---|
| Handler de authoring não roda no player ou usa contexto incorreto | Spike da etapa 0; controlador de runtime independente do contexto de UI. |
| Mudança de RNA recompila ou invalida mais do que o esperado | Medir por propriedade; separar dados dinâmicos apenas com testes de propagação. |
| Probe/GI defasado em relação ao disco e Sun | Telemetria por geração, orçamento e idade máxima; documentar recursos baked. |
| Cache explode com curvas contínuas ou dados compartilhados | Orçamento rígido, chave testada, eviction e medição de hit rate e qualidade. |
| Cálculo assíncrono publica estado obsoleto ou acessa dados liberados | Snapshot imutável, geração, cancelamento e teardown testados. |
| ~~LUT cache global mutável compartilhado entre worker, thread principal e Cycles~~ (mitigado 2026-12-08) | Snapshots imutáveis em `SkyLutCache`; disco usa o snapshot do mapa publicado. Residual: sem TSan e sem Cycles real no teste. |
| Aproximações numéricas (passos, LUTs, ozônio, perfil) alteram qualidade sem validação | Tabela de aproximações do §4.2 com erro HDR medido e thresholds antes do A/B; reverter o que exceder. |
| ~~Código morto/artefatos (`precompute_skyview`, backup com espaço)~~ (removido 2026-12-08) | Sky-View amortizada eliminada; reintroduzir só com chamador, API pública e teste. |
| Quantização/histerese ausente impede hits no ciclo contínuo | Aplicar a mesma normalização na key e na LUT, após erro HDR aprovado; nunca quantizar relógio/posição lógica. |
| Valores artísticos geram aparência fisicamente inadequada | Preset neutro; curvas explicitamente artísticas e controle manual independente. |
| Noite escura, disco abaixo do horizonte ou iluminação duplicada | Testes no horizonte; opção noturna separada e controles de luz claramente independentes. |
| Dependência de backend ou mudanças na viewport | Escopo opt-in para jogo, testes por backend e regressão DCC antes de qualquer ampliação. |

**Estado da primeira ação recomendada (atualizado em 2026-12-29, rodada 2):** o passo (1) correção de
erro de base, a aprovação humana dos limiares, a normalização de key/LUT (passo 2) e a medição de idade
apresentada com dois nós (parte do passo 3) **foram executados** (relatório §10). Limiares aprovados: média
0,25, p99/p99,9 0,50, croma 0,02, disco 0,10/0,005. Produção passa contra ref 64/64 e convergida; teto de
500 ms atingido na janela medida com dois nós (≤389,5 ms em 6/6 runs). O que **resta** dentro do plano, em
ordem: (a) decisão de escopo do gate de frametime: se o alvo continuar sendo o estresse rápido `all` para
bater as metas do §1 (p95 ~40 ms atual), atacar a causa medida — **rebuild de material a cada escrita RNA
mesmo com hit de mapa** — ou avançar para interpolação de estados/mapas em HDR linear com erro e memória
medidos; (b) revisão visual humana de sequências HDR (capturas iniciais de estado fixo já mostraram Δ médio
0,358/255 e 0,098% >2/255); (c) memória RSS de processo, outro backend (Vulkan), Worlds/cenas distintos,
teste de Cycles/concorrência e `blender_test` oficial; (d) fechar idade apresentada com medição GPU externa
se se quiser além de timestamps CPU pós-swap. Não foi feito compute GPU nem interpolação de texturas.
