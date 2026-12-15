/** \file BlitzVehicle.h
 *  \ingroup physbullet
 *
 * BlitzVehicle: "fundamentals" vehicle solver, registered in the Bullet world as a
 * btActionInterface. Reference: https://vehicle-fundamentals.prototypeeverything.com/llms-full.txt
 * and docs/PLANO_VEHICLE_FUNDAMENTALS.md.
 *
 * M1 state: contact (multi-ray) -> spring/damper/anti-roll -> tire -> simple brake -> air drag,
 * driven per wheel (applyEngineForce / applyBraking / setSteeringValue) and by `setInput(brake)`.
 * Steering geometry (M2), brake shares/ABS/handbrake (M3), drivetrain (M4) and assists (M5) are
 * not part of this phase.
 *
 * Step order finding (M0 gate, extern/bullet2 btDiscreteDynamicsWorld.cpp):
 *   predictUnconstraintMotion -> collision -> solveConstraints -> integrateTransforms
 *   -> updateActions -> (end of stepSimulation) clearForces
 * Actions run AFTER the solver and clearForces() wipes the force accumulators at the end of
 * stepSimulation, so applyForce() inside updateAction() is lost. BlitzVehicle therefore applies
 * F*dt as impulses (btRigidBody::applyImpulse), exactly as btRaycastVehicle does.
 *
 * Frames: every direction is derived from the wheel vectors given to addWheel (down, axle), so
 * the solver works in the chassis' own frame, whatever the Blender axes are. addWheel receives the
 * legacy-negated axle, so the script's axle is the wheel's right: forward = up x right (a Blender
 * car facing -Y passes axle (-1,0,0), down (0,0,-1)). Positive steering turns left (right-hand
 * rule about up), as in the legacy model.
 */

#pragma once

#include <vector>

#include "BulletDynamics/Dynamics/btActionInterface.h"
#include "LinearMath/btTransform.h"
#include "LinearMath/btVector3.h"

#include "BlitzWheel.h"
#include "PHY_IVehicle.h"

class btRigidBody;
class btIDebugDraw;
class btCollisionWorld;
class PHY_IMotionState;
class PHY_IPhysicsController;

class BlitzVehicle : public PHY_IVehicle, public btActionInterface {
 public:
  BlitzVehicle(btRigidBody *chassisBody, PHY_IPhysicsController *chassis, int constraintId);
  virtual ~BlitzVehicle();

  PHY_IPhysicsController *GetChassis() const
  {
    return m_chassis;
  }

  /// Places the wheel game objects from the chassis' current transform. Called after each step.
  void SyncWheels();

  /// Number of fixed steps the world ran this action.
  int GetStepCount() const
  {
    return m_stepCount;
  }

  // btActionInterface
  virtual void updateAction(btCollisionWorld *collisionWorld, btScalar deltaTimeStep) override;
  virtual void debugDraw(btIDebugDraw *debugDrawer) override;

  // PHY_IVehicle: wheels and legacy setters (mapped onto the new model, see BlitzVehicle.cpp)
  virtual void AddWheel(PHY_IMotionState *motionState,
                        MT_Vector3 connectionPoint,
                        MT_Vector3 downDirection,
                        MT_Vector3 axleDirection,
                        float suspensionRestLength,
                        float wheelRadius,
                        bool hasSteering) override;
  virtual int GetNumWheels() const override;
  virtual MT_Vector3 GetWheelPosition(int wheelIndex) const override;
  virtual MT_Quaternion GetWheelOrientationQuaternion(int wheelIndex) const override;
  virtual float GetWheelRotation(int wheelIndex) const override;
  virtual int GetUserConstraintId() const override;
  virtual int GetUserConstraintType() const override;
  virtual void SetSteeringValue(float steering, int wheelIndex) override;
  virtual void ApplyEngineForce(float force, int wheelIndex) override;
  virtual void ApplyBraking(float braking, int wheelIndex) override;
  virtual void SetWheelFriction(float friction, int wheelIndex) override;
  virtual void SetSuspensionStiffness(float suspensionStiffness, int wheelIndex) override;
  virtual void SetSuspensionDamping(float suspensionDamping, int wheelIndex) override;
  virtual void SetSuspensionCompression(float suspensionCompression, int wheelIndex) override;
  virtual void SetRollInfluence(float rollInfluence, int wheelIndex) override;
  virtual void SetCoordinateSystem(int rightIndex, int upIndex, int forwardIndex) override;
  virtual void SetRayCastMask(short mask) override;
  virtual short GetRayCastMask() const override;

  // PHY_IVehicle: extended interface of the fundamentals model
  virtual PHY_VehicleModel GetModel() const override;
  virtual bool SetVehicleConfig(const BlitzVehicleConfig &config) override;
  virtual bool GetVehicleConfig(BlitzVehicleConfig &config) const override;
  virtual bool SetWheelConfig(int wheelIndex, const BlitzWheelConfig &config) override;
  virtual bool GetWheelConfig(int wheelIndex, BlitzWheelConfig &config) const override;
  virtual bool SetAntiRoll(int wheelA, int wheelB, float rate) override;
  virtual bool SetInput(const BlitzVehicleInput &input) override;
  virtual bool GetVehicleState(BlitzVehicleState &state) const override;
  virtual bool GetWheelState(int wheelIndex, BlitzWheelState &state) const override;

 private:
  struct AntiRoll {
    int a, b;
    float rate;  // N/m
  };

  bool ValidWheel(int wheelIndex) const
  {
    return wheelIndex >= 0 && wheelIndex < (int)m_wheels.size();
  }

  void UpdateSpeed(const BlitzBodySnapshot &body);

  btRigidBody *m_chassisBody;
  PHY_IPhysicsController *m_chassis;
  int m_constraintId;
  short m_rayMask;
  int m_stepCount;

  std::vector<BlitzWheel> m_wheels;
  std::vector<AntiRoll> m_antiRolls;
  BlitzVehicleConfig m_config;
  BlitzVehicleInput m_input;
  BlitzVehicleState m_state;

  /// Average of the wheels' (up x right) in chassis space: the vehicle's forward axis.
  btVector3 m_localForward = btVector3(0, -1, 0);
  btVector3 m_localUp = btVector3(0, 0, 1);
  /// Ground velocity of the previous step (average of the grounded wheels).
  btVector3 m_groundVelocity = btVector3(0, 0, 0);
};
