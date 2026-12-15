# Plano — Vehicle Wrapper → BlitzVehicle (Vehicle Fundamentals)

> **Referência vital:** `https://vehicle-fundamentals.prototypeeverything.com/llms-full.txt`
> (Vehicle Fundamentals v1.5.0, Prototype Everything). Este plano é uma reescrita do
> `KX_VehicleWrapper`/`btRaycastVehicle` para `BlitzVehicle`; **todas** as fórmulas, constantes,
> defaults, ordem do passo e critérios de qualidade vêm desse documento. Em qualquer conflito,
> a referência prevalece. O link deve ser consultado antes de implementar cada módulo.
>
> **Acompanhamento atualizado:** 2026-12-10. Só marque uma entrega como concluída após o gate
> indicado e com evidência registrada em `docs/RESULTADOS_VEHICLE_FUNDAMENTALS.md`.
>
> **Escopo:** físico do jogo (UPBGE), sem alterar o comportamento DCC fora do loop de física.
> **Decisões travadas:** novo solver `BlitzVehicle` convive com o legado `btRaycastVehicle`;
> o modelo novo é **default** em `bge.constraints.createVehicle`; o caminho deprecado
> `createConstraint(... VEHICLE_CONSTRAINT)` permanece no legado; M1 é a primeira entrega;
> assists e rampas de input ficam em C++; código + docs + testes vão para o repositório.

### Quadro de acompanhamento

Etiquetas: **CONCLUÍDA** = gate e evidência registrados; **PARCIAL** = implementação/medição feita,
gate aberto; **EM ANDAMENTO** = trabalho ativo; **NÃO INICIADA** = sem implementação;
**BLOQUEADA** = depende de entrega anterior; **CONDICIONAL** = só começa com evidência.

| Fase / entrega | Estado | Próximo gate |
|---|---|---|
| M0 — Scaffolding e interface | CONCLUÍDA (2026-12-10) | Gate cumprido; ver `docs/RESULTADOS_VEHICLE_FUNDAMENTALS.md`. |
| M1 — Contato multi-raio + suspensão + pneu | CONCLUÍDA (2026-12-10) | 33/33 checks, 26/26 unitários, legado intacto; ver `docs/RESULTADOS_VEHICLE_FUNDAMENTALS.md`. |
| M2 — Direção (Ackermann/assist/wheel/rollover) | NÃO INICIADA | M1 aprovada; curvas e limites dentro da referência. |
| M3 — Freios + ABS + handbrake + standstill | BLOQUEADA | Distância de frenagem ≈ `v²/(2μg)`, sem travamento indevido. |
| M4 — Drivetrain + arrasto + speed limit | BLOQUEADA | Curva de torque, trocas, engine braking e top speed coerentes. |
| M5 — Assists + input completos em C++ | BLOQUEADA | Traction/drift/handbrake/burnout/counter-steer e telemetria. |
| M6 — API/Docs/Templates/Presets | BLOQUEADA | RST, template e migração documentados. |
| M7 — Validação e performance | BLOQUEADA | Suíte determinística, orçamento de raycasts, regressão do legado. |

## 1. Ponto de partida e lacunas

O `Vehicle Wrapper` atual é uma fachada fina sobre o `btRaycastVehicle` do Bullet:

- `source/gameengine/Ketsji/KX_VehicleWrapper.cpp:362` — métodos: `addWheel`, `setSteeringValue`,
  `applyEngineForce`, `applyBraking`, `setTyreFriction`, `setSuspensionStiffness/Damping/Compression`,
  `setRollInfluence`, `rayMask`.
- `source/gameengine/Physics/Bullet/CcdPhysicsEnvironment.cpp:154` (`WrapperVehicle`) e `:1970`
  (`CreateVehicle`) — 1 raio por roda via `BlenderVehicleRaycaster`; tuning global `gTuning`.
- `source/gameengine/Physics/Common/PHY_IVehicle.h` — interface só com setters básicos.
- `extern/bullet2/src/BulletDynamics/Vehicle/btRaycastVehicle.*` — pneu/suspensão simplificados.
- Exposição: `KX_PyConstraintBinding.cpp:521` (`createVehicle`) e `:466` (`createConstraint`);
  registro em `KX_PythonInitTypes.cpp:267`; docs em `doc/python_api/rst/bge_types/bge.types.KX_VehicleWrapper.rst`.

### Lacunas frente aos Fundamentals

| Área | Hoje (Bullet) | Alvo (referência) |
|---|---|---|
| Contato | 1 raio pontual | Multi-raio / roda volumétrica |
| Pneu | `frictionSlip` linear | Slip ratio/ângulo, grip de pico, combined slip, círculo de fricção, relaxation |
| Suspensão | mola+amortecedor Bullet | Travel, anti-roll, velocidade exata de compressão, força não-negativa |
| Direção | ângulo direto | Curvatura, Ackermann, steering assist, wheel limit, rollover limit |
| Freios | `m_brake` por roda | Peak torque, ABS, handbrake separado, cornering share, standstill hold |
| Drivetrain | `applyEngineForce` cru | Curva de torque, embreagem, câmbio auto, engine braking, LSD, motor elétrico |
| Arrasto | ausente | `½·ρ·C_dA·v²` no CoM |
| Assists | ausentes | Traction, drift (intent/control/drive/grip/hold), handbrake limit, burnout/line lock, counter-steer |
| Step/unidades | implícito | 120 Hz fixo (`dt=1/120 s`), SI, convenções explícitas |

## 2. Objetivos e critérios globais

### 2.1 Fidelidade à referência
- Toda fórmula, constante e default deve citar a seção correspondente do `llms-full.txt`.
- Não introduzir "load transfer" manual: ele emerge do rigid body.
- Assists obedecem à regra **take away, never add**.
- Combined slip e friction circle são alternativas, não somas.
- ABS só no freio de pé; handbrake continua capaz de travar.

### 2.2 Compatibilidade
- Métodos atuais preservados; `applyEngineForce`/`applyBraking`/`setTyreFriction` mantêm semântica
  e passam a mapear para o modelo novo.
- `createVehicle` usa o modelo novo por padrão; `model="legacy"` restaura o `btRaycastVehicle`.
- `createConstraint(... VEHICLE_CONSTRAINT)` (deprecado) permanece no legado para não quebrar jogos.
- Template `scripts/templates_py_components/vehicle_wheeled.py` atualizado, com nota de migração.

### 2.3 Determinismo e performance
- Física em passo fixo de 120 Hz (`KX_KetsjiEngine::PHYSICS_TIMESTEP = 1/120`); nunca por frame; sem `time.sleep`/FPS acumulado.
- Orçamento de raycasts explícito (ex.: 4 rodas × 4 raios = 16/step); LOD por distância; opção 1 raio.
- Forças aplicadas em `btActionInterface::updateAction` como **impulsos (F·dt)**. Correção do M0: no Bullet
  vendorizado `updateActions` roda *depois* do solver/integração e `clearForces()` apaga forças no fim do
  `stepSimulation`; `applyForce` ali seria perdido (ver RESULTADOS, M0).

### 2.4 Regra de aceite de cada patch
1. baseline e A/B no mesmo binário, cena, resolução e trajeto;
2. ganho no alvo **ou** correção de comportamento com justificativa registrada;
3. sem regressão do legado e sem degradar p95 da física;
4. telemetria e fallback de A/B durante o desenvolvimento;
5. testes determinísticos e regressão aprovados.

## 3. Arquitetura alvo

**Novo solver `BlitzVehicle` (forças diretas no rigid body) + legado preservado.**

| Componente proposto | Responsabilidade | Local provável |
|---|---|---|
| `BlitzVehicle` | Action/solver, ordem do passo, orquestração | `source/gameengine/Physics/Bullet/BlitzVehicle.{h,cpp}` |
| `BlitzWheel` | Multi-raio, suspensão, transform de roda | `.../BlitzWheel.{h,cpp}` |
| `BlitzTireModel` | Curvas, combined slip, friction circle, relaxation | `.../BlitzTireModel.{h,cpp}` |
| `BlitzDrivetrain` | Motor/embreagem/câmbio/electric/LSD | `.../BlitzDrivetrain.{h,cpp}` |
| `BlitzAssists` | Traction/drift/handbrake/burnout/counter-steer/input | `.../BlitzAssists.{h,cpp}` |
| `BlitzVehicleConfig` | Structs, defaults, presets, conversão de frame | `.../BlitzVehicleConfig.h` |
| `PHY_IVehicle` estendido | Config + telemetria (default no-op) | `source/gameengine/Physics/Common/PHY_IVehicle.h` |

Nomes são propostos, não classes existentes.

Integração:
- `CcdPhysicsEnvironment::CreateVehicle(ctrl, model)` escolhe `BlitzVehicle` ou `WrapperVehicle`.
- `BlitzVehicle` é registrado com `m_dynamicsWorld->addAction` e sincroniza transform das rodas
  no `ProceedDeltaTime` (equivalente a `WrapperVehicle::SyncWheels`).
- `KX_VehicleWrapper` faz `dynamic_cast` para a interface estendida; no legado, métodos novos
  retornam erro claro.
- Conversão de frame Blender (Z-up) ↔ frame interno (x direita, y cima, z frente) na borda;
  ângulos documentados em rad/graus por método.

## 4. Modelo físico (mapeado à referência)

> Consultar `llms-full.txt` para as fórmulas completas; aqui ficam as decisões de implementação.

### 4.1 Contato multi-raio / roda volumétrica
- N raios distribuídos na largura + amostragem circunferencial opcional.
- `springLength = d − r`; `compression = travel − springLength`.
- Agregação: normal do contato mais profundo, força de mola somada/distribuída, ponto médio para o pneu.
- `rayCount=1` reproduz o legado; default novo 2–4. Parâmetros: `rayCount`, `wheelWidth`, `raySpread`.

### 4.2 Suspensão
- `F_s = max(0, k·x + c·ẋ)`, `ẋ = −dot(v_rel, up)`; versão exata em inclinação com blend por normal.
- Anti-roll por eixo; `F_z` do pneu = força da suspensão.

### 4.3 Pneu
- Estados holding/locked/spinning/rolling com histerese (1,25× pico).
- Slip ratio/ângulo, combined slip, friction circle (só ABS-holding), relaxation, rolling resistance,
  limite de torque do pneu e standstill hold (<0,4 m/s).
- Defaults: κ_pico=0,15; α_pico=6°; grip long/lat 1,00/1,05; sliding 0,70/0,75; presets eco/touring/sport/UHP/semi-slick/truck.

### 4.4 Direção
- Curvatura `κ=s/R_min`, Ackermann por eixo com `turnCenter`.
- Steering assist (reach 0,7→1,2, limite `s_grip=μgR_min/v²`, lead, back-off).
- Wheel limit (`θ_travel ± α_pico`), counter-steer livre, rollover limit para veículos altos.

### 4.5 Freios + ABS + handbrake
- Peak torque `μ_pico·F_z·r`; rear cornering share `max(sqrt(1−λ²),0,2)` com λ do passo anterior.
- Fade de engine braking durante ABS; handbrake não limitado; standstill hold e lock speed.

### 4.6 Drivetrain
- Motor: curva de torque, idle/max rpm, embreagem (slip/launch), engine braking, rev limiter.
- Câmbio auto por road speed, delay e sem troca no ar; diferencial aberto + LSD.
- Motor elétrico (torque/power, redução, regen/limite); arrasto `−½ρC_dA|v|v`; `speedLimit`.

### 4.7 Assists e input (C++)
- Input: throttle −1…1, brake/handbrake/burnout 0…1, steer −1…1, com rampas de pedal.
- Traction, drift intent/control/drive/grip/hold, handbrake limit, burnout/line lock, counter-steer.
- Telemetria exposta ao Python.

### 4.8 Ordem do passo (fixo 120 Hz)
1 clamp input + snapshot → 2 velocidades locais/slide → 3 intent/control/counter-steer →
4 direção + Ackermann + wheel limit + contatos → 5 handbrake limit → 6 drive torque →
7 estados de assist → 8 por eixo (traction → diferencial → traction brake → ABS → pneu → spin → freio) →
9 arrasto → 10 memorizar estado.

## 5. API planejada (`KX_VehicleWrapper`)

Métodos atuais preservados. Novos (camelCase):

| Grupo | Métodos |
|---|---|
| Veículo | `setMass`, `setCenterOfMass`, `setTurningCircle`, `setTurnCenter`, `setMaxBrakeTorque`, `setMaxHandbrakeTorque`, `setSpeedLimit`, `setDragArea`, `setDriveType`, `setAssists`, `setInput`, `applyPreset` |
| Eixo/roda | `setAxleConfig`, `setWheelConfig`, `setTireConfig`, `setTirePreset`, `setSuspension*` (existentes) |
| Drivetrain | `setEngineConfig`, `setGearboxConfig`, `setElectricConfig`, `setGear`, `getGear`, `getRpm` |
| Telemetria | `getVehicleState`, `getWheelState` (grounded, load, slipRatio, slipAngle, spin, locked, absActive, suspLength, contactPoint/Normal, drive/brakeTorque) |

`bge.constraints.createVehicle(chassis, model="fundamentals")`; legado via `model="legacy"`.

## 6. Fases de implementação

### M0 — Scaffolding e interface [CONCLUÍDA]
**Prioridade:** bloqueadora. **Esforço:** 2–4 dias.
- `BlitzVehicleConfig.h` (structs/defaults/presets), extensão de `PHY_IVehicle` (default no-op).
- `BlitzVehicle` stub registrado como action; factory `CreateVehicle(..., model)`; flag Python.
- `KX_VehicleWrapper` passthrough e erro claro no legado; CMake.
- **Aceite:** build ok; legado idêntico; modelo novo sem-op.
- **Nota:** em M0 o default de `createVehicle` permaneceu `legacy` (`PHY_VEHICLE_MODEL_DEFAULT`); virou `fundamentals` no gate do M1 (2026-12-10).

### M1 — Contato multi-raio + suspensão + pneu [CONCLUÍDA]
**Prioridade:** primeira entrega. **Esforço:** 1–2 semanas.
- `BlitzWheel` (multi-raio + suspensão + anti-roll), `BlitzTireModel` (slip/combined/friction circle/
  rolling resistance/standstill/histerese), passo de contato → suspensão → pneu → freio simples → arrasto básico.
- API subset de M1 + telemetria por roda; CMake; testes.
- **Aceite:** anda/esterça/freia em plano e meio-fio com 2–4 raios; sem jitter parado nem creep;
  multi-raio sem "pop"; telemetria disponível; legado intacto.
- **Evidência (2026-12-10):** cena determinística 33/33 (digest `ae5fb88c...`), pneu 26/26, kerb 90°/45°,
  slope hold, legado `y-vel -16.90` após 4 s; detalhes em `docs/RESULTADOS_VEHICLE_FUNDAMENTALS.md`.

### M2 — Direção [NÃO INICIADA]
**Esforço:** 1 semana. Curvatura, Ackermann, steering assist, wheel limit, rollover, reverse.
**Aceite:** ângulos dentro da referência; counter-steer livre; rollover respeitado.

### M3 — Freios [BLOQUEADA]
**Esforço:** 1 semana. ABS, handbrake, rear cornering share, lock/hold.
**Aceite:** frenagem ≈ `v²/(2μg)`; ABS sem travar; handbrake trava; parado não desliza.

### M4 — Drivetrain + arrasto [BLOQUEADA]
**Esforço:** 1–2 semanas. Motor/embreagem/câmbio/engine braking/LSD/elétrico/arrasto/speed limit.
**Aceite:** curva de torque, trocas e top speed coerentes; burnout atinge limiter; troca por road speed.

### M5 — Assists + input [BLOQUEADA]
**Esforço:** 1–2 semanas. Traction, drift completo, handbrake limit, burnout/line lock, counter-steer, rampas.
**Aceite:** drift sustentado com teclado; sem spin indevido sob ABS; burnout próximo da parada.

### M6 — API/Docs/Templates/Presets [BLOQUEADA]
**Esforço:** 3–5 dias. RST, template atualizado, presets, nota de migração.

### M7 — Validação e performance [BLOQUEADA]
**Esforço:** 3–5 dias. Suíte determinística, orçamento de raycasts, regressão do legado.

## 7. Mapa de arquivos

**Novos:** `source/gameengine/Physics/Bullet/BlitzVehicle.{h,cpp}`,
`BlitzWheel.{h,cpp}`, `BlitzTireModel.{h,cpp}`, `BlitzDrivetrain.{h,cpp}`,
`BlitzAssists.{h,cpp}`, `BlitzVehicleConfig.h`.

**Modificados:** `PHY_IVehicle.h`; `CcdPhysicsEnvironment.{h,cpp}` e `CMakeLists.txt`;
`KX_VehicleWrapper.{h,cpp}`; `KX_PyConstraintBinding.cpp`; `KX_PythonInitTypes.cpp` se necessário;
`doc/python_api/rst/bge_types/bge.types.KX_VehicleWrapper.rst`;
`scripts/templates_py_components/vehicle_wheeled.py`; (opcional) `scripts/modules/bge_extras/vehicle/`.

## 8. Testes e validação obrigatória

- **Unitários C++:** curvas de pneu, combined slip, friction circle, suspensão, motor/embreagem,
  troca de marcha, drift intent, handbrake limit, counter-steer.
- **Simulação determinística (dt=1/120):** frenagem ≈ `v²/(2μg)`, top speed, parado sem creep/jitter,
  ABS sem travar, drift sustentado, meio-fio sem "pop".
- **Integração Python** e **regressão do template legado**.
- **Performance:** orçamento de raycasts (ex.: 16/step), sem regressão do legado.
- **Relatórios:** cada fase gera tabela antes/depois, fingerprint de config e decisão
  `adotar`/`manter opt-in`/`rejeitar` em `docs/RESULTADOS_VEHICLE_FUNDAMENTALS.md`; artefatos locais em
  `areatest_tmp/` (não vão para o remoto).

## 9. Riscos e mitigação

- **Ordem de forças:** verificado no M0 — `updateAction` roda depois do solver; usar impulsos `F·dt`.
- **Default novo:** legado via `model="legacy"` + regressão; `createConstraint` fica no legado.
- **Frame/units:** adapter Z-up/radianos na borda; docs por método.
- **Performance multi-raio:** default 2–4, LOD por distância, opção 1 raio.
- **Não forkar o Bullet:** ação customizada, mantendo upgrades de `extern/bullet2` simples.
- **Determinismo:** passo fixo, sem física por frame.

## 10. Sequência de execução recomendada

| Ordem | Entrega | Gate para avançar |
|---:|---|---|
| 0 | M0 scaffolding/interface | build ok, legado idêntico |
| 1 | M1 multi-raio+suspensão+pneu | carro dirigível e telemetria |
| 2 | M2 direção | ângulos e limites corretos |
| 3 | M3 freios/ABS/handbrake | frenagem e estabilidade |
| 4 | M4 drivetrain/arrasto | torque, trocas e top speed |
| 5 | M5 assists/input | drift/burnout/traction |
| 6 | M6 docs/templates | RST e migração |
| 7 | M7 validação/performance | suíte e orçamento aprovados |

## 11. Pendências do M0 — fechadas (2026-12-10)
- `setSteeringValue`: radianos (compat), documentar no RST.
- `rayCount` default do modelo novo: 2 por roda; 1 = legado.
- Save/load de veículos: fora de escopo.
- `createConstraint(... VEHICLE_CONSTRAINT)`: já emite aviso de depreciação e fica no legado.
