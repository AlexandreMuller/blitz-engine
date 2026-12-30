/* SPDX-FileCopyrightText: 2022 Fernando García Liñán
 * SPDX-FileCopyrightText: 2011-2025 Blender Authors
 *
 * SPDX-License-Identifier: MIT */

/** \file
 * \ingroup intern_sky_modal
 */

/*
 * Runtime-optimized version for real-time game rendering, based on:
 * - Fernando García Liñán's 4-wavelength spectral multiple scattering model
 *   (https://fgarlin.com/posts/2024-12-06-spectral_sky/)
 * - Sébastien Hillaire's "A Scalable and Production Ready Sky and Atmosphere
 *   Rendering Technique" (EGSR 2020)
 */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include "sky_math.h"
#include "sky_nishita.h"

using std::min;

/* Earth's atmosphere parameters. */
/* Ground reflectance. */
static const float4 GROUND_ALBEDO = make_float4(0.3f, 0.3f, 0.3f, 0.3f);
static const float PHASE_ISOTROPIC = M_1_4PI_F;
static const float RAYLEIGH_PHASE_SCALE = (3.0f / 16.0f) * M_1_PI_F;
/* Aerosols anisotropy. */
static const float G = 0.8f;
static const float SQR_G = G * G;
/* Earth radius (km). */
static const float EARTH_RADIUS = 6371.0f;
/* Atmosphere thickness (km). */
static const float ATMOSPHERE_THICKNESS = 100.0f;
static const float INV_ATMOSPHERE_THICKNESS = 1.0f / ATMOSPHERE_THICKNESS;
static const float ATMOSPHERE_RADIUS = EARTH_RADIUS + ATMOSPHERE_THICKNESS;

/* Reduced ray marching step counts enabled by quadratic step distribution and LUT caching. */
static const int TRANSMITTANCE_STEPS = 32;
static const int IN_SCATTERING_STEPS = 32;
/* Direct ray marching steps for the Sun disc transmittance (reference quadrature). */
static const int SUN_TRANSMITTANCE_STEPS = 64;

/* LUT resolutions. */
static const int TRANSMITTANCE_RES_X = 256;
static const int TRANSMITTANCE_RES_Y = 64;
static const int MULTISCATTERING_RES_X = 64;
static const int MULTISCATTERING_RES_Y = 64;

/* Fast exponential constants. */
static const float INV_LN2 = 1.4426950408889634f;

/* Spectral data sampled at 630, 560, 490, 430 nm for urban area. */
static const float4 SUN_SPECTRAL_IRRADIANCE = make_float4(1.679f, 1.828f, 1.986f, 1.307f);
static const float4 MOLECULAR_SCATTERING_COEFFICIENT_BASE = make_float4(
    6.605e-3f, 1.067e-2f, 1.842e-2f, 3.156e-2f);

static const float4 OZONE_ABSORPTION_CROSS_SECTION = make_float4(
    3.472e-25f, 3.914e-25f, 1.349e-25f, 11.03e-27f);
/* Average ozone dobson of monthly mean values. */
static const float OZONE_MEAN_DOBSON = 334.5f;

static const float4 AEROSOL_ABSORPTION_CROSS_SECTION = make_float4(
    2.8722e-24f, 4.6168e-24f, 7.9706e-24f, 1.3578e-23f);
static const float4 AEROSOL_SCATTERING_CROSS_SECTION = make_float4(
    1.5908e-22f, 1.7711e-22f, 2.0942e-22f, 2.4033e-22f);
static const float AEROSOL_BASE_DENSITY = 1.3681e20f;
static const float AEROSOL_BACKGROUND_DENSITY = 2e6f;
static const float AEROSOL_BACKGROUND_RATIO = AEROSOL_BACKGROUND_DENSITY / AEROSOL_BASE_DENSITY;
static const float AEROSOL_HEIGHT_SCALE = 0.73f;
static const float INV_AEROSOL_HEIGHT_SCALE = 1.0f / AEROSOL_HEIGHT_SCALE;

/* Spectral to XYZ space conversion matrix. */
static const float3 SPECTRAL_XYZ[4] = {
    make_float3(53.386917738564668023f, 22.981337506691024754f, 0.0f),
    make_float3(43.904844466369358263f, 71.347795700053393866f, 0.102506867965741307f),
    make_float3(1.6137278251608962005f, 18.422960591455485011f, 31.742921188390805758f),
    make_float3(20.762668673810577145f, 2.3614213523314368527f, 110.48009643252140334f),
};

inline float4 fast_exp4(const float4 &v)
{
  return make_float4(exp2f(v.x * INV_LN2),
                     exp2f(v.y * INV_LN2),
                     exp2f(v.z * INV_LN2),
                     exp2f(v.w * INV_LN2));
}

inline float molecular_phase_function(const float cos_theta)
{
  return RAYLEIGH_PHASE_SCALE * (1.0f + sqr(cos_theta));
}

inline float aerosol_phase_function(const float cos_theta)
{
  const float den = 1.0f + SQR_G + 2.0f * G * cos_theta;
  return M_1_4PI_F * (1.0f - SQR_G) / (den * sqrtf(den));
}

inline float4 get_molecular_scattering_coefficient(const float h)
{
  return MOLECULAR_SCATTERING_COEFFICIENT_BASE * expf(-0.07771971f * powf(h, 1.16364243f));
}

inline float4 get_molecular_absorption_coefficient(const float h)
{
  const float log_h = logf(fmaxf(h, 1e-4f));
  const float density = 3.78547397e20f * expf(-sqr(log_h - 3.22261f) * 5.55555555f - log_h);
  return OZONE_ABSORPTION_CROSS_SECTION * (OZONE_MEAN_DOBSON * density);
}

inline float get_aerosol_density(const float h)
{
  return AEROSOL_BASE_DENSITY * (exp2f(-h * INV_AEROSOL_HEIGHT_SCALE * INV_LN2) + AEROSOL_BACKGROUND_RATIO);
}

inline float3 spectral_to_xyz(const float4 L)
{
  return SPECTRAL_XYZ[0] * L[0] +
         SPECTRAL_XYZ[1] * L[1] +
         SPECTRAL_XYZ[2] * L[2] +
         SPECTRAL_XYZ[3] * L[3];
}

inline float4 compute_atmosphere_collision_extinction(const float altitude,
                                                      const float air_density,
                                                      const float aerosol_density,
                                                      const float ozone_density)
{
  const float local_aerosol_density = get_aerosol_density(altitude) * aerosol_density;
  const float4 aerosol_absorption = AEROSOL_ABSORPTION_CROSS_SECTION * local_aerosol_density;
  const float4 aerosol_scattering = AEROSOL_SCATTERING_CROSS_SECTION * local_aerosol_density;
  const float4 molecular_absorption = get_molecular_absorption_coefficient(altitude) * ozone_density;
  const float4 molecular_scattering = get_molecular_scattering_coefficient(altitude) * air_density;
  return aerosol_absorption + aerosol_scattering + molecular_absorption + molecular_scattering;
}

inline float4 ray_march_sun_transmittance(const float air_density,
                                         const float aerosol_density,
                                         const float ozone_density,
                                         const float cos_theta,
                                         const float normalized_altitude,
                                         const int steps)
{
  const float3 sun_dir = sun_direction(cos_theta);
  const float r0 = mix(EARTH_RADIUS, ATMOSPHERE_RADIUS, normalized_altitude);
  const float3 ray_origin = make_float3(0.0f, 0.0f, r0);
  const float t_d = ray_sphere_intersection(ray_origin, sun_dir, ATMOSPHERE_RADIUS);
  const float t_step = t_d / float(steps);
  const float r0_sq = r0 * r0;
  const float two_r0_sz = 2.0f * r0 * sun_dir.z;

  float4 result = make_float4(0.0f, 0.0f, 0.0f, 0.0f);
  for (int step = 0; step < steps; step++) {
    const float t = (step + 0.5f) * t_step;
    const float dist = sqrtf(t * t + two_r0_sz * t + r0_sq);
    const float altitude = fmaxf(dist - EARTH_RADIUS, 0.0f);
    const float4 extinction = compute_atmosphere_collision_extinction(
        altitude, air_density, aerosol_density, ozone_density);
    result += extinction * t_step;
  }
  return fast_exp4(-result);
}

/**
 * Precomputed atmospheric data (transmittance and multiple scattering LUTs) for one exact set of
 * atmosphere densities.
 *
 * The object is immutable after construction: the LUTs are computed in the constructor and every
 * public method is const, so a published snapshot can be read concurrently from any thread (sky
 * map worker and Cycles) without synchronization. A change of densities never mutates a snapshot,
 * it creates a new one (see #SkyLutCache).
 */
class SkyMultipleScattering {
 public:
  SkyMultipleScattering(const float air_density,
                        const float aerosol_density,
                        const float ozone_density)
      : air_density(air_density), aerosol_density(aerosol_density), ozone_density(ozone_density)
  {
    precompute_luts();
  }

  SkyMultipleScattering(const SkyMultipleScattering &) = delete;
  SkyMultipleScattering &operator=(const SkyMultipleScattering &) = delete;

  /* Compute atmosphere's transmittance from the given altitude to the sun. */
  float4 get_transmittance(const float cos_theta,
                           const float normalized_altitude,
                           const int steps = TRANSMITTANCE_STEPS) const
  {
    return ray_march_sun_transmittance(
        air_density, aerosol_density, ozone_density, cos_theta, normalized_altitude, steps);
  }

  /* Compute in-scattered radiance using quadratic step distribution and precomputed MS LUT. */
  float4 get_inscattering(const float3 sun_dir,
                          const float r0,
                          const float r0_sq,
                          const float3 ray_dir,
                          const float t_d,
                          const float jitter = 0.5f) const
  {
    const float dot_ray_sun = dot(ray_dir, sun_dir);
    const float cos_theta = -dot_ray_sun;
    const float molecular_phase = molecular_phase_function(cos_theta);
    const float aerosol_phase = aerosol_phase_function(cos_theta);

    const float two_r0_dz = 2.0f * r0 * ray_dir.z;
    const float r0_sz = r0 * sun_dir.z;
    const float inv_steps = 1.0f / float(IN_SCATTERING_STEPS);

    float4 L_inscattering = make_float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 transmittance = make_float4(1.0f, 1.0f, 1.0f, 1.0f);

    float t_prev = 0.0f;
    for (int i = 0; i < IN_SCATTERING_STEPS; i++) {
      /* Quadratic distribution concentrates samples near the horizon/ground. */
      const float s_next = float(i + 1) * inv_steps;
      const float t_next = t_d * (s_next * s_next);
      const float dt = t_next - t_prev;
      const float t = t_prev + dt * jitter;
      t_prev = t_next;

      const float distance_to_earth_center = sqrtf(t * t + two_r0_dz * t + r0_sq);
      const float inv_dist = 1.0f / distance_to_earth_center;
      const float altitude = fmaxf(distance_to_earth_center - EARTH_RADIUS, 0.0f);
      const float normalized_altitude = altitude * INV_ATMOSPHERE_THICKNESS;
      const float sample_cos_theta = (t * dot_ray_sun + r0_sz) * inv_dist;

      float4 aerosol_absorption, aerosol_scattering, molecular_absorption, molecular_scattering;
      get_atmosphere_collision_coefficients(altitude,
                                            aerosol_absorption,
                                            aerosol_scattering,
                                            molecular_absorption,
                                            molecular_scattering);
      const float4 extinction = aerosol_absorption + aerosol_scattering + molecular_absorption +
                                molecular_scattering;
      const float4 transmittance_to_sun = lookup_transmittance(sample_cos_theta,
                                                               normalized_altitude);
      const float4 ms = lookup_multiscattering_lut(sample_cos_theta, normalized_altitude);

      const float4 total_scattering = molecular_scattering + aerosol_scattering;
      const float4 S = SUN_SPECTRAL_IRRADIANCE * ((molecular_scattering * molecular_phase +
                                                   aerosol_scattering * aerosol_phase) *
                                                      transmittance_to_sun +
                                                  total_scattering * ms);

      const float4 step_transmittance = fast_exp4(-dt * extinction);
      /* Energy-conserving analytical integration (Frostbite / Sébastien Hillaire). */
      const float4 cut_ext = max(extinction, 1e-7f);
      const float4 S_int = (S - S * step_transmittance) / cut_ext;
      L_inscattering = L_inscattering + transmittance * S_int;
      transmittance *= step_transmittance;
    }

    return L_inscattering;
  }

 private:
  /* Precompute transmittance and multiple scattering LUTs. Constructor only. */
  void precompute_luts()
  {
    SKY_parallel_for(0, TRANSMITTANCE_RES_Y, 4, [&](const size_t begin, const size_t end) {
      for (int y = begin; y < end; y++) {
        const float v = y / float(TRANSMITTANCE_RES_Y - 1);
        for (int x = 0; x < TRANSMITTANCE_RES_X; x++) {
          const float u = x / float(TRANSMITTANCE_RES_X - 1);
          transmittance_lut[y][x] = get_transmittance(u * 2.0f - 1.0f, v);
        }
      }
    });

    /* Hoist invariant ground-to-zenith transmittance outside the multiple scattering loop. */
    const float4 T_ground_to_zenith = lookup_transmittance_to_sun(0.0f);

    SKY_parallel_for(0, MULTISCATTERING_RES_Y, 4, [&](const size_t begin, const size_t end) {
      for (int y = begin; y < end; y++) {
        const float normalized_height = y / float(MULTISCATTERING_RES_Y - 1);
        const float d = mix(EARTH_RADIUS, ATMOSPHERE_RADIUS, normalized_height);
        const float omega = M_2PI_F * (1.0f - safe_sqrtf(1.0f - sqr(EARTH_RADIUS / d)));
        const float4 T_ground_to_sample = T_ground_to_zenith /
                                          lookup_transmittance_to_sun(normalized_height);
        const float4 ground_factor = PHASE_ISOTROPIC * omega * (GROUND_ALBEDO * M_1_PI_F) *
                                     T_ground_to_sample;

        for (int x = 0; x < MULTISCATTERING_RES_X; x++) {
          const float u = x / float(MULTISCATTERING_RES_X - 1);
          const float cos_theta = u * 2.0f - 1.0f;
          const float4 T_to_ground = lookup_transmittance_at_ground(cos_theta);
          const float4 L_ground = ground_factor * T_to_ground * fmaxf(cos_theta, 0.0f);
          const float4 L_ms = 0.02f * make_float4(0.217f, 0.347f, 0.594f, 1.0f) *
                              (1.0f / (1.0f + 5.0f * exp2f(-17.92f * cos_theta * INV_LN2)));
          multiscattering_lut[y][x] = L_ms + L_ground;
        }
      }
    });
  }

  float4 transmittance_lut[TRANSMITTANCE_RES_Y][TRANSMITTANCE_RES_X];
  float4 multiscattering_lut[MULTISCATTERING_RES_Y][MULTISCATTERING_RES_X];
  const float air_density;
  const float aerosol_density;
  const float ozone_density;

  /* Compute absorption/scattering coefficients at the given altitude. */
  void get_atmosphere_collision_coefficients(const float altitude,
                                             float4 &aerosol_absorption,
                                             float4 &aerosol_scattering,
                                             float4 &molecular_absorption,
                                             float4 &molecular_scattering) const
  {
    const float local_aerosol_density = get_aerosol_density(altitude) * aerosol_density;
    aerosol_absorption = AEROSOL_ABSORPTION_CROSS_SECTION * local_aerosol_density;
    aerosol_scattering = AEROSOL_SCATTERING_CROSS_SECTION * local_aerosol_density;
    molecular_absorption = get_molecular_absorption_coefficient(altitude) * ozone_density;
    molecular_scattering = get_molecular_scattering_coefficient(altitude) * air_density;
  }

  /* Bilinear lookup from the precomputed 2D Multiple Scattering LUT. */
  float4 lookup_multiscattering_lut(const float cos_theta, const float normalized_altitude) const
  {
    const float u = saturate(cos_theta * 0.5f + 0.5f);
    const float v = saturate(normalized_altitude);
    const float x = float(MULTISCATTERING_RES_X - 1) * u;
    const float y = float(MULTISCATTERING_RES_Y - 1) * v;
    const int x1 = int(x);
    const int y1 = int(y);
    const int x2 = min(x1 + 1, MULTISCATTERING_RES_X - 1);
    const int y2 = min(y1 + 1, MULTISCATTERING_RES_Y - 1);
    const float fx = x - x1;
    const float fy = y - y1;
    const float4 bottom = mix(multiscattering_lut[y1][x1], multiscattering_lut[y1][x2], fx);
    const float4 top = mix(multiscattering_lut[y2][x1], multiscattering_lut[y2][x2], fx);
    return mix(bottom, top, fy);
  }

  /* Look up a transmittance from the precomputed LUT. */
  float4 lookup_transmittance(const float cos_theta, const float normalized_altitude) const
  {
    const float u = saturate(cos_theta * 0.5f + 0.5f);
    const float v = saturate(normalized_altitude);
    const float x = float(TRANSMITTANCE_RES_X - 1) * u;
    const float y = float(TRANSMITTANCE_RES_Y - 1) * v;
    const int x1 = int(x);
    const int y1 = int(y);
    const int x2 = min(x1 + 1, TRANSMITTANCE_RES_X - 1);
    const int y2 = min(y1 + 1, TRANSMITTANCE_RES_Y - 1);
    const float fx = x - x1;
    const float fy = y - y1;
    const float4 bottom = mix(transmittance_lut[y1][x1], transmittance_lut[y1][x2], fx);
    const float4 top = mix(transmittance_lut[y2][x1], transmittance_lut[y2][x2], fx);
    return mix(bottom, top, fy);
  }

  /* Specialized versions of lookup_transmittance that skip one interpolation. */
  float4 lookup_transmittance_at_ground(const float cos_theta) const
  {
    const float u = saturate(cos_theta * 0.5f + 0.5f);
    const float x = float(TRANSMITTANCE_RES_X - 1) * u;
    const int x1 = int(x);
    const int x2 = min(x1 + 1, TRANSMITTANCE_RES_X - 1);
    const float fx = x - x1;
    return mix(transmittance_lut[0][x1], transmittance_lut[0][x2], fx);
  }

  float4 lookup_transmittance_to_sun(const float normalized_altitude) const
  {
    const float v = saturate(normalized_altitude);
    const float y = float(TRANSMITTANCE_RES_Y - 1) * v;
    const int x = TRANSMITTANCE_RES_X - 1;
    const int y1 = int(y);
    const int y2 = min(y1 + 1, TRANSMITTANCE_RES_Y - 1);
    const float fy = y - y1;
    return mix(transmittance_lut[y1][x], transmittance_lut[y2][x], fy);
  }
};

/**
 * Bounded cache of immutable LUT snapshots, keyed by the exact (bitwise) atmosphere densities.
 *
 * Thread safe. Snapshots are handed out as `shared_ptr<const>`, so a reader keeps its snapshot
 * alive across eviction and never observes a LUT being rewritten. Builds are single-flight: when
 * several threads (sky map worker, main thread Sun disc, Cycles) ask for the same densities, one
 * builds while the others wait for that result instead of duplicating the work. Builds for
 * different densities run concurrently, outside the lock.
 */
class SkyLutCache {
 public:
  using Snapshot = std::shared_ptr<const SkyMultipleScattering>;

  Snapshot acquire(const float air_density, const float aerosol_density, const float ozone_density)
  {
    const Key key = make_key(air_density, aerosol_density, ozone_density);

    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
      Entry *entry = find(key);
      if (entry == nullptr) {
        break;
      }
      if (entry->snapshot) {
        entry->last_use = ++use_counter_;
        return entry->snapshot;
      }
      /* Another thread is building this exact key. The builder erases the placeholder on failure,
       * in which case this loop retries and takes over the build. */
      ready_.wait(lock);
    }

    make_room();
    entries_.push_back(Entry{key, nullptr, ++use_counter_});
    lock.unlock();

    Snapshot snapshot;
    try {
      snapshot = std::make_shared<const SkyMultipleScattering>(
          air_density, aerosol_density, ozone_density);
    }
    catch (...) {
      lock.lock();
      erase(key);
      lock.unlock();
      ready_.notify_all();
      throw;
    }
    build_count_.fetch_add(1, std::memory_order_relaxed);

    lock.lock();
    if (Entry *entry = find(key)) {
      entry->snapshot = snapshot;
      entry->last_use = ++use_counter_;
    }
    lock.unlock();
    ready_.notify_all();
    return snapshot;
  }

  uint64_t build_count() const
  {
    return build_count_.load(std::memory_order_relaxed);
  }

  /* Drop all cached snapshots (tests, teardown). Snapshots still referenced stay valid. */
  void clear()
  {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.erase(std::remove_if(entries_.begin(),
                                  entries_.end(),
                                  [](const Entry &e) { return e.snapshot != nullptr; }),
                   entries_.end());
  }

 private:
  /* Each snapshot is ~320 KiB (256x64 transmittance + 64x64 MS LUTs, ~2.5 MiB for 8). */
  static constexpr size_t CAPACITY = 8;

  struct Key {
    uint32_t bits[3];
    bool operator==(const Key &other) const
    {
      return std::memcmp(bits, other.bits, sizeof(bits)) == 0;
    }
  };

  struct Entry {
    Key key;
    Snapshot snapshot; /* Null while the build is in flight. */
    uint64_t last_use;
  };

  static Key make_key(const float a, const float b, const float c)
  {
    Key key;
    std::memcpy(&key.bits[0], &a, sizeof(float));
    std::memcpy(&key.bits[1], &b, sizeof(float));
    std::memcpy(&key.bits[2], &c, sizeof(float));
    return key;
  }

  Entry *find(const Key &key)
  {
    for (Entry &entry : entries_) {
      if (entry.key == key) {
        return &entry;
      }
    }
    return nullptr;
  }

  void erase(const Key &key)
  {
    entries_.erase(std::remove_if(entries_.begin(),
                                  entries_.end(),
                                  [&](const Entry &e) { return e.key == key; }),
                   entries_.end());
  }

  /* Evict the least recently used finished entry. In-flight builds are never evicted. */
  void make_room()
  {
    while (entries_.size() >= CAPACITY) {
      auto victim = entries_.end();
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->snapshot && (victim == entries_.end() || it->last_use < victim->last_use)) {
          victim = it;
        }
      }
      if (victim == entries_.end()) {
        return; /* Everything is in flight; temporarily exceed the bound. */
      }
      entries_.erase(victim);
    }
  }

  std::mutex mutex_;
  std::condition_variable ready_;
  std::vector<Entry> entries_;
  uint64_t use_counter_ = 0;
  std::atomic<uint64_t> build_count_{0};
};

static SkyLutCache &sky_lut_cache()
{
  /* Intentionally leaked: avoids static destruction order issues with worker threads. */
  static SkyLutCache *cache = new SkyLutCache();
  return *cache;
}

/* Interleaved sample jitter is not used: rays are sampled at the step midpoint (jitter 0.5). */
static const float INSCATTERING_JITTER = 0.5f;

void SKY_multiple_scattering_precompute_texture(float *pixels,
                                                int stride,
                                                int width,
                                                int height,
                                                float sun_elevation,
                                                float altitude,
                                                float air_density,
                                                float aerosol_density,
                                                float ozone_density)
{
  if (width <= 0 || height <= 0) {
    return;
  }

  /* One immutable snapshot for the whole texture: never rebuilt or rewritten while in use. */
  const SkyLutCache::Snapshot sms = sky_lut_cache().acquire(
      air_density, aerosol_density, ozone_density);

  altitude = clamp(altitude, 1.0f, 99999.0f) * 0.001f;
  const float r0 = EARTH_RADIUS + altitude;
  const float r0_sq = r0 * r0;
  const float3 ray_origin = make_float3(0.0f, 0.0f, r0);

  const int half_width = width / 2;
  const float inv_width = 1.0f / float(width);
  const float inv_height = 1.0f / float(height);
  const float sun_zenith_cos_angle = cosf(M_PI_2_F - sun_elevation);
  const float3 sun_dir = sun_direction(sun_zenith_cos_angle);
  const int rows_per_task = std::max(1024 / width, 1);

  SKY_parallel_for(0, height, rows_per_task, [&](const size_t begin, const size_t end) {
    for (int y = begin; y < end; y++) {
      /* Hoist elevation trigonometry out of the horizontal x loop. */
      const float v = (float(y) + 0.5f) * inv_height;
      const float l = v * 2.0f - 1.0f;
      const float elev = copysignf(sqr(l), l) * M_PI_2_F;
      const float cos_elev = cosf(elev);
      const float sin_elev = sinf(elev);

      float *pixel_row = pixels + (size_t(y) * width * stride);
      for (int x = 0; x < half_width; x++) {
        const float u = (float(x) + 0.5f) * inv_width;
        const float azimuth = M_2PI_F * u;
        const float3 ray_dir = make_float3(
            cos_elev * cosf(azimuth), cos_elev * sinf(azimuth), sin_elev);

        const float atmos_dist = ray_sphere_intersection(ray_origin, ray_dir, ATMOSPHERE_RADIUS);
        const float ground_dist = ray_sphere_intersection(ray_origin, ray_dir, EARTH_RADIUS);
        const float t_d = (ground_dist < 0.0f) ? atmos_dist : ground_dist;

        const float4 L = sms->get_inscattering(
            sun_dir, r0, r0_sq, ray_dir, t_d, INSCATTERING_JITTER);
        const float3 sky = spectral_to_xyz(L);

        /* Store pixels. */
        const int pos_x = x * stride;
        pixel_row[pos_x] = sky.x;
        pixel_row[pos_x + 1] = sky.y;
        pixel_row[pos_x + 2] = sky.z;
        /* Mirror pixels. */
        const int mirror_x = (width - x - 1) * stride;
        pixel_row[mirror_x] = sky.x;
        pixel_row[mirror_x + 1] = sky.y;
        pixel_row[mirror_x + 2] = sky.z;
      }
    }
  });
}

void SKY_multiple_scattering_precompute_sun(float sun_elevation,
                                            float angular_diameter,
                                            float altitude,
                                            float air_density,
                                            float aerosol_density,
                                            float ozone_density,
                                            float r_pixel_bottom[3],
                                            float r_pixel_top[3])
{
  /* Clamp altitude to avoid numerical issues. */
  altitude = clamp(altitude, 1.0f, 99999.0f) * 0.001f;
  const float half_angular = angular_diameter * 0.5f;
  const float solid_angle = M_2PI_F * (1.0f - cosf(half_angular));
  const float inv_solid_angle = 1.0f / solid_angle;
  const float normalized_altitude = altitude * INV_ATMOSPHERE_THICKNESS;

  /* Direct ray marching with the current (unquantized) parameters: the disc no longer reads the
   * transmittance LUT, so it neither touches SkyLutCache nor depends on a LUT snapshot. */
  auto get_sun_xyz = [&](const float elevation) {
    const float sun_zenith_cos_angle = cosf(M_PI_2_F - elevation);
    const float4 transmittance_to_sun = ray_march_sun_transmittance(air_density,
                                                                    aerosol_density,
                                                                    ozone_density,
                                                                    sun_zenith_cos_angle,
                                                                    normalized_altitude,
                                                                    SUN_TRANSMITTANCE_STEPS);
    const float4 spectrum = SUN_SPECTRAL_IRRADIANCE * transmittance_to_sun * inv_solid_angle;
    return spectral_to_xyz(spectrum);
  };
  const float3 bottom = get_sun_xyz(sun_elevation - half_angular);
  const float3 top = get_sun_xyz(sun_elevation + half_angular);

  /* Store pixels. */
  r_pixel_bottom[0] = bottom.x;
  r_pixel_bottom[1] = bottom.y;
  r_pixel_bottom[2] = bottom.z;
  r_pixel_top[0] = top.x;
  r_pixel_top[1] = top.y;
  r_pixel_top[2] = top.z;
}

uint64_t SKY_multiple_scattering_lut_build_count()
{
  return sky_lut_cache().build_count();
}

void SKY_multiple_scattering_lut_cache_clear()
{
  sky_lut_cache().clear();
}
float SKY_earth_intersection_angle(float altitude)
{
  /* Calculate intersection angle between line passing through viewpoint and Earth surface. */
  return M_PI_2_F - asinf(EARTH_RADIUS / (EARTH_RADIUS + altitude * 0.001f));
}
