# Resultados — Vehicle Fundamentals (BlitzVehicle)

Evidências por fase do plano `docs/PLANO_VEHICLE_FUNDAMENTALS.md`.
Artefatos locais (não vão para o remoto): `areatest_tmp/m0/` e `areatest_tmp/m1/`.

## M0 — Scaffolding e interface (2026-12-10)

**Decisão: adotar (scaffolding).** Modelo novo é stub sem-op; legado inalterado.

### Entregue
| Item | Arquivo |
|---|---|
| Structs de config/input/telemetria (POD, SI, sem dependência de Bullet) | `source/gameengine/Physics/Common/BlitzVehicleConfig.h` |
| `PHY_VehicleModel` + `PHY_VEHICLE_MODEL_DEFAULT` | `PHY_DynamicTypes.h` |
| `PHY_IVehicle` estendida (`GetModel`, `SetVehicleConfig`, `SetInput`, `GetVehicleState`, `GetWheelState`; default no-op `false`) | `PHY_IVehicle.h` |
| `BlitzVehicle` stub (`btActionInterface` + `PHY_IVehicle`) | `Physics/Bullet/BlitzVehicle.{h,cpp}` |
| Factory `CreateVehicle(ctrl, model)`; registro/remoção/lookup/sync de rodas | `CcdPhysicsEnvironment.{h,cpp}`, `DummyPhysicsEnvironment.{h,cpp}`, `PHY_IPhysicsEnvironment.h` |
| Python: `createVehicle(chassis, model=None)`, atributo `model`, `setInput`, `getVehicleState`, `getWheelState` (erro `NotImplementedError` claro no legado) | `KX_PyConstraintBinding.cpp`, `KX_VehicleWrapper.{h,cpp}` |
| CMake | `Physics/Bullet/CMakeLists.txt`, `Physics/Common/CMakeLists.txt` |

### Gate
| Critério | Resultado |
|---|---|
| Build ok | `blenderplayer` Release x64 compila e linka sem erros. |
| Modelo novo registrado como action e executado | `getVehicleState()["steps"] == 25` após 25 frames (um `updateAction` por passo fixo). |
| `createVehicle` sem `model` / `model="legacy"` | `v.model == "legacy"`; `addWheel` ok; `setInput`/`getVehicleState`/`getWheelState` levantam `NotImplementedError`. |
| `model="fundamentals"` | `v.model == "fundamentals"`; `addWheel`, `setInput`, telemetria (zeros) ok; `getVehicleState` por `getVehicleConstraint(id)` ok. |
| `model="bogus"` | `ValueError` com mensagem clara. |
| Legado idêntico | Caminho `btRaycastVehicle` não alterado (só assinatura com `model`). Verificado por smoke; **sem A/B de direção** (não existe cena de regressão; entra em M7). |

Alteração incidental no legado: `createConstraint(... VEHICLE_CONSTRAINT)` agora retorna `None` se
`CreateVehicle` devolver `nullptr` (antes criava um wrapper com ponteiro nulo); e passa `LEGACY` explícito.

### Achado crítico: ordem do passo do Bullet (risco "Ordem de forças" do plano, seção 9)
`extern/bullet2/.../btDiscreteDynamicsWorld.cpp`:
`predictUnconstraintMotion` → colisão → `solveConstraints` (l.480) → `integrateTransforms` (l.486)
→ **`updateActions` (l.489)** → fim de `stepSimulation`: `clearForces()` (l.443).

Consequências (a seção 2.3 do plano dizia "antes do solver", o que **não** é verdade):
1. `updateAction` roda **depois** do solver e da integração.
2. `applyForce`/`applyCentralForce` dentro de `updateAction` são **apagados** por `clearForces()`.
3. **Regra para M1+:** `BlitzVehicle` aplica `F·dt` via `btRigidBody::applyImpulse` (como o `btRaycastVehicle`);
   a velocidade resultante entra na integração do passo seguinte. Documentado em `BlitzVehicle.h`.

### Desvios do plano
- `BlitzVehicleConfig.h` fica em `Physics/Common/` (não em `Bullet/`): precisa ser visível para `PHY_IVehicle` e
  `KX_VehicleWrapper`, sem arrastar Bullet.
- `createVehicle` usa **legacy como default em M0** (`PHY_VEHICLE_MODEL_DEFAULT`), pois o novo modelo ainda é no-op e
  quebraria jogos existentes. A constante virou `FUNDAMENTALS` no gate do M1 (2026-12-10).

### Pendências da seção 11 — decisões
| Pendência | Decisão |
|---|---|
| Unidade de `setSteeringValue` | Radianos (compat com legado); documentar no RST (M6). |
| `rayCount` default | 2 por roda (`BlitzWheelConfig::rayCount`); 1 = comportamento legado. |
| Save/load de veículos | Fora de escopo (hoje não existe). |
| Aviso de migração em `createConstraint(VEHICLE_CONSTRAINT)` | Já emite `EXP_ShowDeprecationWarning`; continua legado. Aviso adicional só quando o default virar `fundamentals`. |

### Pendências do M0 — status no M1 (2026-12-10)
- [x] Apontar `setTyreFriction`/`applyEngineForce`/`applyBraking` para o modelo novo.
- [x] `SyncWheels` passa a usar o resultado do contato/suspensão.
- [ ] Destrutor do ambiente apenas limpa `m_blitzVehicles` (igual ao legado, que não destrói); revisar junto com o ciclo de vida do `KX_VehicleWrapper` (M6/M7).
- [x] Consultar `llms-full.txt` (Suspension, Tire force, Friction circle) antes de implementar M1.

## M1 — Contato multi-raio + suspensão + pneu (2026-12-10)

**Decisão: adotar.** `PHY_VEHICLE_MODEL_DEFAULT` passou a `FUNDAMENTALS`; `model="legacy"` continua
disponível e `createConstraint(... VEHICLE_CONSTRAINT)` permanece no legado.

### Entregue
| Item | Arquivo |
|---|---|
| Pneu com curvas Hermite, slip search, combined slip, friction circle, relaxamento, rolling resistance, standstill e limite de torque | `Physics/Bullet/BlitzTireModel.{h,cpp}` |
| Roda com 1–4 raios, suspensão spring/damper, anti-roll, contato, spin e telemetria | `Physics/Bullet/BlitzWheel.{h,cpp}` |
| Passo M1 (contato → anti-roll → pneu → freio → arrasto), telemetria e `SyncWheels` | `Physics/Bullet/BlitzVehicle.{h,cpp}` |
| Registro/lookup/sync/remoção do modelo novo no ambiente | `CcdPhysicsEnvironment.{h,cpp}` |
| API Python: `setInput`, `setWheelConfig`, `setVehicleConfig`, `setAntiRoll`, `getVehicleState`, `getWheelState`; default `fundamentals` | `KX_PyConstraintBinding.cpp`, `KX_VehicleWrapper.{h,cpp}` |
| Cena e teste determinístico M1; teste unitário do pneu | `tests/python/vehicle/` |
| CMake | `Physics/Bullet/CMakeLists.txt` |

### Gate
| Critério | Resultado |
|---|---|
| Build | `blenderplayer` Release x64 compila e linka sem erros. |
| Determinismo | 33/33 checks; digest `ae5fb88c8a2a62c4e6e40bfd191bf729`. |
| Um passo por tick | `steps=600`, `dt=0.008333` (120 Hz); 4 rodas em contato; 8 raios. |
| Parado | `z=0.6486`, compressão `0.2000 m`, jitter `5.36e-7 m`, creep `0.0001 m/s`. |
| Aceleração | `9.640 m/s` vs `9.929` esperado; reta `x=0.0000`; nenhuma roda patinando. |
| Frenagem no pico | `24.70 m`; reta `max |x|=0.000`; para e segura sem creep. |
| Frenagem pedal cheio (20 m/s) | `21.66 m`; 444 amostras de roda travada acima de 3 m/s; para e segura. |
| Frenagem travada (8 m/s) | `4.42 m`; 324 amostras de roda travada acima de 3 m/s; para e segura. |
| Direção | `+0.352 rad/s` (esquerda), `R=25.9 m` (cinemático 26), roll `0.095 rad`. |
| Meio-fio 90° | sem pop; `max |vz|=0.211 m/s`. |
| Meio-fio 45° | sem pop; `max |vz|` 1/2/4 raios = `0.166/0.153/0.158 m/s`; multi-raio não pior. |
| Slope 10° | segura com freio: moveu `0.0001 m`, `vmax=0.0018 m/s`. |
| Pneu (unitário) | 26/26 checks. |
| Legado | `y-vel -16.90` após 4 s, `z=0.689`; `createVehicle(model="legacy")` ok. |

### Decisões e desvios
- **Passo real:** o UPBGE usa `KX_KetsjiEngine::PHYSICS_TIMESTEP = 1/120 s`, não 50 Hz; o teste usa
  `HZ=120` e `dt=1/120`. As fórmulas da referência são baseadas em distância/slip, então continuam válidas.
- **Convenção de eixos:** o eixo passado no Python é a direita da roda; o wrapper entrega sua negação ao
  modelo novo (como o legado espera). Internamente `right = -axle` e `forward = up × right`. Com
  `addWheel(..., axle=[-1,0,0], ...)` o carro aponta para `-Y`; steering positivo vira à esquerda.
- **`worldLinearVelocity` após o passo** ainda carrega o impulso pendente do action (`g·dt ≈ 0.0817 m/s`).
  Os testes medem velocidade por deslocamento.
- **Setters legados:** `setSteeringValue` em radianos; `applyEngineForce`/`applyBraking` em N no pneu
  (torque `F·r`); `setTyreFriction` é coeficiente de grip, não `frictionSlip`; `setSuspensionStiffness`/
  `Damping` são N/m e N·s/m absolutos; compression/rollInfluence/coordinateSystem são ignorados.
- **Escopo M1:** freio simples por roda (sem ABS/share/handbrake completo), direção direta sem Ackermann,
  sem drivetrain/assists. Esses itens ficam para M2–M5.
- **Visual:** a rotação da roda usa `+rotation` sobre o eixo recebido; o frame visual continua
  `(axle, up × axle, up)`, que é destro e representa a roda com 180° de yaw em relação ao forward do carro
  (sem efeito visual em pneu simétrico).

### Artefatos locais
`areatest_tmp/m1/`: `make_m1_scene.py`, `m1_vehicle_test.py`, `m1_vehicle.blend`, `run5.txt`,
`legacy.blend`/`legacy_run3.txt`, `blitz_tire_model_test.exe`, logs de build. Não vão para o remoto.
