/** \file BlitzWheel.h
 *  \ingroup physbullet
 *
 * One wheel of the "fundamentals" vehicle: multi-ray contact, spring and damper, the wheel spin
 * state and the tire force on the body.
 *
 * Reference (https://vehicle-fundamentals.prototypeeverything.com/llms-full.txt):
 *   "Raycast and wheel contact", "Spring and damper", "Anti-roll bar",
 *   "Weight transfer and wheel load", "Tire force", "Wheel spin and inertia".
 *
 * Forces are applied as impulses (F * dt): see the step order note in BlitzVehicle.h.
 */

#pragma once

#include "BlitzTireModel.h"
#include "BlitzVehicleConfig.h"

#include "LinearMath/btTransform.h"
#include "LinearMath/btVector3.h"

class btCollisionWorld;
class btRigidBody;
class PHY_IMotionState;

/// The body, read once at the start of the step (reference: "Fixed time step", one snapshot).
struct BlitzBodySnapshot {
  btTransform transform;
  btVector3 linearVelocity;
  btVector3 angularVelocity;
  btVector3 centerOfMass;  // world
};

/// Vehicle-wide values a wheel needs in one step.
struct BlitzStepContext {
  btCollisionWorld *world = nullptr;
  btRigidBody *chassis = nullptr;
  BlitzBodySnapshot body;
  btVector3 worldUp = btVector3(0, 0, 1);
  unsigned short rayMask = 0xFFFF;
  float dt = BLITZ_VEHICLE_FIXED_DT;
  float vehicleMass = 0.0f;   // kg
  float gravity = 9.81f;      // m/s^2
  int wheelCount = 4;
};

class BlitzWheel {
 public:
  BlitzWheel();

  void SetConfig(const BlitzWheelConfig &config);
  const BlitzWheelConfig &Config() const
  {
    return m_config;
  }

  float Radius() const
  {
    return m_config.radius;
  }
  /// I = 1/2 m r^2 (reference: "Wheel spin and inertia").
  float Inertia() const;

  /// Effective spring and damper rates ("auto" when the config says 0).
  float SpringRate(const BlitzStepContext &ctx) const;
  float DamperRate(const BlitzStepContext &ctx) const;
  float Travel() const
  {
    return m_config.suspension.travel;
  }

  /// Rays, spring length, spring and damper. Returns the number of rays cast.
  int UpdateContact(const BlitzStepContext &ctx);

  /// Anti-roll bar: adds (or removes) force to the suspension, never below zero.
  void AddSuspensionForce(float force);
  float Compression() const
  {
    return m_config.suspension.travel - m_springLength;
  }

  /// The tire force on the body and the wheel spin (reference: "Tire force", "Wheel spin").
  void Simulate(const BlitzStepContext &ctx, float driveTorque, float brakeTorque);

  /// Visual wheel transform from the current chassis transform (rest pose when airborne).
  btTransform VisualTransform(const btTransform &chassis) const;
  void AdvanceVisualRotation(float dt);
  void FillState(BlitzWheelState &state) const;

  // Mount, in chassis local space.
  btVector3 connectionPoint = btVector3(0, 0, 0);
  btVector3 downDirection = btVector3(0, 0, -1);
  btVector3 axleDirection = btVector3(1, 0, 0);
  PHY_IMotionState *motionState = nullptr;

  // Inputs
  float steer = 0.0f;        // rad, positive turns left (same as the legacy model)
  float engineForce = 0.0f;  // N at the tire; becomes drive torque F * r
  float brakeForce = 0.0f;   // N at the tire; becomes brake torque F * r
  bool driven = false;       // has received drive (stands in for driveShare > 0 until M4)

  // State
  bool isGrounded = false;
  btVector3 contactPoint = btVector3(0, 0, 0);
  btVector3 contactNormal = btVector3(0, 0, 1);
  btVector3 groundVelocity = btVector3(0, 0, 0);
  float forwardSpeed = 0.0f;
  float sideSpeed = 0.0f;
  float suspensionForce = 0.0f;
  float load = 0.0f;
  float angularVelocity = 0.0f;
  float shownAngularVelocity = 0.0f;
  float rotation = 0.0f;  // visual spin angle, rad
  bool hasOwnSpin = false;
  float driveTorque = 0.0f;
  float brakeTorque = 0.0f;
  int raysHit = 0;

  BlitzTireModel tire;

 private:
  BlitzWheelConfig m_config;
  float m_springLength = 0.0f;
  btVector3 m_up = btVector3(0, 0, 1);        // strut up axis, world
  btVector3 m_forward = btVector3(0, -1, 0);  // in the ground plane
  btVector3 m_right = btVector3(-1, 0, 0);
  float m_uprightPart = 1.0f;
  btRigidBody *m_groundBody = nullptr;
};
