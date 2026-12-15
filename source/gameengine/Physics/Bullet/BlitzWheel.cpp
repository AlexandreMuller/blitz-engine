/** \file BlitzWheel.cpp
 *  \ingroup physbullet
 */

#include "BlitzWheel.h"

#include <algorithm>
#include <cmath>

#include "BulletCollision/CollisionDispatch/btCollisionWorld.h"
#include "BulletCollision/NarrowPhaseCollision/btRaycastCallback.h"
#include "BulletDynamics/Dynamics/btRigidBody.h"

#include "CcdPhysicsController.h"
#include "PHY_IMotionState.h"

namespace {

/* Reference: "Spring and damper", on tilted ground. */
constexpr float kMinStrutAlignment = 0.25f;
constexpr float kLevelGroundNormal = 0.9986f;
constexpr float kTiltedGroundNormal = 0.985f;
/* Reference: "Weight transfer and wheel load", steep ground. */
constexpr float kSteepGroundNormal = 0.5f;
constexpr float kDefaultWheelWidth = 0.25f;

inline float Sign(float v)
{
  return v > 0.0f ? 1.0f : (v < 0.0f ? -1.0f : 0.0f);
}

inline float Clamp(float v, float lo, float hi)
{
  return std::min(std::max(v, lo), hi);
}

inline float Lerp(float a, float b, float t)
{
  return a + (b - a) * Clamp(t, 0.0f, 1.0f);
}

inline float InverseLerp(float a, float b, float v)
{
  return a == b ? 0.0f : Clamp((v - a) / (b - a), 0.0f, 1.0f);
}

inline float MoveTowards(float current, float target, float maxDelta)
{
  if (std::fabs(target - current) <= maxDelta) {
    return target;  // exactly the target: a stopped wheel has omega == 0 (locked detection)
  }
  return current + Sign(target - current) * maxDelta;
}

/** Ray against the ground only: skips the vehicle's own body, layers outside the mask and
 * objects without contact response (triggers, sensors). */
class BlitzRayCallback : public btCollisionWorld::ClosestRayResultCallback {
 public:
  BlitzRayCallback(const btVector3 &from,
                   const btVector3 &to,
                   const btCollisionObject *exclude,
                   unsigned short mask)
      : btCollisionWorld::ClosestRayResultCallback(from, to), m_exclude(exclude), m_mask(mask)
  {
    /* Same flag as the legacy raycaster, otherwise convex shapes give wild hits. */
    m_flags |= btTriangleRaycastCallback::kF_UseSubSimplexConvexCastRaytest;
  }

  virtual bool needsCollision(btBroadphaseProxy *proxy0) const override
  {
    if (!btCollisionWorld::ClosestRayResultCallback::needsCollision(proxy0)) {
      return false;
    }
    const btCollisionObject *object = (const btCollisionObject *)proxy0->m_clientObject;
    if (object == m_exclude || !object->hasContactResponse()) {
      return false;
    }
    const CcdPhysicsController *ctrl = static_cast<const CcdPhysicsController *>(
        object->getUserPointer());
    if (ctrl && !(ctrl->GetCollisionGroup() & m_mask)) {
      return false;
    }
    return true;
  }

 private:
  const btCollisionObject *m_exclude;
  unsigned short m_mask;
};

inline btVector3 VelocityAtPoint(const btVector3 &linear,
                                 const btVector3 &angular,
                                 const btVector3 &relativePosition)
{
  return linear + angular.cross(relativePosition);
}

}  // namespace

BlitzWheel::BlitzWheel()
{
  SetConfig(BlitzWheelConfig());
}

void BlitzWheel::SetConfig(const BlitzWheelConfig &config)
{
  m_config = config;
  m_config.rayCount = std::min(std::max(m_config.rayCount, 1), BLITZ_VEHICLE_MAX_RAYS);
  m_config.radius = std::max(m_config.radius, 0.001f);
  m_config.mass = std::max(m_config.mass, 0.01f);
  tire.Configure(m_config.tire);
  m_springLength = m_config.suspension.travel;
}

float BlitzWheel::Inertia() const
{
  return 0.5f * m_config.mass * m_config.radius * m_config.radius;
}

float BlitzWheel::SpringRate(const BlitzStepContext &ctx) const
{
  if (m_config.suspension.stiffness > 0.0f) {
    return m_config.suspension.stiffness;
  }
  /* k_start = m/n * 2g / d_travel: the standing car sinks to half its travel. */
  const float travel = std::max(m_config.suspension.travel, 0.01f);
  return (ctx.vehicleMass / float(std::max(ctx.wheelCount, 1))) * 2.0f * ctx.gravity / travel;
}

float BlitzWheel::DamperRate(const BlitzStepContext &ctx) const
{
  if (m_config.suspension.damping > 0.0f) {
    return m_config.suspension.damping;
  }
  return SpringRate(ctx) / 10.0f;  // c_start = k / 10
}

int BlitzWheel::UpdateContact(const BlitzStepContext &ctx)
{
  const btTransform &xf = ctx.body.transform;
  const btMatrix3x3 &basis = xf.getBasis();
  const float travel = m_config.suspension.travel;
  const float radius = m_config.radius;

  const btVector3 mountWS = xf * connectionPoint;
  const btVector3 downWS = (basis * downDirection).normalized();
  const btVector3 axleWS = (basis * axleDirection).normalized();
  m_up = -downWS;

  const float rayLength = travel + radius;
  const int rayCount = m_config.rayCount;
  const float spread = m_config.raySpread > 0.0f ?
                           m_config.raySpread :
                           (m_config.width > 0.0f ? m_config.width : kDefaultWheelWidth);

  float lengthSum = 0.0f;
  float weightSum = 0.0f;
  btVector3 pointSum(0, 0, 0);
  btVector3 normalSum(0, 0, 0);
  float deepest = -1.0f;
  btRigidBody *deepestBody = nullptr;
  int hits = 0;

  for (int i = 0; i < rayCount; i++) {
    const float offset = rayCount > 1 ? (float(i) / float(rayCount - 1) - 0.5f) * spread : 0.0f;
    const btVector3 from = mountWS + axleWS * btScalar(offset);
    const btVector3 to = from + downWS * btScalar(rayLength);

    BlitzRayCallback callback(from, to, ctx.chassis, ctx.rayMask);
    ctx.world->rayTest(from, to, callback);

    if (callback.hasHit()) {
      const float distance = float(callback.m_closestHitFraction) * rayLength;
      /* A hit at distance d puts the wheel centre d - r below the mount. */
      const float spring = Clamp(distance - radius, 0.0f, travel);
      const float compression = travel - spring;
      const float weight = compression + 1e-4f;

      lengthSum += spring;
      weightSum += weight;
      pointSum += callback.m_hitPointWorld * btScalar(weight);
      normalSum += callback.m_hitNormalWorld.normalized() * btScalar(weight);
      if (compression > deepest) {
        deepest = compression;
        deepestBody = btRigidBody::upcast(const_cast<btCollisionObject *>(callback.m_collisionObject));
      }
      hits++;
    }
    else {
      lengthSum += travel;  // a ray without a hit hangs fully extended: smooth over kerb edges
    }
  }

  raysHit = hits;
  isGrounded = hits > 0;
  if (!isGrounded) {
    /* In the air: hangs fully extended and pushes nothing. */
    m_springLength = travel;
    suspensionForce = 0.0f;
    groundVelocity = btVector3(0, 0, 0);
    forwardSpeed = 0.0f;
    sideSpeed = 0.0f;
    m_groundBody = nullptr;
    contactPoint = mountWS + downWS * btScalar(travel + radius);
    contactNormal = -downWS;
    return rayCount;
  }

  m_springLength = lengthSum / float(rayCount);
  contactPoint = pointSum / btScalar(weightSum);
  contactNormal = normalSum.length2() > 1e-12 ? normalSum.normalized() : -downWS;
  m_groundBody = deepestBody;

  const btRigidBody *ground = m_groundBody;
  groundVelocity = (ground && !ground->isStaticObject()) ?
                       VelocityAtPoint(ground->getLinearVelocity(),
                                       ground->getAngularVelocity(),
                                       contactPoint - ground->getCenterOfMassPosition()) :
                       btVector3(0, 0, 0);

  /* Everything the tire and the damper see is relative to the ground. */
  const btVector3 bodyVelocity = VelocityAtPoint(
      ctx.body.linearVelocity, ctx.body.angularVelocity, contactPoint - ctx.body.centerOfMass);
  const btVector3 relativeVelocity = bodyVelocity - groundVelocity;

  /* ---- spring and damper: F = max(0, k x + c xdot) --------------------------------------- */
  float compressionSpeed = -float(relativeVelocity.dot(m_up));
  const float normalUp = float(contactNormal.dot(ctx.worldUp));
  if (normalUp < kLevelGroundNormal) {
    /* Off level ground: the exact speed at which the ray to the ground shortens. */
    const float exact = -float(relativeVelocity.dot(contactNormal)) /
                        std::max(float(m_up.dot(contactNormal)), kMinStrutAlignment);
    compressionSpeed = Lerp(
        exact, compressionSpeed, InverseLerp(kTiltedGroundNormal, kLevelGroundNormal, normalUp));
  }
  const float compression = travel - m_springLength;
  const float spring = SpringRate(ctx) * compression + DamperRate(ctx) * compressionSpeed;
  suspensionForce = std::max(0.0f, spring);

  /* ---- wheel frame, laid flat into the ground plane --------------------------------------- */
  /* The wheel's right is the axle the script passed to addWheel (the wrapper hands us its negation,
   * as the legacy model expects), so forward = up x right: Blender cars face -Y with axle (-1,0,0). */
  const btVector3 steeredRight = (-axleWS).rotate(m_up, btScalar(steer));
  const btVector3 heading = m_up.cross(steeredRight);
  btVector3 flat = heading - contactNormal * heading.dot(contactNormal);
  if (flat.length2() < 1e-12) {
    flat = heading;
  }
  m_forward = flat.normalized();
  m_right = m_forward.cross(contactNormal);
  forwardSpeed = float(relativeVelocity.dot(m_forward));
  sideSpeed = float(relativeVelocity.dot(m_right));

  /* ---- upright part of the strut force, along the ground normal --------------------------- */
  float upright = float(m_up.dot(ctx.worldUp));
  if (normalUp < kSteepGroundNormal) {
    upright = Lerp(float(m_up.dot(contactNormal)), upright, std::max(normalUp, 0.0f) / kSteepGroundNormal);
  }
  m_uprightPart = std::max(upright, 0.0f);

  return rayCount;
}

void BlitzWheel::AddSuspensionForce(float force)
{
  suspensionForce = std::max(0.0f, suspensionForce + force);
}

void BlitzWheel::Simulate(const BlitzStepContext &ctx, float drive, float brake)
{
  const float dt = ctx.dt;
  const float radius = m_config.radius;
  const float wheelInertia = Inertia();
  driveTorque = drive;
  brakeTorque = brake;

  if (isGrounded) {
    /* ---- applyTireForce ----------------------------------------------------------------- */
    load = suspensionForce;
    const float normalForce = suspensionForce * m_uprightPart;

    BlitzTireModel::Input in;
    in.forwardSpeed = forwardSpeed;
    in.sideSpeed = sideSpeed;
    in.angularVelocity = angularVelocity;
    in.radius = radius;
    in.load = load;
    in.driveTorque = driveTorque;
    in.brakeTorque = brakeTorque;
    in.inertia = wheelInertia;  // + driveline inertia while spinning (M4)
    in.dt = dt;
    in.hasOwnSpin = hasOwnSpin;
    in.driven = driven;
    tire.Update(in);

    const float longitudinalForce = tire.longitudinalGrip * load;
    const float rolling = tire.RollingResistanceForce(forwardSpeed, load);
    const btVector3 force = contactNormal * btScalar(normalForce) +
                            m_forward * btScalar(longitudinalForce + rolling) +
                            m_right * btScalar(tire.lateralGrip * load);

    /* Impulse, not force: the action runs after the solver and clearForces() would drop it. */
    const btVector3 impulse = force * btScalar(dt);
    ctx.chassis->applyImpulse(impulse, contactPoint - ctx.body.centerOfMass);
    if (m_groundBody && !m_groundBody->isStaticOrKinematicObject()) {
      m_groundBody->activate();
      m_groundBody->applyImpulse(-impulse, contactPoint - m_groundBody->getCenterOfMassPosition());
    }
  }
  else {
    load = 0.0f;
    tire.Reset();  // no load, no force, no slip
  }

  /* ---- wheel spin (reference: "The whole wheel step") ------------------------------------ */
  const float inertia = wheelInertia;  // + drivelineInertia (M4)
  if (isGrounded && !tire.isSpinning) {
    /* Rolls with the ground; only this step's drive torque turns it faster. */
    angularVelocity = forwardSpeed / radius + (driveTorque / wheelInertia) * dt;
  }
  else {
    /* Own spin, from where it was last seen turning. */
    float spin = hasOwnSpin ? angularVelocity : shownAngularVelocity;
    spin += ((driveTorque - tire.longitudinalGrip * load * radius) / inertia) * dt;
    angularVelocity = isGrounded ? MoveTowards(spin, forwardSpeed / radius, 0.0f) :
                                   MoveTowards(spin, 0.0f, (BLITZ_AIRBORNE_DRAG_TORQUE / inertia) * dt);
  }

  hasOwnSpin = !isGrounded || tire.isSpinning;

  /* Brake last: it can stop the wheel but never spin it backwards. */
  angularVelocity = MoveTowards(
      angularVelocity, 0.0f, (brakeTorque / (hasOwnSpin ? inertia : wheelInertia)) * dt);

  /* On screen a rolling wheel turns with the slip it shows, not with one step's drive torque. */
  shownAngularVelocity = tire.isRolling ?
                             (forwardSpeed + tire.slipRatio * std::fabs(forwardSpeed)) / radius :
                             angularVelocity;
}

void BlitzWheel::AdvanceVisualRotation(float dt)
{
  rotation += shownAngularVelocity * dt;
  /* Keep the angle small so float precision does not degrade over long drives. */
  const float twoPi = 6.28318530718f;
  if (rotation > twoPi || rotation < -twoPi) {
    rotation = std::fmod(rotation, twoPi);
  }
}

btTransform BlitzWheel::VisualTransform(const btTransform &chassis) const
{
  const btMatrix3x3 &basis = chassis.getBasis();
  const btVector3 downWS = (basis * downDirection).normalized();
  const btVector3 upWS = -downWS;
  const btVector3 axleWS = (basis * axleDirection).normalized();
  const btVector3 fwdWS = upWS.cross(axleWS).normalized();

  /* Right-handed wheel mesh frame: x = received axle, y = up x received axle, z = up.
   * With right = -axle this is 180 degrees about up from the car's forward; symmetric tires are
   * unaffected and legacy wheel meshes keep their orientation. */
  const btMatrix3x3 frame(axleWS.x(), fwdWS.x(), upWS.x(),
                          axleWS.y(), fwdWS.y(), upWS.y(),
                          axleWS.z(), fwdWS.z(), upWS.z());
  const btMatrix3x3 steeringMat(btQuaternion(upWS, btScalar(steer)));
  /* Rolling forward (forward = up x right, right = -axle) turns the wheel by +rotation about the
   * received axle. */
  const btMatrix3x3 rotatingMat(btQuaternion(axleWS, btScalar(rotation)));

  const btVector3 origin = chassis * connectionPoint + downWS * btScalar(m_springLength);
  return btTransform(steeringMat * rotatingMat * frame, origin);
}

void BlitzWheel::FillState(BlitzWheelState &state) const
{
  state.grounded = isGrounded;
  state.locked = tire.isLocked;
  state.absActive = false;  // M3
  state.tireState = isGrounded ? int(tire.State()) : int(BLITZ_TIRE_AIRBORNE);
  state.load = load;
  state.slipRatio = tire.slipRatio;
  state.slipAngle = tire.slipAngle;
  state.spin = angularVelocity;
  state.suspensionLength = m_springLength;
  state.compression = Compression();
  for (int i = 0; i < 3; i++) {
    state.contactPoint[i] = float(contactPoint[i]);
    state.contactNormal[i] = float(contactNormal[i]);
  }
  state.driveTorque = driveTorque;
  state.brakeTorque = brakeTorque;
  state.raysHit = raysHit;
}
