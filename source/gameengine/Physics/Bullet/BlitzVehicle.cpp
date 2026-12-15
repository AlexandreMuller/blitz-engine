/** \file BlitzVehicle.cpp
 *  \ingroup physbullet
 *
 * M1 of the "fundamentals" vehicle solver. See BlitzVehicle.h.
 */

#include "BlitzVehicle.h"

#include <algorithm>
#include <cmath>

#include "BulletCollision/CollisionDispatch/btCollisionWorld.h"
#include "BulletDynamics/Dynamics/btRigidBody.h"

#include "CcdMathUtils.h"
#include "DNA_object_types.h"
#include "PHY_IMotionState.h"

namespace {
constexpr float kRadToDeg = 57.29577951f;
}

BlitzVehicle::BlitzVehicle(btRigidBody *chassisBody,
                           PHY_IPhysicsController *chassis,
                           int constraintId)
    : m_chassisBody(chassisBody),
      m_chassis(chassis),
      m_constraintId(constraintId),
      m_rayMask((1 << OB_MAX_COL_MASKS) - 1),
      m_stepCount(0)
{
}

BlitzVehicle::~BlitzVehicle()
{
  for (BlitzWheel &wheel : m_wheels) {
    delete wheel.motionState;
  }
}

/* -------------------------------------------------------------------------------------------- */
/* The step (reference: "The physics step in order", reduced to the M1 parts)                   */

void BlitzVehicle::updateAction(btCollisionWorld *collisionWorld, btScalar deltaTimeStep)
{
  m_stepCount++;
  m_state.stepCount = m_stepCount;
  const float dt = float(deltaTimeStep);
  m_state.lastDt = dt;
  if (m_wheels.empty() || dt <= 0.0f || !collisionWorld) {
    return;
  }

  /* A sleeping chassis stays asleep until the driver asks for something. */
  bool wantsActive = m_input.brake > 0.0f || m_input.throttle != 0.0f;
  for (const BlitzWheel &wheel : m_wheels) {
    wantsActive |= wheel.engineForce != 0.0f || wheel.brakeForce != 0.0f || wheel.steer != 0.0f;
  }
  if (!m_chassisBody->isActive()) {
    if (!wantsActive) {
      return;
    }
    m_chassisBody->activate(true);
  }

  /* 1. One snapshot of the body: forces added below act only after this step. */
  BlitzStepContext ctx;
  ctx.world = collisionWorld;
  ctx.chassis = m_chassisBody;
  ctx.body.transform = m_chassisBody->getWorldTransform();
  ctx.body.linearVelocity = m_chassisBody->getLinearVelocity();
  ctx.body.angularVelocity = m_chassisBody->getAngularVelocity();
  ctx.body.centerOfMass = m_chassisBody->getCenterOfMassPosition();
  ctx.rayMask = (unsigned short)m_rayMask;
  ctx.dt = dt;
  ctx.wheelCount = int(m_wheels.size());
  ctx.vehicleMass = m_chassisBody->getInvMass() > 0.0 ? float(1.0 / m_chassisBody->getInvMass()) :
                                                        0.0f;

  const btVector3 gravity = m_chassisBody->getGravity();
  ctx.gravity = gravity.length() > 1e-6 ? float(gravity.length()) : 9.81f;
  ctx.worldUp = gravity.length() > 1e-6 ?
                    btVector3(-gravity / gravity.length()) :
                    btVector3(ctx.body.transform.getBasis() * m_localUp).normalized();

  /* 4. Wheel contacts: ray(s), spring, damper (reference: Raycast, Spring and damper). */
  int raycasts = 0;
  int grounded = 0;
  for (BlitzWheel &wheel : m_wheels) {
    raycasts += wheel.UpdateContact(ctx);
  }

  /* Anti-roll bar, right after both wheels' contacts. */
  for (const AntiRoll &bar : m_antiRolls) {
    BlitzWheel &left = m_wheels[bar.a];
    BlitzWheel &right = m_wheels[bar.b];
    const float force = (left.Compression() - right.Compression()) * bar.rate;
    if (left.isGrounded) {
      left.AddSuspensionForce(force);
    }
    if (right.isGrounded) {
      right.AddSuspensionForce(-force);
    }
  }

  /* 8. Every wheel: tire force, wheel spin, brake last. Drive and brake are per wheel in M1:
   * force at the tire (N) times the radius is the torque; the pedal brakes every wheel. */
  const float pedalBrake = m_config.maxBrakeTorque * std::min(std::max(m_input.brake, 0.0f), 1.0f);
  for (BlitzWheel &wheel : m_wheels) {
    const float radius = wheel.Radius();
    const float drive = wheel.engineForce * radius;
    const float brake = std::max(std::fabs(wheel.brakeForce) * radius, pedalBrake);
    wheel.Simulate(ctx, drive, brake);
    wheel.AdvanceVisualRotation(dt);
    grounded += wheel.isGrounded ? 1 : 0;
  }

  /* 9. Air drag on the body at the centre of mass: F = -1/2 rho CdA |v| v. */
  if (m_config.dragArea > 0.0f) {
    const btVector3 &v = ctx.body.linearVelocity;
    const btVector3 drag = v * btScalar(-0.5f * BLITZ_AIR_DENSITY * m_config.dragArea *
                                        float(v.length()));
    m_chassisBody->applyCentralImpulse(drag * btScalar(dt));
  }

  /* 10. Remember the ground velocity and the speed over it. */
  UpdateSpeed(ctx.body);
  m_state.groundedWheels = grounded;
  m_state.raycastsLastStep = raycasts;
}

void BlitzVehicle::UpdateSpeed(const BlitzBodySnapshot &body)
{
  btVector3 sum(0, 0, 0);
  int grounded = 0;
  for (const BlitzWheel &wheel : m_wheels) {
    if (wheel.isGrounded) {
      sum += wheel.groundVelocity;
      grounded++;
    }
  }
  m_groundVelocity = grounded > 0 ? btVector3(sum / btScalar(grounded)) : btVector3(0, 0, 0);

  const btMatrix3x3 &basis = body.transform.getBasis();
  const btVector3 forward = (basis * m_localForward).normalized();
  const btVector3 up = (basis * m_localUp).normalized();
  const btVector3 right = forward.cross(up);
  const btVector3 relative = body.linearVelocity - m_groundVelocity;
  const float vf = float(relative.dot(forward));
  const float vr = float(relative.dot(right));
  m_state.speed = vf;
  m_state.slideAngleDeg = std::atan2(std::fabs(vr), std::fabs(vf)) * kRadToDeg;
}

void BlitzVehicle::debugDraw(btIDebugDraw * /*debugDrawer*/)
{
}

/* -------------------------------------------------------------------------------------------- */
/* Visuals                                                                                      */

void BlitzVehicle::SyncWheels()
{
  const btTransform &chassis = m_chassisBody->getWorldTransform();
  for (const BlitzWheel &wheel : m_wheels) {
    if (!wheel.motionState) {
      continue;
    }
    const btTransform trans = wheel.VisualTransform(chassis);
    wheel.motionState->SetWorldOrientation(ToMoto(trans.getBasis()));
    wheel.motionState->SetWorldPosition(ToMoto(trans.getOrigin()));
  }
}

/* -------------------------------------------------------------------------------------------- */
/* PHY_IVehicle                                                                                 */

void BlitzVehicle::AddWheel(PHY_IMotionState *motionState,
                            MT_Vector3 connectionPoint,
                            MT_Vector3 downDirection,
                            MT_Vector3 axleDirection,
                            float suspensionRestLength,
                            float wheelRadius,
                            bool hasSteering)
{
  if (m_wheels.size() >= size_t(BLITZ_VEHICLE_MAX_WHEELS)) {
    /* The interface has no error channel; the motion state is ours, do not leak it. */
    delete motionState;
    return;
  }

  BlitzWheel wheel;
  wheel.motionState = motionState;
  wheel.connectionPoint = ToBullet(connectionPoint);
  wheel.downDirection = ToBullet(downDirection.normalized());
  wheel.axleDirection = ToBullet(axleDirection.normalized());

  BlitzWheelConfig config;
  config.radius = wheelRadius;
  config.hasSteering = hasSteering;
  /* The legacy "suspension rest length" becomes the travel: the length of the fully extended
   * spring, from the mount down to the wheel centre (reference: "Raycast and wheel contact"). */
  config.suspension.travel = suspensionRestLength;
  wheel.SetConfig(config);
  m_wheels.push_back(wheel);

  /* Forward axis of the vehicle: average of the wheels' up x right, in chassis space. */
  btVector3 forward(0, 0, 0), up(0, 0, 0);
  for (const BlitzWheel &w : m_wheels) {
    const btVector3 wheelUp = (-w.downDirection).normalized();
    forward += wheelUp.cross(-w.axleDirection);  // up x right; right = -axle (see BlitzWheel.cpp)
    up += wheelUp;
  }
  if (forward.length2() > 1e-12) {
    m_localForward = forward.normalized();
  }
  if (up.length2() > 1e-12) {
    m_localUp = up.normalized();
  }
}

int BlitzVehicle::GetNumWheels() const
{
  return int(m_wheels.size());
}

MT_Vector3 BlitzVehicle::GetWheelPosition(int wheelIndex) const
{
  if (!ValidWheel(wheelIndex)) {
    return MT_Vector3(0.0f, 0.0f, 0.0f);
  }
  return ToMoto(m_wheels[wheelIndex].VisualTransform(m_chassisBody->getWorldTransform()).getOrigin());
}

MT_Quaternion BlitzVehicle::GetWheelOrientationQuaternion(int wheelIndex) const
{
  if (!ValidWheel(wheelIndex)) {
    return MT_Quaternion(0.0f, 0.0f, 0.0f, 0.0f);
  }
  return ToMoto(
      m_wheels[wheelIndex].VisualTransform(m_chassisBody->getWorldTransform()).getRotation());
}

float BlitzVehicle::GetWheelRotation(int wheelIndex) const
{
  return ValidWheel(wheelIndex) ? m_wheels[wheelIndex].rotation : 0.0f;
}

int BlitzVehicle::GetUserConstraintId() const
{
  return m_constraintId;
}

int BlitzVehicle::GetUserConstraintType() const
{
  return PHY_VEHICLE_CONSTRAINT;
}

/* Legacy setters. Semantics in the fundamentals model:
 *  - setSteeringValue(rad): steer angle of the wheel, radians, positive turns left (unchanged).
 *  - applyEngineForce(N): force at the tire, forward when positive; the torque is F * r.
 *  - applyBraking(N): braking force at the tire (>= 0); the torque is F * r.
 *  - setTyreFriction(mu): peak longitudinal grip; lateral = 1.05 * mu. NOT the Bullet frictionSlip
 *    (default 10.5): scripts must pass a friction coefficient (about 1.0 for a road tire).
 *  - setSuspensionStiffness(N/m) / setSuspensionDamping(N*s/m): absolute rates, NOT mass
 *    normalised as in Bullet. 0 = auto (reference: "Starting values").
 *  - setSuspensionCompression, setRollInfluence, setCoordinateSystem: accepted and ignored. The
 *    rigid body rolls by itself; there is a single damper rate; directions come from the wheels. */

void BlitzVehicle::SetSteeringValue(float steering, int wheelIndex)
{
  if (ValidWheel(wheelIndex)) {
    m_wheels[wheelIndex].steer = steering;
  }
}

void BlitzVehicle::ApplyEngineForce(float force, int wheelIndex)
{
  if (ValidWheel(wheelIndex)) {
    BlitzWheel &wheel = m_wheels[wheelIndex];
    wheel.engineForce = force;
    wheel.driven |= force != 0.0f;
  }
}

void BlitzVehicle::ApplyBraking(float braking, int wheelIndex)
{
  if (ValidWheel(wheelIndex)) {
    m_wheels[wheelIndex].brakeForce = braking;
  }
}

void BlitzVehicle::SetWheelFriction(float friction, int wheelIndex)
{
  if (ValidWheel(wheelIndex)) {
    BlitzWheelConfig config = m_wheels[wheelIndex].Config();
    BlitzTireScaleGrip(config.tire, friction, friction * 1.05f);
    m_wheels[wheelIndex].SetConfig(config);
  }
}

void BlitzVehicle::SetSuspensionStiffness(float suspensionStiffness, int wheelIndex)
{
  if (ValidWheel(wheelIndex)) {
    BlitzWheelConfig config = m_wheels[wheelIndex].Config();
    config.suspension.stiffness = suspensionStiffness;
    m_wheels[wheelIndex].SetConfig(config);
  }
}

void BlitzVehicle::SetSuspensionDamping(float suspensionDamping, int wheelIndex)
{
  if (ValidWheel(wheelIndex)) {
    BlitzWheelConfig config = m_wheels[wheelIndex].Config();
    config.suspension.damping = suspensionDamping;
    m_wheels[wheelIndex].SetConfig(config);
  }
}

void BlitzVehicle::SetSuspensionCompression(float /*suspensionCompression*/, int /*wheelIndex*/)
{
}

void BlitzVehicle::SetRollInfluence(float /*rollInfluence*/, int /*wheelIndex*/)
{
}

void BlitzVehicle::SetCoordinateSystem(int /*rightIndex*/, int /*upIndex*/, int /*forwardIndex*/)
{
}

void BlitzVehicle::SetRayCastMask(short mask)
{
  m_rayMask = mask;
}

short BlitzVehicle::GetRayCastMask() const
{
  return m_rayMask;
}

/* -------------------------------------------------------------------------------------------- */
/* Extended interface                                                                           */

PHY_VehicleModel BlitzVehicle::GetModel() const
{
  return PHY_VEHICLE_MODEL_FUNDAMENTALS;
}

bool BlitzVehicle::SetVehicleConfig(const BlitzVehicleConfig &config)
{
  m_config = config;
  return true;
}

bool BlitzVehicle::GetVehicleConfig(BlitzVehicleConfig &config) const
{
  config = m_config;
  return true;
}

bool BlitzVehicle::SetWheelConfig(int wheelIndex, const BlitzWheelConfig &config)
{
  if (!ValidWheel(wheelIndex)) {
    return false;
  }
  m_wheels[wheelIndex].SetConfig(config);
  return true;
}

bool BlitzVehicle::GetWheelConfig(int wheelIndex, BlitzWheelConfig &config) const
{
  if (!ValidWheel(wheelIndex)) {
    return false;
  }
  config = m_wheels[wheelIndex].Config();
  return true;
}

bool BlitzVehicle::SetAntiRoll(int wheelA, int wheelB, float rate)
{
  if (!ValidWheel(wheelA) || !ValidWheel(wheelB) || wheelA == wheelB) {
    return false;
  }
  for (size_t i = 0; i < m_antiRolls.size(); i++) {
    AntiRoll &bar = m_antiRolls[i];
    if ((bar.a == wheelA && bar.b == wheelB) || (bar.a == wheelB && bar.b == wheelA)) {
      if (rate > 0.0f) {
        /* Keep the orientation of the pair: the rate acts on (a - b). */
        bar.a = wheelA;
        bar.b = wheelB;
        bar.rate = rate;
      }
      else {
        m_antiRolls.erase(m_antiRolls.begin() + i);
      }
      return true;
    }
  }
  if (rate > 0.0f) {
    m_antiRolls.push_back({wheelA, wheelB, rate});
  }
  return true;
}

bool BlitzVehicle::SetInput(const BlitzVehicleInput &input)
{
  m_input = input;
  return true;
}

bool BlitzVehicle::GetVehicleState(BlitzVehicleState &state) const
{
  state = m_state;
  return true;
}

bool BlitzVehicle::GetWheelState(int wheelIndex, BlitzWheelState &state) const
{
  if (!ValidWheel(wheelIndex)) {
    return false;
  }
  m_wheels[wheelIndex].FillState(state);
  return true;
}
