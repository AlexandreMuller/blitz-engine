/** \file BlitzTireModel.h
 *  \ingroup physbullet
 *
 * Tire of the "fundamentals" vehicle model: grip curves, the four tire states, combined slip,
 * relaxation, the torque limit, the friction circle and the slip read-back.
 *
 * Reference (https://vehicle-fundamentals.prototypeeverything.com/llms-full.txt):
 *   "Tire grip curves", "Combined slip and friction circle", "Tire force",
 *   "Parked car jitter and sliding on slopes", "Wheel spin and inertia", "Slip ratio", "Slip angle".
 *
 * No Bullet dependency: pure float math, so it can be unit tested standalone.
 */

#pragma once

#include <array>

#include "BlitzVehicleConfig.h"

/// Cubic Hermite curve, the same as Unity's AnimationCurve (reference: "Curves").
class BlitzCurve {
 public:
  struct Key {
    float time = 0.0f;
    float value = 0.0f;
    float inTangent = 0.0f;
    float outTangent = 0.0f;
  };

  void Clear()
  {
    m_count = 0;
  }
  /// Key with the same slope on both sides (reference: `key(time, value, slope)`).
  void AddKey(float time, float value, float slope = 0.0f);
  float Evaluate(float t) const;
  /// The highest key; exact while the peak key has flat tangents.
  float PeakValue() const;
  float PeakTime() const;

 private:
  static constexpr int MAX_KEYS = 6;
  std::array<Key, MAX_KEYS> m_keys;
  int m_count = 0;
};

/**
 * The slip at which a curve gives a grip on its rise to the peak (reference: "Parked car jitter",
 * rule 2). The curve is evaluated once, ahead, at the middle of every reachable interval.
 */
class BlitzSlipSearch {
 public:
  static constexpr int STEPS = 10;

  void Build(const BlitzCurve &curve);
  float SlipAtGrip(float grip) const;

 private:
  void Fill(const BlitzCurve &curve, int node, float low, float high);

  float m_peakSlip = 0.0f;
  std::array<float, (1 << STEPS) - 1> m_grips;
};

class BlitzTireModel {
 public:
  struct Input {
    float forwardSpeed = 0.0f;       // v_x, m/s over the ground, along the wheel
    float sideSpeed = 0.0f;          // v_y, m/s, across the wheel (positive to the right)
    float angularVelocity = 0.0f;    // omega at the start of the step, rad/s
    float radius = 0.35f;            // m
    float load = 0.0f;               // F_z, N
    float driveTorque = 0.0f;        // N*m
    float brakeTorque = 0.0f;        // N*m, max(foot brake, handbrake)
    float inertia = 1.0f;            // kg*m^2; with the driveline while the wheel spins on its own
    float dt = BLITZ_VEHICLE_FIXED_DT;
    float driftGrip = 0.0f;          // M5
    bool hasOwnSpin = false;
    bool driven = false;             // the wheel gets drive torque (driveShare > 0)
    bool isAntiLocked = false;       // M3: the brake is held within the peak by the anti-lock brakes
    bool isAntiLockActive = false;   // M3
  };

  void Configure(const BlitzTireConfig &config);
  /// Wheel in the air: no load, no force, no slip.
  void Reset();
  /// updateGrip + torque limit + friction circle + slip read-back, in the order of the reference.
  void Update(const Input &in);

  /// Rolling resistance force along the wheel, N (a force on the body, not a torque).
  float RollingResistanceForce(float forwardSpeed, float load) const;

  // Results (valid after Update)
  float longitudinalGrip = 0.0f;  // mu_x, positive forwards
  float lateralGrip = 0.0f;       // mu_y, positive to the right
  float corneringGrip = 0.0f;     // lateral grip before the friction circle (anti-lock reads it)
  float slipRatio = 0.0f;         // for a rolling wheel: read back from the grip
  float slipAngle = 0.0f;         // rad
  bool isSpinning = false;
  bool isRolling = false;
  bool isHolding = false;
  bool isLocked = false;

  float LongitudinalPeakGrip() const
  {
    return m_longitudinalPeakGrip;
  }
  float LateralPeakGrip() const
  {
    return m_lateralPeakGrip;
  }
  float LongitudinalPeakSlip() const
  {
    return m_longitudinalPeakSlip;
  }
  float LateralPeakSlip() const
  {
    return m_lateralPeakSlip;
  }
  const BlitzTireConfig &Config() const
  {
    return m_config;
  }
  BlitzTireState State() const;

  const BlitzCurve &LongitudinalCurve() const
  {
    return m_longitudinal;
  }
  const BlitzCurve &LateralCurve() const
  {
    return m_lateral;
  }

 private:
  void UpdateSpinning(const Input &in, float slipSpeed, float forwardSpeed);
  void CombineSlip(float slipAngle,
                   float longitudinalSlip,
                   float longitudinalGrip,
                   float lateralGrip,
                   float &outLongitudinal,
                   float &outLateral) const;

  BlitzTireConfig m_config;
  BlitzCurve m_longitudinal;
  BlitzCurve m_lateral;
  BlitzSlipSearch m_slipSearch;
  float m_longitudinalPeakGrip = 1.0f;
  float m_lateralPeakGrip = 1.05f;
  float m_longitudinalPeakSlip = 0.15f;  // peak time of the longitudinal curve
  float m_lateralPeakSlip = 0.105f;      // tan of the peak slip angle
};

/// Reference constants.
constexpr float BLITZ_ROLLING_RESISTANCE_SPEED = 0.1f;   // m/s
constexpr float BLITZ_SPIN_OVERLOAD = 1.25f;             // share of the peak torque
constexpr float BLITZ_MIN_SPIN_SPEED = 1.0f;             // m/s of slip speed
constexpr float BLITZ_MAX_COMBINED_SLIP_ANGLE = 1.5f;    // rad
constexpr float BLITZ_AIRBORNE_DRAG_TORQUE = 5.0f;       // N*m
