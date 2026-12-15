/** \file BlitzTireModel.cpp
 *  \ingroup physbullet
 */

#include "BlitzTireModel.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kHalfPi = 1.57079632679f;
constexpr float kDegToRad = 0.01745329252f;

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
  t = Clamp(t, 0.0f, 1.0f);
  return a + (b - a) * t;
}

}  // namespace

/* -------------------------------------------------------------------------------------------- */
/* BlitzCurve                                                                                   */

void BlitzCurve::AddKey(float time, float value, float slope)
{
  if (m_count >= MAX_KEYS) {
    return;
  }
  m_keys[m_count++] = Key{time, value, slope, slope};
}

float BlitzCurve::Evaluate(float t) const
{
  if (m_count == 0) {
    return 0.0f;
  }
  const Key *k = m_keys.data();
  if (t <= k[0].time) {
    return k[0].value;
  }
  if (t >= k[m_count - 1].time) {
    return k[m_count - 1].value;
  }
  int i = 0;
  while (t > k[i + 1].time) {
    i++;
  }
  const Key &a = k[i];
  const Key &b = k[i + 1];
  const float dt = b.time - a.time;
  const float s = (t - a.time) / dt;
  const float s2 = s * s;
  const float s3 = s2 * s;
  return (2 * s3 - 3 * s2 + 1) * a.value + (s3 - 2 * s2 + s) * dt * a.outTangent +
         (-2 * s3 + 3 * s2) * b.value + (s3 - s2) * dt * b.inTangent;
}

float BlitzCurve::PeakValue() const
{
  float best = 0.0f;
  for (int i = 0; i < m_count; i++) {
    best = std::max(best, m_keys[i].value);
  }
  return best;
}

float BlitzCurve::PeakTime() const
{
  int best = 0;
  for (int i = 1; i < m_count; i++) {
    if (m_keys[i].value > m_keys[best].value) {
      best = i;
    }
  }
  return m_count ? m_keys[best].time : 0.0f;
}

/* -------------------------------------------------------------------------------------------- */
/* BlitzSlipSearch                                                                              */

void BlitzSlipSearch::Build(const BlitzCurve &curve)
{
  m_peakSlip = curve.PeakTime();
  Fill(curve, 0, 0.0f, m_peakSlip);
}

void BlitzSlipSearch::Fill(const BlitzCurve &curve, int node, float low, float high)
{
  if (node >= int(m_grips.size())) {
    return;
  }
  const float middle = (low + high) * 0.5f;
  m_grips[node] = curve.Evaluate(middle);
  Fill(curve, 2 * node + 1, low, middle);
  Fill(curve, 2 * node + 2, middle, high);
}

float BlitzSlipSearch::SlipAtGrip(float grip) const
{
  float low = 0.0f, high = m_peakSlip;
  int node = 0;
  for (int i = 0; i < STEPS; i++) {
    const float middle = (low + high) * 0.5f;
    if (m_grips[node] < grip) {
      low = middle;
      node = 2 * node + 2;
    }
    else {
      high = middle;
      node = 2 * node + 1;
    }
  }
  return high;
}

/* -------------------------------------------------------------------------------------------- */
/* BlitzTireModel                                                                               */

void BlitzTireModel::Configure(const BlitzTireConfig &config)
{
  m_config = config;

  const float g_long = std::max(config.longitudinalGrip, 0.0f);
  const float g_lat = std::max(config.lateralGrip, 0.0f);
  const float peakRatio = std::max(config.peakSlipRatio, 0.01f);
  /* Peak angle as a share of 90 deg; 3x the peak must stay below 90 deg for the key order. */
  const float peakAngleDeg = Clamp(config.peakSlipAngleDeg, 0.5f, 29.0f);
  const float peakAngleN = peakAngleDeg / 90.0f;

  /* Same shape as the shipped sport tire (reference: "All settings"), scaled to the grips. */
  m_longitudinal.Clear();
  m_longitudinal.AddKey(0.0f, 0.0f, g_long / peakRatio);
  m_longitudinal.AddKey(peakRatio, g_long, 0.0f);
  m_longitudinal.AddKey(1.0f, config.slidingLongitudinal, 0.0058f * g_long);

  m_lateral.Clear();
  m_lateral.AddKey(0.0f, 0.0f, g_lat / peakAngleN);
  m_lateral.AddKey(peakAngleN, g_lat, 0.0f);
  m_lateral.AddKey(3.0f * peakAngleN, 0.952381f * g_lat, 0.0f);
  m_lateral.AddKey(1.0f, config.slidingLateral, 0.0f);

  m_longitudinalPeakGrip = m_longitudinal.PeakValue();
  m_lateralPeakGrip = m_lateral.PeakValue();
  /* longitudinalPeakSlip = max(peakTime, 0.01); lateralPeakSlip = tan(max(peakAngle, 0.5 deg)) */
  m_longitudinalPeakSlip = std::max(m_longitudinal.PeakTime(), 0.01f);
  m_lateralPeakSlip = std::tan(std::max(peakAngleDeg, 0.5f) * kDegToRad);

  m_slipSearch.Build(m_longitudinal);
  Reset();
}

void BlitzTireModel::Reset()
{
  longitudinalGrip = 0.0f;
  lateralGrip = 0.0f;
  corneringGrip = 0.0f;
  slipRatio = 0.0f;
  slipAngle = 0.0f;
  isSpinning = false;
  isRolling = false;
  isHolding = false;
  isLocked = false;
}

BlitzTireState BlitzTireModel::State() const
{
  if (isHolding) {
    return BLITZ_TIRE_HOLDING;
  }
  if (isLocked) {
    return BLITZ_TIRE_LOCKED;
  }
  if (isSpinning) {
    return BLITZ_TIRE_SPINNING;
  }
  if (isRolling) {
    return BLITZ_TIRE_ROLLING;
  }
  return BLITZ_TIRE_AIRBORNE;
}

void BlitzTireModel::UpdateSpinning(const Input &in, float slipSpeed, float forwardSpeed)
{
  const float torque = std::fabs(in.driveTorque);
  const float peakTorque = m_longitudinalPeakGrip * in.load * in.radius;
  const bool isOverloaded = torque > BLITZ_SPIN_OVERLOAD * peakTorque;
  const bool isLoose = in.hasOwnSpin && in.driven &&
                       (torque > peakTorque ||
                        std::fabs(slipSpeed) >
                            std::max(m_longitudinalPeakSlip * forwardSpeed, BLITZ_MIN_SPIN_SPEED));
  isSpinning = isOverloaded || isLoose;
}

void BlitzTireModel::CombineSlip(float slipAngleRad,
                                 float longitudinalSlip,
                                 float longitudinalGripIn,
                                 float lateralGripIn,
                                 float &outLongitudinal,
                                 float &outLateral) const
{
  const float lateralSlip = std::tan(std::min(slipAngleRad, BLITZ_MAX_COMBINED_SLIP_ANGLE));
  const float slip = std::sqrt(longitudinalSlip * longitudinalSlip + lateralSlip * lateralSlip);
  if (slip == 0.0f) {
    outLongitudinal = longitudinalGripIn;
    outLateral = lateralGripIn;
    return;
  }

  const float longitudinal = longitudinalSlip / m_longitudinalPeakSlip;
  const float lateral = lateralSlip / m_lateralPeakSlip;
  const float combined = std::sqrt(longitudinal * longitudinal + lateral * lateral);

  const float combinedSlipAngle = std::atan(combined * m_lateralPeakSlip);  // rad
  outLongitudinal = m_longitudinal.Evaluate(combined * m_longitudinalPeakSlip) *
                    (longitudinalSlip / slip);
  outLateral = m_lateral.Evaluate(combinedSlipAngle / kHalfPi) * (lateralSlip / slip);
}

float BlitzTireModel::RollingResistanceForce(float forwardSpeed, float load) const
{
  return -m_config.rollingResistance * load *
         Clamp(forwardSpeed / BLITZ_ROLLING_RESISTANCE_SPEED, -1.0f, 1.0f);
}

void BlitzTireModel::Update(const Input &in)
{
  const bool isBraking = in.brakeTorque > 0.0f;

  /* ---- updateGrip (reference: Tire grip curves) ------------------------------------------- */
  const float slipSpeed = in.angularVelocity * in.radius - in.forwardSpeed;
  const float forwardSpeed = std::fabs(in.forwardSpeed);
  /* At an exact standstill a wheel that turns slips fully: zero speed must not mean zero force. */
  slipRatio = forwardSpeed > 0.0f ? Clamp(slipSpeed / forwardSpeed, -1.0f, 1.0f) : Sign(slipSpeed);
  const float angle = std::atan2(std::fabs(in.sideSpeed), forwardSpeed);  // rad
  slipAngle = angle;

  isHolding = isBraking && forwardSpeed < BLITZ_VEHICLE_HOLD_SPEED;
  /* Only a wheel the brake holds still really slides, unless the anti-lock brakes hold the peak. */
  isLocked = isBraking && in.angularVelocity == 0.0f && !in.isAntiLocked;
  UpdateSpinning(in, slipSpeed, forwardSpeed);
  isRolling = !isHolding && !isLocked && !isSpinning;

  /* A rolling wheel is never past its peak; the anti-lock brakes hold theirs right at it. */
  const float gripSlip = isRolling ?
                             (in.isAntiLockActive ?
                                  m_longitudinalPeakSlip :
                                  std::min(std::fabs(slipRatio), m_longitudinalPeakSlip)) :
                             std::fabs(slipRatio);
  float longitudinalTarget = m_longitudinal.Evaluate(gripSlip);
  float lateralTarget = m_lateral.Evaluate(angle / kHalfPi);

  if (!isHolding && (isLocked || isSpinning)) {
    /* A spinning wheel's slip is not cut off at 1: rubbing far faster than it rolls, it has
     * little side grip. */
    const float longitudinalSlip = (isSpinning && forwardSpeed > 0.0f) ?
                                       std::fabs(slipSpeed) / forwardSpeed :
                                       std::fabs(slipRatio);
    const float rollingLateral = lateralTarget;
    CombineSlip(angle, longitudinalSlip, longitudinalTarget, lateralTarget, longitudinalTarget,
                lateralTarget);
    if (isSpinning && !isLocked) {
      lateralTarget = Lerp(lateralTarget, rollingLateral, in.driftGrip);  // drift assist (M5)
    }
  }

  longitudinalTarget *= Sign(slipRatio);   // pushes the way the wheel slips
  lateralTarget *= -Sign(in.sideSpeed);    // pushes against the sideways motion
  if (isHolding) {
    longitudinalTarget = -Sign(in.forwardSpeed);  // static friction
  }

  /* Relaxation: the force follows its target over the distance the tire slips. */
  longitudinalGrip = Lerp(longitudinalGrip,
                          longitudinalTarget,
                          (std::fabs(slipSpeed) * in.dt) / std::max(m_config.longitudinalRelaxation, 1e-6f));
  lateralGrip = Lerp(lateralGrip,
                     lateralTarget,
                     (std::fabs(in.sideSpeed) * in.dt) / std::max(m_config.lateralRelaxation, 1e-6f));

  /* ---- the torque limit (reference: Tire force) ------------------------------------------- */
  /* Holding wheels keep their static friction. */
  if (!(isBraking && std::fabs(in.forwardSpeed) < BLITZ_VEHICLE_HOLD_SPEED)) {
    const float wheelTorque = std::max(
        in.inertia * std::fabs(in.angularVelocity - in.forwardSpeed / in.radius) / in.dt,
        in.brakeTorque);
    const float maxGrip = in.load > 0.0f ? wheelTorque / in.radius / in.load : 0.0f;
    longitudinalGrip = Clamp(longitudinalGrip, -maxGrip, maxGrip);
  }

  /* ---- friction circle (reference: Combined slip and friction circle) --------------------- */
  corneringGrip = lateralGrip;  // before the circle: the anti-lock brakes read it in the next step
  if (isRolling && in.isAntiLocked) {
    const float longitudinal = longitudinalGrip / m_longitudinalPeakGrip;
    const float lateral = lateralGrip / m_lateralPeakGrip;
    const float combined = std::sqrt(longitudinal * longitudinal + lateral * lateral);
    if (combined > 1.0f) {
      longitudinalGrip /= combined;
      lateralGrip /= combined;
    }
  }

  if (isRolling) {
    /* The slip a real tire would have for this force (reference: Parked car jitter, rule 2). */
    slipRatio = m_slipSearch.SlipAtGrip(std::fabs(longitudinalGrip)) * Sign(longitudinalGrip);
  }
}
