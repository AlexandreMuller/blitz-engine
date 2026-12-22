# AGENTS.md — Blitz-Engine (fork UPBGE)

## 1. Visão técnica do projeto

Fork do UPBGE (Blender Game Engine) sobre o Blender 5.4 alpha / UPBGE 54 alpha (`source/blender/blenkernel/BKE_blender_version.h`), com projeto CMake renomeado para `BlitzEngine` (`CMakeLists.txt:72`). Linguagens: C++20 (`CMAKE_CXX_STANDARD 20`), C, Python (UI/scripts, `PY_LIB_VERSION 3.15` no `GNUmakefile`) e shaders BSL (`.bsl.hh`). Alvo de trabalho nesta máquina: Windows x64, Visual Studio 17 2022, build tree `K:\Blitz-Engine\build_windows_Release_x64_vc17_Release`; o repo também carrega configs para Linux/macOS (`build_files/`).

## 2. Arquitetura e mapa de diretórios

- `source/creator/` — ponto de entrada do `blender.exe` (`creator.cc`, `creator_args.cc`, `buildinfo.c`).
- `source/blenderplayer/` + `source/gameengine/Launcher/` — player standalone e inicialização do jogo.
- `source/gameengine/` — runtime BGE: `Ketsji/` (loop principal, `KX_KetsjiEngine`, `KX_Scene`), `Converter/` (conversão de dados Blender → runtime, `BL_DataConversion`), `Rasterizer/`, `Physics/`, `GameLogic/`, `Expressions/`, `SceneGraph/`, `VideoTexture/`, `Device/`, `Common/`.
- `source/blender/` — núcleo DCC: `blenkernel/` (BKE), `makesdna/` (structs DNA/serialização), `makesrna/` (API RNA), `windowmanager/`, `editors/`, `depsgraph/`, `draw/` (inclui `draw/engines/eevee/` — renderer em tempo real usado pelo jogo), `gpu/` (backends `opengl/`, `vulkan/`, `metal/` + shaders), `python/`, `nodes/`, `io/`, `render/`.
- `intern/` — bibliotecas internas (ghost, guardedalloc, cycles, mantaflow, eigen, etc.). `extern/` — dependências third-party.
- `scripts/` — Python: `startup/bl_ui/` (painéis), `startup/bl_operators/`, `modules/`, `addons_core/` (inclui submódulos `bge_netlogic`, `bge_bricknodes`, `bge_easyonline`, `bge_thelightmapper`).
- `release/` — datafiles (ícones, templates, `scripts/` instalados). `locale/` — traduções.
- `tests/` — `python/`, `gtests/`, `performance/`, `files/`, orquestrados por `build_files/utils/make_test.py` via CTest.
- `build_files/` — `cmake/config/` (presets de build como `blender_release.cmake`, `blender_test_gpu_draw.cmake`), `windows/` (scripts cmd do `make.bat`), `utils/`.
- `docs/` — planos e relatórios do fork (performance de rasterização, GPU, denoise de sombras, migração O3DE, ocean).
- `lib/` — submódulos de bibliotecas pré-compiladas por plataforma (`lib/windows_x64` etc.).
- `areatest_tmp/` — scratch local de testes A/B e logs; não faz parte do produto.

Fluxo de execução do jogo: `creator`/`Launcher` → `Ketsji` (loop) → `Converter` popula `KX_Scene` → `DRW_game_render_loop` → `draw/engines/eevee` → `gpu` (Vulkan/OpenGL). Fluxo de dados de propriedades: DNA (`makesdna`) → RNA (`makesrna`) → UI Python (`scripts/startup/bl_ui/`).

## 3. Comandos de build, teste e execução

Windows (cmd, raiz do repo):

- Build completo (Release, out-of-source em `../build_windows*`): `make.bat`
- Debug: `make.bat debug` — com Ninja: `make.bat ninja`
- Com GTests: `make.bat with_tests` — com testes GPU: `make.bat with_gpu_tests`
- Rodar testes: `make.bat test`
- Formatar código: `make.bat format`
- Wrapper local com retry de link (MSBuild + HostX64, log em `blitz_build.log`): `blitz_build.cmd`

Unix (`GNUmakefile`):

- Build: `make` (alvos `all`, `debug`, `release`, `lite`, `headless`, `bpy`)
- Testes: `make test` — benchmark: `make benchmark`
- Formatar: `make format PATHS="source/blender/blenlib"`
- Checagens estáticas: `make check_cppcheck`, `make check_mypy`, `make check_spelling_py`, `make check_spelling_c`, `make check_spelling_shaders`, `make check_struct_comments`, `make check_size_comments`, `make check_clang_array`

Preset CMake local (`CMakeUserPresets.json`, só testes GPU):

- `cmake --preset phase4c4-tests`
- `cmake --build --preset phase4c4-tests-release`
- `ctest --preset phase4c4-tests-release`

## 4. Padrões de código e convenções

- C++ moderno (`source/blender/`): arquivos `.cc`/`.hh` em snake_case; classes PascalCase; métodos e variáveis snake_case; membros privados com underscore final (`inst_`, `world_ps_`); namespaces aninhados (`blender::eevee`); `#pragma once`; includes por caminho de módulo (`"BLI_math_bits.hh"`, `"eevee_defines.hh"`).
- C++ legado do game engine (`source/gameengine/`): arquivos `.cpp`/`.h`; classes prefixadas (`KX_Scene`, `BL_Action`, `KXNetworkMessage*`).
- DNA/RNA: structs de dados persistidos em `makesdna/DNA_*_types.h`; exposição ao Python em `makesrna/intern/rna_*.cc`; comentários `/** \file \ingroup ... */` e blocos `/** \name ... */ \{ \}`.
- Estilo C/C++: `.clang-format` (ColumnLimit 99, BinPack off, short blocks off); `.clang-tidy` ativa `readability-*`, `bugprone-*`, `modernize-*` com lista de exceções.
- Python: snake_case, `max_line_length = 120`, autopep8 `aggressive = 2` (`pyproject.toml`); black não é formatador oficial (apenas `skip-string-normalization`).
- Shaders: fontes `.bsl.hh` (+ `*_shared.hh` para structs CPU/GPU) processados pelo shader_tool do build; libs compartilhadas em `source/blender/gpu/shaders/`.
- Memória: alocação C via guardedalloc (`intern/guardedalloc`); código novo em `source/blender/` usa RAII/containers `BLI_*`.
- Documentação de plano do fork vive em `docs/` em português; manter esse idioma nesses arquivos.

## 5. Arquitetura de pensamento e regras de decisão

Antes de criar arquivo ou abstração nova, verificar nesta ordem:

1. Módulo análogo existente (ex.: novo passe EEVEE → padrão `eevee_*.{cc,hh}` + `Pipeline`/`Instance`; nova propriedade → DNA + RNA + painel em `bl_ui`).
2. Utilitários `BLI_*`/`BKE_*` e containers GPU/draw já disponíveis.
3. Env vars/toggles `BGE_*` já usados no fork para comportamento experimental, antes de inventar nova configuração.

Critérios de mudança mínima:

- Não alterar layouts DNA sem necessidade — quebra compatibilidade de arquivos `.blend` (`BLENDER_FILE_SUBVERSION`).
- Não mudar assinaturas RNA públicas sem migrar os call sites Python.
- Mudanças no game render loop não podem alterar comportamento do viewport DCC (separar caminhos explicitamente).
- Shaders: validar o passo do shader_tool antes de depurar C++; erro de create-info ausente geralmente é falha de compilação do `.bsl.hh`.

Restrições do domínio:

- Loop de jogo é tempo real (60 FPS): proibido readback/flush bloqueante de GPU no meio do frame; telemetria/estatísticas devem ser assíncronas ou adiadas (ver `docs/PLANO_PERFORMANCE_GPU_ESCALABILIDADE.md` e `docs/RESULTADOS_PERFORMANCE_GPU.md`).
- Perfis `tc_rasterizer`/`[view]` são wall-time de CPU e incluem back-pressure — não interpretar como tempo puro de GPU.
- Antes de propor teoria de performance, consultar os planos/resultados em `docs/`; várias fases já estão executadas e não devem ser re-propostas.

Validação antes de entregar:

- Build do alvo afetado (para shaders, o projeto de shaders do EEVEE/draw compila em segundos e expõe erros C2065/C2672).
- Testes relevantes: `ctest` do preset ou `make test`; regressões visuais via render headless A/B com o `blender.exe` recém-lincado.
- `git diff --check` limpo e sem marcadores de conflito (`<<<<<<<`) em `source/`.

## 6. Limites e proibições

Sem pedido explícito, nunca:

- Editar `extern/`, `lib/*` (submódulos de libs pré-compiladas) ou `scripts/addons_core/bge_*` (submódulos: netlogic, bricknodes, easyonline, thelightmapper).
- Editar a build tree (`K:\Blitz-Engine\build_windows_*`) ou artefatos gerados (`buildinfo`, `bin/`, `*.tlog`, `CMakeCache.txt`).
- Commitar/empurrar scratch local: `areatest_tmp/`, `blitz_build.log`, `blender.crash.txt`, scripts A/B temporários.
- Reformatar arquivos inteiros fora do escopo da tarefa (formato é por-path: `make format PATHS=...`).
- Introduzir dependência nova sem justificativa; dependências entram via `extern/`, `intern/` ou submódulo em `lib/`.
- Fazer merge/rebase/push ou mexer em branches `backup/*` sem autorização.
- Mudar versionamento (`BKE_blender_version.h`) ou ciclo de release.

## 7. Formato de resposta e entrega

- Responder em português, direto ao diagnóstico ou ao código, sem preâmbulo.
- Citar caminhos exatos dos arquivos alterados e o comando de validação executado (ou declarar explicitamente que não houve build/teste).
- Apontar riscos concretos: ABI DNA, compatibilidade de shaders, custo de frame, arquivos que precisam de recriação manual na build tree.
- Comandos para o usuário rodar: uma linha só, compatíveis com Git Bash (sem continuações `^` nem `set "VAR="` de cmd).
- Nunca citar símbolos, funções ou arquivos que não foram lidos nesta sessão; se não foi verificado, dizer que não foi verificado.
