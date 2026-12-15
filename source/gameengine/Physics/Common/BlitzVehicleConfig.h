/** \file BlitzVehicleConfig.h
 *  \ingroup phys
 *
 * Configuration, input and telemetry structs of the BlitzVehicle solver ("fundamentals" model).
 * See docs/PLANO_VEHICLE_FUNDAMENTALS.md.
 *
 * Reference: https://vehicle-fundamentals.prototypeeverything.com/llms-full.txt
 * (Vehicle Fundamentals v1.5.0, Prototype Everything), chapter "All settings".
 *
 * Rules of this header:
 * - Plain data only, no Bullet / MT dependency, so that PHY_IVehicle (Physics/Common) and the
 *   Python wrapper (Ketsji) can use it without including the solver.
 * - SI units (m, kg, s, N, N*m, rad) unless the field name says otherwise (`Deg`, `Kmh`).
 * - Vectors are float[3] in the frame of the caller (Blender Z-up, game object local space). The
 *   solver derives every direction from the wheel vectors given to addWheel (down, axle), so no
 *   frame conversion is needed at the border (M1 decision).
 * - A value of 0 on a field documented as "auto" means: derive from the vehicle (reference,
 *   "Spring and damper" / "Wheel spin and inertia" starting values).
 */

#pragma once

#include <cmath>
#include <cstdint>

/// Fixed physics step of the model (reference: "Fixed time step").
constexpr float BLITZ_VEHICLE_FIXED_DT = 0.02f;  // 50 Hz

/// Below this speed (m/s) a braked wheel holds with static grip (reference: Brakes and handbrake).
constexpr float BLITZ_VEHICLE_HOLD_SPEED = 0.4f;

/// Minimum share of the peak brake torque a rear wheel keeps while cornering takes all the grip.
constexpr float BLITZ_VEHICLE_MIN_CORNERING_BRAKE_SHARE = 0.2f;

/// Hard limit of wheels per vehicle (state arrays and telemetry are sized by this).
constexpr int BLITZ_VEHICLE_MAX_WHEELS = 16;

/// Hard limit of rays per wheel (plan 4.1: budget of e.g. 4 wheels x 4 rays = 16 per step).
constexpr int BLITZ_VEHICLE_MAX_RAYS = 8;

/// kg/m^3 (reference: Air drag and speed limit).
constexpr float BLITZ_AIR_DENSITY = 1.225f;

enum BlitzDriveType {
  BLITZ_DRIVE_NONE = 0,
  BLITZ_DRIVE_FWD,
  BLITZ_DRIVE_RWD,
  BLITZ_DRIVE_AWD,
};

/// Tire presets (reference: Tire grip curves, table of shipped tires).
enum BlitzTirePreset {
  BLITZ_TIRE_ECO = 0,
  BLITZ_TIRE_TOURING,
  BLITZ_TIRE_SPORT,  // default
  BLITZ_TIRE_UHP,
  BLITZ_TIRE_SEMI_SLICK,
  BLITZ_TIRE_TRUCK,
};

/// Tire state machine (reference: Tire grip curves, "Four states of a wheel").
enum BlitzTireState {
  BLITZ_TIRE_AIRBORNE = 0,
  BLITZ_TIRE_HOLDING,
  BLITZ_TIRE_ROLLING,
  BLITZ_TIRE_SPINNING,
  BLITZ_TIRE_LOCKED,
};

/**
 * Tire grip model (reference: Tire grip curves, Tire force). The two curves are built from these
 * numbers with the shape of the shipped sport tire:
 *   longitudinal: (0, 0), (peakSlipRatio, longitudinalGrip), (1, slidingLongitudinal)
 *   lateral:      (0, 0), (peakSlipAngle, lateralGrip), (3 * peakSlipAngle, 0.952 * lateralGrip),
 *                 (90 deg, slidingLateral)
 * Grips are absolute (a share of the wheel load, like a friction coefficient).
 */
struct BlitzTireConfig {
  float peakSlipRatio = 0.15f;         // kappa_peak
  float peakSlipAngleDeg = 6.0f;       // alpha_peak
  float longitudinalGrip = 1.00f;      // mu_x peak
  float lateralGrip = 1.05f;           // mu_y peak
  float slidingLongitudinal = 0.70f;   // mu_x at full slip ratio (locked or full spin)
  float slidingLateral = 0.75f;        // mu_y at 90 deg slip angle
  float longitudinalRelaxation = 0.01f;   // m, how far the tire slips before the force follows
  float lateralRelaxation = 0.007f;       // m
  float rollingResistance = 0.012f;       // C_rr
};

/// Tire preset (reference table "shipped tires"); sliding grips scale with the peak grips.
inline BlitzTireConfig BlitzTireConfigFromPreset(BlitzTirePreset preset)
{
  BlitzTireConfig sport;  // defaults = sport tire
  float longitudinal = 1.00f, lateral = 1.05f, rolling = 0.012f;
  switch (preset) {
    case BLITZ_TIRE_ECO:
      longitudinal = 0.90f;
      lateral = 0.95f;
      break;
    case BLITZ_TIRE_TOURING:
      longitudinal = 0.95f;
      lateral = 1.00f;
      break;
    case BLITZ_TIRE_SPORT:
      break;
    case BLITZ_TIRE_UHP:
      longitudinal = 1.10f;
      lateral = 1.16f;
      break;
    case BLITZ_TIRE_SEMI_SLICK:
      longitudinal = 1.20f;
      lateral = 1.26f;
      break;
    case BLITZ_TIRE_TRUCK:
      longitudinal = 0.85f;
      lateral = 0.89f;
      rolling = 0.007f;
      break;
  }
  sport.slidingLongitudinal *= longitudinal / sport.longitudinalGrip;
  sport.slidingLateral *= lateral / sport.lateralGrip;
  sport.longitudinalGrip = longitudinal;
  sport.lateralGrip = lateral;
  sport.rollingResistance = rolling;
  return sport;
}

/// Changes the peak grips of a tire keeping its sliding/peak ratios.
inline void BlitzTireScaleGrip(BlitzTireConfig &tire, float longitudinal, float lateral)
{
  if (tire.longitudinalGrip > 0.0f) {
    tire.slidingLongitudinal *= longitudinal / tire.longitudinalGrip;
  }
  if (tire.lateralGrip > 0.0f) {
    tire.slidingLateral *= lateral / tire.lateralGrip;
  }
  tire.longitudinalGrip = longitudinal;
  tire.lateralGrip = lateral;
}

/// Suspension of one wheel (reference: Raycast and wheel contact, Spring and damper).
struct BlitzSuspensionConfig {
  float travel = 0.0f;      // d_travel, m; legacy addWheel "suspensionRestLength"
  float stiffness = 0.0f;   // k, N/m; 0 = auto: m/n * 2g / travel (sinks to half the travel)
  float damping = 0.0f;     // c, N*s/m; 0 = auto: k / 10
};

/// Wheel contact (plan 4.1). `rayCount = 1` reproduces the single ray of the legacy model.
struct BlitzWheelConfig {
  float radius = 0.0f;       // m
  float width = 0.0f;        // m; 0 = auto (0.25 m)
  float mass = 20.0f;        // kg, I = 1/2 m r^2
  int rayCount = 2;          // plan section 11: default 2, 1 = legacy single ray
  float raySpread = 0.0f;    // m across the width covered by the outer rays; 0 = width
  bool hasSteering = false;
  BlitzSuspensionConfig suspension;
  BlitzTireConfig tire;
};

/// Per vehicle settings (reference: All settings, "Vehicle"). Fields of M2..M5 are stored only.
struct BlitzVehicleConfig {
  float centerOfMass[3] = {0, 0, 0};  // m, chassis local space (M2)
  float turningCircle = 10.4f;        // m, M2
  float maxBrakeTorque = 4000.0f;     // N*m per wheel at full pedal
  float maxHandbrakeTorque = 8000.0f; // N*m per wheel at full pull (M3)
  float speedLimit = 0.0f;            // km/h, 0 = off (M4)
  float dragArea = 0.64f;             // C_d*A, m^2, 0 = no air drag
  BlitzDriveType driveType = BLITZ_DRIVE_NONE;  // M4
};

/// Assist strengths, 0 = off ... 1 = full (reference: What an assist does). Defined in M5.
struct BlitzAssistsConfig {
  float steering = 0.0f;
  float traction = 0.0f;
  float antiLock = 0.0f;
  float drift = 0.0f;
};

/// Driver input (reference: All settings, "Input"). Throttle and steer are -1..1, the rest 0..1.
/// M1 uses `brake` only; the rest arrives with M2 (steer), M3 (handbrake), M4 (throttle), M5.
struct BlitzVehicleInput {
  float throttle = 0.0f;
  float brake = 0.0f;
  float handbrake = 0.0f;
  float burnout = 0.0f;
  float steer = 0.0f;
};

/// Per wheel telemetry.
struct BlitzWheelState {
  bool grounded = false;
  bool locked = false;
  bool absActive = false;
  int tireState = BLITZ_TIRE_AIRBORNE;
  float load = 0.0f;              // F_z, N
  float slipRatio = 0.0f;
  float slipAngle = 0.0f;         // rad
  float spin = 0.0f;              // rad/s
  float suspensionLength = 0.0f;  // m
  float compression = 0.0f;       // m
  float contactPoint[3] = {0, 0, 0};
  float contactNormal[3] = {0, 0, 1};
  float driveTorque = 0.0f;       // N*m
  float brakeTorque = 0.0f;       // N*m
  int raysHit = 0;
};

/// Per vehicle telemetry.
struct BlitzVehicleState {
  float speed = 0.0f;           // m/s, signed, along the vehicle forward axis, over the ground
  float slideAngleDeg = 0.0f;
  float rpm = 0.0f;
  int gear = 0;
  float driftIntent = 0.0f;
  float driftControl = 0.0f;
  int groundedWheels = 0;
  int raycastsLastStep = 0;     // plan 2.3: ray budget per step
  int stepCount = 0;            // fixed steps run by the action since creation
  float lastDt = 0.0f;          // s, step the world passed to the last updateAction
};
