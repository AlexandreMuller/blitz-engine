# Blitz Infinite Ocean — plano de reescrita

## Estado deste documento

Este é um **plano de arquitetura e validação**, não a documentação de um recurso concluído.
A implementação anterior, baseada em clipmap estático, quatro ondas de Gerstner, ruído de
normais e cache FFT curto, foi rejeitada por qualidade visual. Seus resultados de compilação e
funcionamento não constituem aceite estético e não devem orientar a nova solução.

Os scripts Python do protótipo anterior devem ser removidos. As alterações C++/GLSL existentes
ficam temporariamente congeladas até o spike de tesselação; não serão expandidas como se fossem
a base definitiva. Alterações alheias no repositório não fazem parte desta remoção.

## 1. Diagnóstico

O erro anterior não foi apenas escolher um método de LOD ruim. Foi tratar o oceano como uma
malha deslocada com um shader de água, em vez de um sistema acoplado de síntese espectral,
amostragem, geometria adaptativa, filtragem e transporte de luz.

- Quatro Gerstner mais ruído produzem um padrão genérico e direcionalmente pobre.
- Trocar clipmap por tesselação, mantendo esse mesmo campo de ondas, não resolve o realismo.
- Normais de alta frequência não substituem deslocamento de baixa frequência, nem vice-versa.
- Cor fixa e transparência aproximada não representam absorção, scattering e reflexão da água.
- Uma sequência FFT curta em loop torna a repetição temporal evidente.
- Espuma calculada apenas no instante atual não representa acumulação, advecção e dissipação.
- Um teste que prova ausência de erros de shader não prova qualidade, estabilidade ou desempenho.

Também é incorreto opor tesselação a LOD. Tesselação controla a densidade dos patches; ainda é
necessário escolher o fator correto por distância/footprint, limitar aliasing e tratar o horizonte.

## 2. Restrição real do Blitz-Engine

A inspeção do código atual mostra que o caminho de materiais do EEVEE declara vertex e fragment
shaders e fixa `GPU_PRIM_TRIS` em seus pipelines. Não foi encontrado suporte a tessellation
control/evaluation (hull/domain) na API pública do módulo GPU nem no backend Vulkan. O backend
OpenGL inclusive registra que tessellation evaluation não é usado pelo módulo GPU.

Consequência: **tesselação nativa não é uma alteração local no node Ocean**. Antes da produção,
é obrigatório um spike isolado que adicione os estágios, o estado de patch e os pipelines aos
backends. Se esse caminho não for viável dentro do escopo, o fallback será CDLOD/quadtree ou
malha radial/projetada com vertex texture displacement — não o clipmap anterior maquiado.

## 3. Arquitetura proposta

### 3.1 Campo de ondas global na GPU

Usar síntese espectral de Tessendorf em tempo real, com Phillips como ponto de partida e JONSWAP
como opção para estados de mar mais controláveis. A simulação não deve depender de bake do Ocean
nem de uma sequência curta repetida.

Pipeline por frame ou por atualização de simulação:

1. Gerar/espectralmente evoluir as amplitudes complexas a partir do estado do mar, vento,
   direção, fetch e dispersão gravitacional.
2. Executar IFFTs separadas para os canais necessários, evitando recomputar o espectro em cada
   vértice ou pixel.
3. Produzir deslocamento horizontal/vertical, derivadas ou normais, Jacobian/folding e dados de
   espuma em texturas float.
4. Amostrar essas texturas no estágio de deslocamento e no fragment shader.
5. Preservar fase e tempo contínuos; o sistema não deve apresentar um loop perceptível.

Usar cascatas para separar swell, ondas médias e detalhe. As escalas não devem ser múltiplos
harmônicos evidentes; orientação, intensidade e fase precisam variar sem destruir a coerência
física. Deslocamento de baixa frequência pertence à geometria; detalhe subpixel pertence às
normais e ao lobo especular filtrado.

### 3.2 Anti-repetição e filtragem

A primeira versão usa cascatas espectrais com escalas e orientações não coincidentes. Se a
repetição ainda for mensurável, evoluir para tiling and blending hexagonal, orientado por flow,
com exatamente três contribuições por texel e blend que preserve covariância. Interpolação linear
comum de normais não é substituto desse blend.

Adotar mipmapping correto e, onde necessário, LEAN mapping para filtrar a distribuição das
normais e o especular pelo footprint do pixel. Não “resolver” distância reduzindo amplitude ou
apagando arbitrariamente as ondas: isso muda o estado do mar em vez de filtrar sua representação.

### 3.3 Geometria adaptativa

A malha é independente do espectro. O objetivo é densidade aproximadamente constante em pixels,
não uma quantidade fixa de anéis ou níveis.

Caminho preferencial:

- Patches enviados como primitivas de tesselação.
- Fatores por aresta e interior calculados do tamanho projetado, distância, resolução e orçamento.
- Fatores compatíveis entre vizinhos para impedir rachaduras.
- Displacement no tessellation evaluation shader, com os mesmos dados do shading.
- Transições contínuas e limites conservadores de altura para culling.

Fallback, caso o spike falhe:

- Quadtree/CDLOD centrado na visão, ou grade radial/projetada centrada na câmera.
- Seleção por erro projetado e morph contínuo; snapping apenas quando necessário à estabilidade.
- Vertex texture displacement, sem avaliar o espectro completo por vértice.

Em ambos os caminhos, uma superfície de longa distância separada cobre o horizonte com custo e
filtragem apropriados. Frustum culling precisa de guard-band para deslocamento e câmera próxima
à água. Tessellation factor, qualidade do espectro e escala de distância são controles distintos.

### 3.4 Shading da água

O shader deve representar água, não um plástico azul transparente:

- Fresnel com IOR da água e reflexão dominante em ângulos rasos.
- Reflexão de céu, probes e SSR/ray tracing conforme disponibilidade e qualidade.
- Refração validada pela profundidade da cena, rejeitando amostras acima da superfície ou sem
  interseção plausível.
- Absorção por comprimento de caminho óptico usando Beer–Lambert, com coeficientes RGB.
- Scattering e cor do corpo d'água separados da cor da reflexão.
- Especular filtrado para evitar cintilação de normais subpixel.
- Contato e espuma integrados sem apagar a estrutura das cristas.

O primeiro aceite deve separar geometricamente os termos: normais, Fresnel, reflexão, refração,
absorção e scattering precisam ter visualizações de debug antes da composição final.

### 3.5 Espuma e interações

Espuma de quebra usa folding/Jacobian e condições de crista como fonte, não como textura final
instantânea. Um estado temporal acumula, advecta pelo fluxo e dissipa a espuma. Contato com
geometria rasa é uma fonte separada.

Interações com barcos, personagens e objetos entram em uma fase posterior por simulação local
SWE ou outro solver delimitado. Essa simulação escreve height/flow e espuma locais sobre o campo
espectral global; não se deve tentar resolver o oceano inteiro com SWE.

### 3.6 Tempo, física e runtime

- Avaliar posições nos tempos anterior, atual e posterior para motion vectors coerentes.
- Depth, shadow, velocity, planar reflection e shading devem compartilhar o mesmo deslocamento.
- Consultas CPU de altura/fluxo usam readback assíncrono ou cache atrasado; nunca readback
  síncrono por objeto a cada frame.
- A API de gameplay precisa declarar explicitamente precisão e atraso da consulta.
- Buoyancy deve amostrar o mesmo campo global, acrescido das interações locais quando existirem.
- Atributos artísticos expostos: vento, direção, intensidade, fetch, swell, choppiness, escalas
  das cascatas, densidade geométrica, absorção, scattering, IOR, rugosidade mínima e espuma.

## 4. Fases e gates

### Fase 0 — limpeza e isolamento

Remover os scripts do protótipo e suas entradas de menu. Congelar o código nativo anterior até
definir o backend de tesselação. Nenhum recurso rejeitado será apresentado como base aprovada.

**Gate:** menus e addons antigos ausentes; alterações de terceiros preservadas.

### Fase 1 — spike de tesselação

Implementar o menor exemplo possível de patch deslocado, separado do material final. Cobrir API
de create-info, OpenGL, Vulkan, primitive patch, fatores por aresta/interior e interfaces entre
estágios. Depois verificar depth, velocity, shadow e planar passes.

**Gate:** patch visível e estável nos backends-alvo, sem cracks, com deslocamento idêntico em
todos os passes e profiling inicial. Se falhar, registrar a limitação e escolher explicitamente
o fallback antes de prosseguir.

### Fase 2 — simulação espectral

Criar cascatas GPU, IFFT, mapas de deslocamento/derivadas/Jacobian e evolução temporal contínua.
Validar energia, dispersão, normais e wrapping matemático antes do shading.

**Gate:** heightfield animado correto em vista aérea e ao nível da água, sem loop curto e sem
repetição espacial dominante.

### Fase 3 — densidade e horizonte

Integrar tesselação ou fallback, culling conservador, geomorphing/fatores estáveis, filtragem por
footprint e superfície de longa distância.

**Gate:** wireframe com densidade orientada a pixels, transições sem popping, sem cracks e sem
buracos no horizonte durante movimento de câmera.

### Fase 4 — água e filtragem

Integrar Fresnel, reflexões, refração, absorção, scattering e especular filtrado. Introduzir
LEAN e/ou tiling and blending somente após medir a necessidade.

**Gate:** cenas de água profunda/rasa, contra o sol e close-up com leitura clara de volume,
cristas, reflexo e refração, sem cintilação excessiva.

### Fase 5 — espuma, interação e gameplay

Adicionar espuma temporal, contato, consultas assíncronas e, por último, simulação local.

**Gate:** espuma com persistência e movimento coerentes; buoyancy acompanha o campo visual dentro
do atraso documentado; interações não alteram instavelmente o oceano global.

### Fase 6 — integração e escalabilidade

Validar TAA, motion blur, sombras, probes, instalação no player e presets de qualidade. Perfilar
simulação, tesselação/geometria e fragment shading separadamente.

**Gate:** build e instalação reproduzíveis, profiling real e aceite visual interativo. Metas de
milissegundos só serão definidas após medir o hardware-alvo; não serão inventadas neste plano.

## 5. Matriz obrigatória de aceite

### Visual

- Câmera ao nível da água, aérea, contra o sol, close-up e longa distância.
- Calmaria e tempestade, com mudanças de vento sem reinício ou salto temporal.
- Água profunda e rasa, costa e objetos parcialmente submersos.
- Câmera parada e em movimento paralelo às cristas.

### Geometria e espectro

- Wireframe, fatores de tesselação e footprint em pixels.
- Vizinhos sem cracks, horizonte contínuo e transições sem popping.
- Comparação de autocorrelação e inspeção de longa duração para repetição espacial/temporal.
- Deslocamento consistente entre shading, depth, velocity, sombras e reflexões.

### Temporal e desempenho

- TAA e motion blur sem ghosting dominante em espuma, reflexos e cristas.
- Perfil A/B com oceano ligado/desligado, mesma câmera, resolução e duração.
- Custos separados de IFFT, atualização de texturas, geometria e shading.
- Teste interativo obrigatório: render headless não comprova aceite temporal ou estético.

## 6. Referências e o que cada uma realmente sustenta

- Ubisoft La Forge, *Making Waves in Ocean Surface Rendering Using Tiling and Blending*:
  FFT/Tessendorf, displacement no vertex shader, tiling/blending hexagonal, preservação de
  covariância, flow e LEAN mapping.
  https://www.ubisoft.com/en-us/studio/laforge/news/5WHMK3tLGMGsqhxmWls1Jw/making-waves-in-ocean-surface-rendering-using-tiling-and-blending

- Unreal Engine, *Water Meshing System and Surface Rendering*: quadtree por câmera, morph,
  tessellation factor, malha de longa distância e Single Layer Water. É também evidência de que
  tesselação e seleção de densidade coexistem.
  https://dev.epicgames.com/documentation/unreal-engine/water-meshing-system-and-surface-rendering-in-unreal-engine?application_version=5.0

- 80 Level, *Developing a Next-Gen Water Rendering Solution for Games*: tesselação/CDLOD,
  quadtree GPU, virtual textures, separação entre espectro global e SWE local e consultas de
  altura/fluxo.
  https://80.lv/articles/developing-a-next-gen-water-rendering-solution-for-games

- GPU Gems 2, *Using Vertex Texture Displacement for Realistic Water Rendering*: grade radial,
  vertex texture displacement, separação de frequências, pass de composição e bounds para culling.
  https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-8-using-vertex-texture-displacement-realistic

- Terrain3D: referência de streaming e dados por regiões. Seu geomorphing clipmap não é evidência
  contra clipmaps nem uma justificativa para reutilizar a malha rejeitada.
  https://terrain3d.readthedocs.io/en/stable/docs/introduction.html

- Shadertoy `MdXyzX`: oceano procedural por raymarch de heightfield, não uma implementação de
  malha tessellated. Serve como referência visual de composição de octaves, não como arquitetura
  direta para este recurso.
  https://www.shadertoy.com/view/MdXyzX

- Shadertoy `XdsGDB`: boia e oceano renderizados por técnicas de ray tracing/raymarch. Não fornece
  por si só uma solução de tesselação para o EEVEE.
  https://www.shadertoy.com/view/XdsGDB

- Shadertoy `4d2cDy`: referência visual indicada para água profunda e espuma; requer leitura e
  extração do código antes de qualquer porte.
  https://www.shadertoy.com/view/4d2cDy

- Shadertoy `4dSBDt` e Vertex Shader Art: permanecem apenas como referências visuais até seu
  código ser analisado; nenhuma técnica específica é atribuída a eles neste plano.
  https://www.shadertoy.com/view/4dSBDt
  https://www.vertexshaderart.com/art/TGGLggjxQgLPEFHWx/

## 7. Decisão imediata

Não implementar novamente todos os nodes, addons e passes de uma vez. A próxima entrega técnica
deve ser apenas o **spike de tesselação**, com fallback decidido por evidência. Depois disso, o
campo espectral e o shading entram por fases com aceite visual, evitando repetir uma entrega
funcional mas esteticamente inadequada.

### Estado do spike em 20/12/2026

Foi adicionado um caminho experimental de patches com `GPU_PRIM_PATCHES`, tessellation
control/evaluation e contagem de pontos no `ShaderCreateInfo`. O build Release do `blender.exe`
compila e linka. OpenGL cobre linkagem, specialization constants e compilação em subprocesso;
Vulkan cobre módulos, estado de tesselação, ordem dos estágios e chave de cache. Metal rejeita o
recurso explicitamente.

O teste `shader_tessellation_patch` desenha um quad tessellated e lê os pixels central e do
canto. Em 20/12/2026, na RTX 3060, os quatro casos passaram: OpenGL, OpenGL com workarounds,
Vulkan e Vulkan com workarounds. O teste confirma compilação, criação do pipeline, configuração
de quatro control points, tesselação e rasterização correta de um patch básico.

Esse resultado fecha apenas o **subgate de infraestrutura mínima**. O gate completo da Fase 1
continua aberto: ainda não há deslocamento de oceano, avaliação de cracks entre vizinhos,
profiling nem integração com depth, velocity, shadow ou planar passes do EEVEE. Não constitui
aceite visual do oceano.

Para reproduzir o teste nesta configuração, o CMake usa `WITH_GTESTS=ON`,
`WITH_GPU_BACKEND_TESTS=ON` e `WITH_TESTS_SINGLE_BINARY=OFF`; o executável é
`bin/tests/Release/gpu_shader_test.exe`, com filtro `*shader_tessellation_patch*`. O build do
runner usa `PreferredToolArchitecture=x64` e um `_MSPDBSRV_ENDPOINT_` próprio para evitar as
falhas intermitentes de PDB/RPC observadas no MSVC.


### Build funcional e smoke test do node em 20/12/2026 (noite)

A árvore `K:\Blitz-Engine\build_windows_Release_x64_vc17_Release` (criada do zero às 18:18) foi
reconfigurada e recompilada de forma incremental — aproveitando os objetos já compilados — com
`WITH_GTESTS=OFF`, `WITH_GPU_BACKEND_TESTS=OFF` e `WITH_GPU_DRAW_TESTS=OFF`. O build da solução e o
target `INSTALL` terminaram às 20:19:49 sem erros, gerando `bin/Release/blender.exe` e
`bin/Release/blenderplayer.exe` (20:18). O build tree completo ficou em **~27 GB**.

Verificações executadas no `blender.exe` recém-compilado (5.4.0 Alpha, hash `d4186022aa89`):

1. Boot headless limpo, sem crash de create-info de shader e encerramento normal.
2. Node `ShaderNodeOceanWaves` (`SH_NODE_OCEAN_WAVES`) registrado e instanciável via Python, com
   os sockets de inputs (`Position`, `Time`, `Spectral Displacement` etc.) e outputs
   (`Displacement`, `Normal`, `Foam`, `Time`) esperados.
3. Render EEVEE headless (128×128) com `Normal` e `Displacement` conectados ao Principled BSDF —
   ligação real, para evitar eliminação do node por dead-code no compilador de nodetree — compilou
   e executou o GLSL do oceano (`use_ocean_waves` / `eevee_ocean_lib`) sem erros. Imagem válida em
   `areatest_tmp/smoke_ocean_active.png`.

**Advertência obrigatória sobre disco e testes:** `WITH_GTESTS=ON` combinado com
`WITH_TESTS_SINGLE_BINARY=OFF` e build da `BlitzEngine.sln` inteira (`ALL_BUILD`) gerou centenas de
executáveis de teste separados em `bin/tests/Release` com `.pdb` próprios de ~0,5–1,5 GB cada —
**mais de 120 GB só de PDB** (e um build tree total de ~146 GB, idêntico ao que motivou a limpeza
anterior). Não era código residual nem arquivos corrompidos: era a duplicação estrutural de símbolos
por suíte de teste. Para build funcional do motor, manter GTests em `OFF`. Se for preciso reexecutar
`shader_tessellation_patch`, ligar GTests apenas para compilar o **alvo isolado** `gpu_shader_test`
(p.ex. `cmake --build <dir> --config Release --target gpu_shader_test`), nunca a solução inteira.

Este resultado valida compilação, link, registro do node e o caminho de shader ativo no EEVEE. Não
altera o estado do gate completo da Fase 1 registrado acima, que continua aberto para deslocamento
de oceano em cena, cracks entre vizinhos, passes de depth/velocity/sombra, profiling e aceite visual
interativo.

## Correção do Detail e da espuma nos shaders Ocean (20/12/2026, noite)

- `node_ocean_waves_impl` (`eevee_nodetree_lib.bsl.hh`): o `Detail` deixou de usar diferenças finitas de `ocean_noise` (value noise cuja derivada zera nas linhas da grade, gerando quadrados/retângulos com ganho `detail / (2*epsilon)`). Agora usa 4 ondas capilares senoidais em direções variadas com gradiente analítico, atenuadas por `geometric_fade`. Validado com `Detail = 1.35` sem artefatos retangulares na Normal nem no Color do `Ocean Surface`.
- Espuma (`node_ocean_surface_impl` + `ocean_fbm` em `eevee_ocean_lib.bsl.hh`): FBM de 3 oitavas com rotação de eixo entre oitavas, borda de costa modulada por ruído (sem degraus duros do depth buffer) e união suave (`1 - (1-a)(1-b)`) entre espuma de costa e cristas em vez de `max()`, eliminando bordas duras de interseção.
- Lembrete de fiação validada: material `BLENDED`, `Alpha` constante `0.95` no Principled (sem fio em Alpha), `Spectral Blend = 0` quando o espectro FFT não está alimentado.
