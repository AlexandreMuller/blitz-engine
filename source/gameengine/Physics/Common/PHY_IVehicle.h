
/** \file PHY_IVehicle.h
 *  \ingroup phys
 */

#pragma once

// PHY_IVehicle provides a generic interface for (raycast based) vehicles. Mostly targetting 4
// wheel cars and 2 wheel motorbikes.

#include "BlitzVehicleConfig.h"
#include "PHY_DynamicTypes.h"

#include "MT_Quaternion.h"

class PHY_IMotionState;

class PHY_IVehicle {
 public:
  virtual ~PHY_IVehicle(){};

  virtual void AddWheel(PHY_IMotionState *motionState,
                        MT_Vector3 connectionPoint,
                        MT_Vector3 downDirection,
                        MT_Vector3 axleDirection,
                        float suspensionRestLength,
                        float wheelRadius,
                        bool hasSteering) = 0;

  virtual int GetNumWheels() const = 0;

  virtual MT_Vector3 GetWheelPosition(int wheelIndex) const = 0;
  virtual MT_Quaternion GetWheelOrientationQuaternion(int wheelIndex) const = 0;
  virtual float GetWheelRotation(int wheelIndex) const = 0;

  virtual int GetUserConstraintId() const = 0;
  virtual int GetUserConstraintType() const = 0;

  // some basic steering/braking/tuning/balancing (bikes)

  virtual void SetSteeringValue(float steering, int wheelIndex) = 0;

  virtual void ApplyEngineForce(float force, int wheelIndex) = 0;

  virtual void ApplyBraking(float braking, int wheelIndex) = 0;

  virtual void SetWheelFriction(float friction, int wheelIndex) = 0;

  virtual void SetSuspensionStiffness(float suspensionStiffness, int wheelIndex) = 0;

  virtual void SetSuspensionDamping(float suspensionStiffness, int wheelIndex) = 0;

  virtual void SetSuspensionCompression(float suspensionStiffness, int wheelIndex) = 0;

  virtual void SetRollInfluence(float rollInfluence, int wheelIndex) = 0;

  virtual void SetCoordinateSystem(int rightIndex, int upIndex, int forwardIndex) = 0;

  virtual void SetRayCastMask(short mask) = 0;
  virtual short GetRayCastMask() const = 0;

  // ---------------------------------------------------------------------------------------------
  // Extended interface of the "fundamentals" model (BlitzVehicle), see
  // docs/PLANO_VEHICLE_FUNDAMENTALS.md. Defaults are no-ops that return false, which is what the
  // legacy btRaycastVehicle wrapper keeps; callers (KX_VehicleWrapper) turn `false` into a clear
  // Python error.
  // ---------------------------------------------------------------------------------------------

  virtual PHY_VehicleModel GetModel() const
  {
    return PHY_VEHICLE_MODEL_LEGACY;
  }

  virtual bool SetVehicleConfig(const BlitzVehicleConfig & /*config*/)
  {
    return false;
  }

  virtual bool GetVehicleConfig(BlitzVehicleConfig & /*config*/) const
  {
    return false;
  }

  virtual bool SetWheelConfig(int /*wheelIndex*/, const BlitzWheelConfig & /*config*/)
  {
    return false;
  }

  virtual bool GetWheelConfig(int /*wheelIndex*/, BlitzWheelConfig & /*config*/) const
  {
    return false;
  }

  /// Anti-roll bar between two wheels (reference: Anti-roll bar), rate in N/m; 0 removes it.
  virtual bool SetAntiRoll(int /*wheelA*/, int /*wheelB*/, float /*rate*/)
  {
    return false;
  }

  virtual bool SetInput(const BlitzVehicleInput & /*input*/)
  {
    return false;
  }

  virtual bool GetVehicleState(BlitzVehicleState & /*state*/) const
  {
    return false;
  }

  virtual bool GetWheelState(int /*wheelIndex*/, BlitzWheelState & /*state*/) const
  {
    return false;
  }
};
