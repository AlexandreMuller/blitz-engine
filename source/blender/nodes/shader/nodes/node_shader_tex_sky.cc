/* SPDX-FileCopyrightText: 2005 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup shdnodes
 */

#include "node_shader_util.hh"
#include "node_util.hh"
#include "sky_texture_scheduler.hh"
#include "sky_hosek.h"
#include "sky_nishita.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "BKE_texture.h"
#include "BKE_node_runtime.hh"

#include "RNA_access.hh"

#include "UI_interface_layout.hh"
#include "UI_resources.hh"

#include "NOD_socket_search_link.hh"

namespace blender {

namespace nodes::node_shader_tex_sky_cc {

static void sky_texture_trace(const char *event,
                              uint64_t request_id,
                              const SkyTextureCacheKey &key,
                              const char *reason,
                              double age_ms,
                              uint64_t generation_id = 0,
                              const SkyConsumerId *consumer = nullptr)
{
  if (!std::getenv("BGE_SKY_PRECOMPUTE_TRACE")) {
    return;
  }
  const double timestamp_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
  std::fprintf(stderr,
               "BGE_SKY_TRACE event=%s request=%llu generation=%llu t_ms=%.3f age_ms=%.3f "
               "reason=%s model=%d width=%d height=%d elevation=%.9g altitude=%.9g "
               "air=%.9g aerosols=%.9g ozone=%.9g consumer_owner=%u consumer_tree=%u "
               "consumer_node=%d consumer_ctx=%llx%016llx\n",
               event,
               static_cast<unsigned long long>(request_id),
               static_cast<unsigned long long>(generation_id),
               timestamp_ms,
               age_ms,
               reason,
               key.model,
               key.width,
               key.height,
               key.parameters[0],
               key.parameters[1],
               key.parameters[2],
               key.parameters[3],
               key.parameters[4],
               consumer ? consumer->owner : 0u,
               consumer ? consumer->tree : 0u,
               consumer ? consumer->node : 0,
               static_cast<unsigned long long>(consumer ? consumer->context[0] : 0),
               static_cast<unsigned long long>(consumer ? consumer->context[1] : 0));
}

static std::string sky_texture_trace_hex(const char *text)
{
  static constexpr char digits[] = "0123456789abcdef";
  std::string encoded;
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
    encoded.push_back(digits[*p >> 4]);
    encoded.push_back(digits[*p & 15]);
  }
  return encoded;
}

static std::shared_ptr<std::vector<float>> sky_texture_map_compute(
    const SkyTextureCacheKey &key)
{
  auto pixels = std::make_shared<std::vector<float>>(size_t(4) * key.width * key.height);
  if (key.model == SHD_SKY_SINGLE_SCATTERING) {
    SKY_single_scattering_precompute_texture(pixels->data(),
                                             4,
                                             key.width,
                                             key.height,
                                             key.parameters[0],
                                             key.parameters[1],
                                             key.parameters[2],
                                             key.parameters[3],
                                             key.parameters[4]);
  }
  else {
    SKY_multiple_scattering_precompute_texture(pixels->data(),
                                               4,
                                               key.width,
                                               key.height,
                                               key.parameters[0],
                                               key.parameters[1],
                                               key.parameters[2],
                                               key.parameters[3],
                                               key.parameters[4]);
  }
  return pixels;
}

static SkyTextureScheduler &sky_texture_scheduler()
{
  static SkyTextureScheduler scheduler(
      sky_texture_map_compute,
      SkyTextureSchedulerHooks{
          [](uint32_t owner) { SKY_sky_map_owner_generation_advance(owner); },
          [](uint32_t owner, std::optional<std::chrono::steady_clock::time_point> since) {
            SKY_sky_map_owner_pending_set(
                owner,
                since ? std::max<int64_t>(
                            1,
                            std::chrono::duration_cast<std::chrono::nanoseconds>(
                                since->time_since_epoch())
                                .count()) :
                        0);
          },
          [](uint32_t owner) { return SKY_sky_map_owner_epoch_get(owner); },
          sky_texture_trace},
      SkyTextureScheduler::Config{});
  return scheduler;
}

/* Approved normalization for game Sky Texture maps: 0.1 deg map elevation step and 3% relative
 * density step. Passes the human-approved HDR thresholds on the reference matrix (report §10).
 * Game-only (async path enabled by KX_Scene): DCC viewport keeps exact keys. Opt-out via
 * BGE_SKY_KEY_QUANT=0. Never normalizes logical clock, disc elevation or shader sun_rotation. */
static SkyMapKeyQuantization sky_game_key_quantization()
{
  static const bool disabled = []() {
    const char *env = std::getenv("BGE_SKY_KEY_QUANT");
    if (env == nullptr) {
      return false;
    }
    return !(env[0] == '0' || env[0] == 'f' || env[0] == 'F' || env[0] == 'n' || env[0] == 'N');
  }();
  SkyMapKeyQuantization quant;
  if (!disabled) {
    quant.elevation_step_rad = 0.0017453292f; /* 0.1 deg in radians. */
    quant.density_rel_step = 0.03f;
  }
  return quant;
}

static SkyTextureCacheResult sky_texture_cache_acquire(const SkyConsumerId &consumer,
                                                       const SkyTextureCacheKey &key)
{
  const auto started_at = std::chrono::steady_clock::now();
  SkyTextureCacheResult result = sky_texture_scheduler().acquire(
      consumer, key, SKY_sky_map_async_enabled());
  const char *reason = result.report_error ? "error" :
                       result.joined_worker ? "joined_worker" :
                       result.stale         ? "stale_fallback" :
                       result.cache_hit     ? "exact_hit" :
                       result.forced_sync   ? "deadline_sync" :
                                              "synchronous";
  sky_texture_trace(
      "acquire_result",
      result.request_id,
      key,
      reason,
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started_at)
          .count(),
      0,
      &consumer);
  sky_texture_trace("consumer_age",
                    result.request_id,
                    key,
                    result.stale ? "stale" : "current",
                    std::max(result.pending_age_ms, result.completion_age_ms),
                    result.map_generation_id,
                    &consumer);
  if (result.actual_key) {
    sky_texture_trace("selected_map",
                      result.request_id,
                      *result.actual_key,
                      result.stale ? "stale_fallback" : "exact_map",
                      result.map_age_ms,
                      result.map_generation_id,
                      &consumer);
  }
  return result;
}

static void node_declare(NodeDeclarationBuilder &b)
{
  b.add_input<decl::Vector>("Vector"_ustr).hide_value();
  b.add_output<decl::Color>("Color"_ustr).no_muted_links();
}

static void node_shader_buts_tex_sky(ui::Layout &layout, bContext * /*C*/, PointerRNA *ptr)
{
  layout.prop(ptr, "sky_type", ui::ITEM_R_SPLIT_EMPTY_NAME, "", ICON_NONE);

  if (RNA_enum_get(ptr, "sky_type") == SHD_SKY_PREETHAM) {
    layout.prop(ptr, "sun_direction", ui::ITEM_R_SPLIT_EMPTY_NAME, "", ICON_NONE);
    layout.prop(ptr, "turbidity", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
  }
  else if (RNA_enum_get(ptr, "sky_type") == SHD_SKY_HOSEK) {
    layout.prop(ptr, "sun_direction", ui::ITEM_R_SPLIT_EMPTY_NAME, "", ICON_NONE);
    layout.prop(ptr, "turbidity", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
    layout.prop(ptr, "ground_albedo", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
  }
  else {
    layout.prop(ptr, "sun_disc", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);

    if (RNA_boolean_get(ptr, "sun_disc")) {
      ui::Layout &col = layout.column(true);
      col.prop(ptr, "sun_size", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
      col.prop(ptr, "sun_intensity", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
    }

    {
      ui::Layout &col = layout.column(true);
      col.prop(ptr, "sun_elevation", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
      col.prop(ptr, "sun_rotation", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
    }
    layout.prop(ptr, "altitude", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);

    {
      ui::Layout &col = layout.column(true);
      col.prop(ptr, "air_density", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
      col.prop(ptr, "aerosol_density", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
      col.prop(ptr, "ozone_density", ui::ITEM_R_SPLIT_EMPTY_NAME, std::nullopt, ICON_NONE);
    }
  }
}

static void node_shader_init_tex_sky(bNodeTree * /*ntree*/, bNode *node)
{
  NodeTexSky *tex = MEM_new<NodeTexSky>("NodeTexSky");
  BKE_texture_mapping_default(&tex->base.tex_mapping, TEXMAP_TYPE_POINT);
  BKE_texture_colormapping_default(&tex->base.color_mapping);
  tex->sun_direction[0] = 0.0f;
  tex->sun_direction[1] = 0.0f;
  tex->sun_direction[2] = 1.0f;
  tex->turbidity = 2.2f;
  tex->ground_albedo = 0.3f;
  tex->sun_disc = true;
  tex->sun_size = DEG2RADF(0.545f);
  tex->sun_intensity = 1.0f;
  tex->sun_elevation = DEG2RADF(15.0f);
  tex->sun_rotation = 0.0f;
  tex->altitude = 100.0f;
  tex->air_density = 1.0f;
  tex->aerosol_density = 1.0f;
  tex->ozone_density = 1.0f;
  tex->sky_model = SHD_SKY_MULTIPLE_SCATTERING;
  node->storage = tex;
}

struct SkyModelPreetham {
  float config_Y[5], config_x[5], config_y[5]; /* named after xyY color space */
  float radiance[3];
};

static float sky_perez_function(const float *lam, float theta, float gamma)
{
  float ctheta = cosf(theta);
  float cgamma = cosf(gamma);

  return (1.0 + lam[0] * expf(lam[1] / ctheta)) *
         (1.0 + lam[2] * expf(lam[3] * gamma) + lam[4] * cgamma * cgamma);
}

static void sky_precompute_old(SkyModelPreetham *sunsky, const float sun_angles[], float turbidity)
{
  float theta = sun_angles[0];
  float theta2 = theta * theta;
  float theta3 = theta2 * theta;
  float T = turbidity;
  float T2 = T * T;
  float chi = (4.0f / 9.0f - T / 120.0f) * (M_PI - 2.0f * theta);

  sunsky->radiance[0] = (4.0453f * T - 4.9710f) * tanf(chi) - 0.2155f * T + 2.4192f;
  sunsky->radiance[0] *= 0.06f;

  sunsky->radiance[1] = (0.00166f * theta3 - 0.00375f * theta2 + 0.00209f * theta) * T2 +
                        (-0.02903f * theta3 + 0.06377f * theta2 - 0.03202f * theta + 0.00394f) *
                            T +
                        (0.11693f * theta3 - 0.21196f * theta2 + 0.06052f * theta + 0.25886f);

  sunsky->radiance[2] = (0.00275f * theta3 - 0.00610f * theta2 + 0.00317f * theta) * T2 +
                        (-0.04214f * theta3 + 0.08970f * theta2 - 0.04153f * theta + 0.00516f) *
                            T +
                        (0.15346f * theta3 - 0.26756f * theta2 + 0.06670f * theta + 0.26688f);

  sunsky->config_Y[0] = (0.1787f * T - 1.4630f);
  sunsky->config_Y[1] = (-0.3554f * T + 0.4275f);
  sunsky->config_Y[2] = (-0.0227f * T + 5.3251f);
  sunsky->config_Y[3] = (0.1206f * T - 2.5771f);
  sunsky->config_Y[4] = (-0.0670f * T + 0.3703f);

  sunsky->config_x[0] = (-0.0193f * T - 0.2592f);
  sunsky->config_x[1] = (-0.0665f * T + 0.0008f);
  sunsky->config_x[2] = (-0.0004f * T + 0.2125f);
  sunsky->config_x[3] = (-0.0641f * T - 0.8989f);
  sunsky->config_x[4] = (-0.0033f * T + 0.0452f);

  sunsky->config_y[0] = (-0.0167f * T - 0.2608f);
  sunsky->config_y[1] = (-0.0950f * T + 0.0092f);
  sunsky->config_y[2] = (-0.0079f * T + 0.2102f);
  sunsky->config_y[3] = (-0.0441f * T - 1.6537f);
  sunsky->config_y[4] = (-0.0109f * T + 0.0529f);

  sunsky->radiance[0] /= sky_perez_function(sunsky->config_Y, 0, theta);
  sunsky->radiance[1] /= sky_perez_function(sunsky->config_x, 0, theta);
  sunsky->radiance[2] /= sky_perez_function(sunsky->config_y, 0, theta);
}

static void sky_simplify_elevation_rotation(float &sun_elevation, float &sun_rotation)
{
  /* Patch Sun position so users are able to animate the daylight cycle while keeping the shading
   * code simple. */
  float new_sun_elevation = sun_elevation;
  float new_sun_rotation = sun_rotation;

  /* Wrap `new_sun_elevation` into [-2PI..2PI] range. */
  new_sun_elevation = fmodf(new_sun_elevation, 2.0f * M_PI);
  /* Wrap `new_sun_elevation` into [-PI..PI] range. */
  if (fabsf(new_sun_elevation) >= M_PI) {
    new_sun_elevation -= copysignf(2.0f, new_sun_elevation) * M_PI;
  }
  /* Wrap `new_sun_elevation` into [-PI/2..PI/2] range while keeping the same absolute position.
   */
  if (new_sun_elevation >= M_PI / 2.0f || new_sun_elevation <= -M_PI / 2.0f) {
    new_sun_elevation = copysignf(M_PI, new_sun_elevation) - new_sun_elevation;
    new_sun_rotation += M_PI;
  }

  /* Wrap `new_sun_rotation` into [-2PI..2PI] range. */
  new_sun_rotation = fmodf(new_sun_rotation, 2.0f * M_PI);
  /* Wrap `new_sun_rotation` into [0..2PI] range. */
  if (new_sun_rotation < 0.0f) {
    new_sun_rotation += 2.0f * M_PI;
  }
  new_sun_rotation = 2.0f * M_PI - new_sun_rotation;

  sun_elevation = new_sun_elevation;
  sun_rotation = new_sun_rotation;
}

static int node_shader_gpu_tex_sky(GPUMaterial *mat,
                                   bNode *node,
                                   bNodeExecData * /*execdata*/,
                                   GPUNodeStack *in,
                                   GPUNodeStack *out)
{
  node_shader_gpu_default_tex_coord(mat, node, &in[0].link);
  node_shader_gpu_tex_mapping(mat, node, in, out);
  NodeTexSky *tex = static_cast<NodeTexSky *>(node->storage);
  float sun_angles[2]; /* [0]=theta=zenith angle  [1]=phi=azimuth */
  sun_angles[0] = acosf(tex->sun_direction[2]);
  sun_angles[1] = atan2f(tex->sun_direction[0], tex->sun_direction[1]);

  if (tex->sky_model == SHD_SKY_PREETHAM) {
    /* Preetham */
    SkyModelPreetham sunsky;
    sky_precompute_old(&sunsky, sun_angles, tex->turbidity);
    XYZ_to_RGB xyz_to_rgb;
    get_XYZ_to_RGB_for_gpu(&xyz_to_rgb);
    return GPU_stack_link(mat,
                          node,
                          "node_tex_sky_preetham",
                          in,
                          out,
                          /* Pass config_Y/x/y as 3x(vec4+float) */
                          GPU_uniform(&sunsky.config_Y[0]),
                          GPU_uniform(&sunsky.config_Y[4]),
                          GPU_uniform(&sunsky.config_x[0]),
                          GPU_uniform(&sunsky.config_x[4]),
                          GPU_uniform(&sunsky.config_y[0]),
                          GPU_uniform(&sunsky.config_y[4]),
                          GPU_uniform(sun_angles),
                          GPU_uniform(sunsky.radiance),
                          GPU_uniform(xyz_to_rgb.r),
                          GPU_uniform(xyz_to_rgb.g),
                          GPU_uniform(xyz_to_rgb.b));
  }
  if (tex->sky_model == SHD_SKY_HOSEK) {
    /* Hosek / Wilkie */
    sun_angles[0] = fmin(M_PI_2, sun_angles[0]); /* clamp to horizon */
    SKY_ArHosekSkyModelState *sky_state = SKY_arhosek_xyz_skymodelstate_alloc_init(
        tex->turbidity, tex->ground_albedo, fmax(0.0, M_PI_2 - sun_angles[0]));
    /* Pass sky_state->configs[3][9] as 3*(vec4+vec4)+vec3 */
    float config_x07[8], config_y07[8], config_z07[8], config_xyz8[3];
    for (int i = 0; i < 8; ++i) {
      config_x07[i] = float(sky_state->configs[0][i]);
      config_y07[i] = float(sky_state->configs[1][i]);
      config_z07[i] = float(sky_state->configs[2][i]);
    }
    for (int i = 0; i < 3; ++i) {
      config_xyz8[i] = float(sky_state->configs[i][8]);
    }
    float radiance[3];
    for (int i = 0; i < 3; i++) {
      radiance[i] = sky_state->radiances[i] * (2 * M_PI / 683);
    }
    SKY_arhosekskymodelstate_free(sky_state);
    XYZ_to_RGB xyz_to_rgb;
    get_XYZ_to_RGB_for_gpu(&xyz_to_rgb);
    return GPU_stack_link(mat,
                          node,
                          "node_tex_sky_hosekwilkie",
                          in,
                          out,
                          GPU_uniform(&config_x07[0]),
                          GPU_uniform(&config_x07[4]),
                          GPU_uniform(&config_y07[0]),
                          GPU_uniform(&config_y07[4]),
                          GPU_uniform(&config_z07[0]),
                          GPU_uniform(&config_z07[4]),
                          GPU_uniform(config_xyz8),
                          GPU_uniform(sun_angles),
                          GPU_uniform(radiance),
                          GPU_uniform(xyz_to_rgb.r),
                          GPU_uniform(xyz_to_rgb.g),
                          GPU_uniform(xyz_to_rgb.b));
  }

  /* Nishita */
  const bool profile_sky_precompute = std::getenv("BGE_SKY_PRECOMPUTE_PROFILE") != nullptr;
  float sun_rotation = tex->sun_rotation;
  float sun_elevation = tex->sun_elevation;
  /* Clamped for numerical precision, as Cycles' get_sun_size() does. The disc's radiance is
   * divided by its solid angle, which is zero at a size of zero. */
  const float sun_size = fmaxf(tex->sun_size, 0.0005f);
  float pixel_bottom[3];
  float pixel_top[3];
  sky_simplify_elevation_rotation(sun_elevation, sun_rotation);
  /* Rotation, Sun-disc settings, and intensity are shader parameters, not sky-map inputs. */
  SkyTextureCacheKey cache_key = {
      int(tex->sky_model),
      GPU_SKY_WIDTH,
      GPU_SKY_HEIGHT,
      {sun_elevation, tex->altitude, tex->air_density, tex->aerosol_density, tex->ozone_density}};
  if (SKY_sky_map_async_enabled()) {
    /* Values fed into sky_texture_map_compute and into precompute_sun (via actual_key below) are
     * already normalized here, so the map key, map pixels and SkyLutCache key use identical floats.
     * precompute_sun below still gets continuous sun_elevation for disc position and ray-marches
     * transmittance with exact current densities (no LUT dependency). */
    normalize_sky_map_key(cache_key, sky_game_key_quantization());
  }
  const auto map_precompute_start = std::chrono::steady_clock::now();
  SkyConsumerId consumer_id;
  consumer_id.owner = node->runtime->shader_source_owner_uid;
  consumer_id.tree = node->runtime->shader_source_tree_uid;
  consumer_id.node = node->runtime->shader_source_node_id;
  consumer_id.context[0] = node->runtime->shader_source_context_hash[0];
  consumer_id.context[1] = node->runtime->shader_source_context_hash[1];
  SkyTextureCacheResult map_result = sky_texture_cache_acquire(consumer_id, cache_key);
  const auto map_precompute_end = std::chrono::steady_clock::now();
  if (std::getenv("BGE_SKY_PRECOMPUTE_TRACE")) {
    const std::string material_name = sky_texture_trace_hex(GPU_material_get_name(mat));
    const std::string node_name = sky_texture_trace_hex(node->name);
    std::fprintf(stderr,
                 "BGE_SKY_TRACE_CONTEXT request=%llu material_hex=%s local_node_hex=%s "
                 "owner_uid=%u tree_uid=%u node_id=%d context_hi=%llu context_lo=%llu\n",
                 static_cast<unsigned long long>(map_result.request_id),
                 material_name.c_str(),
                 node_name.c_str(),
                 node->runtime->shader_source_owner_uid,
                 node->runtime->shader_source_tree_uid,
                 node->runtime->shader_source_node_id,
                 static_cast<unsigned long long>(node->runtime->shader_source_context_hash[0]),
                 static_cast<unsigned long long>(node->runtime->shader_source_context_hash[1]));
  }
  if (map_result.report_error) {
    std::fprintf(stderr,
                 "Sky Texture precompute failed: %s\n",
                 map_result.error.c_str());
  }
  if (map_result.forced_sync) {
    std::fprintf(stderr,
                 "Sky Texture map reached the synchronous fallback deadline "
                 "(pending %d ms).\n",
                 map_result.pending_age_ms);
  }
  const int observed_age_ms = std::max(map_result.pending_age_ms,
                                       map_result.completion_age_ms);
  if ((map_result.stale || map_result.forced_sync || map_result.joined_worker) &&
      observed_age_ms > SKY_MAP_CACHE_MAX_STALENESS_MS)
  {
    std::fprintf(stderr,
                 "Sky Texture map staleness limit exceeded: pending %d ms "
                 "(limit %d ms).\n",
                 observed_age_ms,
                 SKY_MAP_CACHE_MAX_STALENESS_MS);
  }
  if (!map_result.pixels) {
    return 0;
  }

  const auto sun_precompute_start = map_precompute_end;
  /* The disc reads the atmosphere (LUT snapshot) of the map generation that is actually
   * presented, which may be a stale fallback. Elevation, size and intensity stay current. */
  float disc_altitude = tex->altitude;
  float disc_air = tex->air_density;
  float disc_aerosol = tex->aerosol_density;
  float disc_ozone = tex->ozone_density;
  if (map_result.actual_key && map_result.actual_key->model == int(tex->sky_model)) {
    disc_altitude = map_result.actual_key->parameters[1];
    disc_air = map_result.actual_key->parameters[2];
    disc_aerosol = map_result.actual_key->parameters[3];
    disc_ozone = map_result.actual_key->parameters[4];
  }
  if (tex->sky_model == SHD_SKY_SINGLE_SCATTERING) {
    SKY_single_scattering_precompute_sun(sun_elevation,
                                         sun_size,
                                         disc_altitude,
                                         disc_air,
                                         disc_aerosol,
                                         pixel_bottom,
                                         pixel_top);
  }
  else {
    SKY_multiple_scattering_precompute_sun(sun_elevation,
                                           sun_size,
                                           disc_altitude,
                                           disc_air,
                                           disc_aerosol,
                                           disc_ozone,
                                           pixel_bottom,
                                           pixel_top);
  }
  const auto sun_precompute_end = std::chrono::steady_clock::now();

  XYZ_to_RGB xyz_to_rgb;
  get_XYZ_to_RGB_for_gpu(&xyz_to_rgb);

  /* To fix pole issue we clamp the v coordinate. */
  GPUSamplerState sampler = {GPU_SAMPLER_FILTERING_LINEAR,
                             GPU_SAMPLER_EXTEND_MODE_REPEAT,
                             GPU_SAMPLER_EXTEND_MODE_EXTEND};
  const auto upload_start = sun_precompute_end;
  float layer;
  float sky_type = (tex->sky_model == SHD_SKY_SINGLE_SCATTERING) ? 0.0f : 1.0f;
  /* A negative angular diameter tells the shader the disc is off.
   * SKY_earth_intersection_angle() returns how far the true horizon dips below the local
   * horizontal at altitude, so the visible sky reaches that negative elevation. */
  const float sun_params[4] = {sun_elevation,
                               tex->sun_disc ? sun_size : -1.0f,
                               tex->sun_intensity,
                               -SKY_earth_intersection_angle(tex->altitude)};
  GPUNodeLink *sky_texture = GPU_image_sky(
      mat, GPU_SKY_WIDTH, GPU_SKY_HEIGHT, map_result.pixels->data(), &layer, sampler);
  if (map_result.actual_key) {
    sky_texture_trace("gpu_submit",
                      map_result.request_id,
                      *map_result.actual_key,
                      !sky_texture ? "builder_failed" :
                      map_result.stale ? "stale_fallback" :
                                         "exact_map",
                      std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - map_result.requested_at)
                          .count(),
                      map_result.map_generation_id,
                      &consumer_id);
  }
  if (profile_sky_precompute) {
    const auto upload_end = std::chrono::steady_clock::now();
    const double map_ms =
        std::chrono::duration<double, std::milli>(map_precompute_end - map_precompute_start)
            .count();
    const double sun_ms =
        std::chrono::duration<double, std::milli>(sun_precompute_end - sun_precompute_start)
            .count();
    const double upload_ms =
        std::chrono::duration<double, std::milli>(upload_end - upload_start).count();
    std::fprintf(stderr,
                 "BGE_SKY_PRECOMPUTE hit=%d stale=%d age_ms=%.1f sync=%d "
                 "pending_ms=%d map=%.3f sun=%.3f upload=%.3f joined=%d completion_ms=%d\n",
                 map_result.cache_hit ? 1 : 0,
                 map_result.stale ? 1 : 0,
                 map_result.stale_age_ms,
                 map_result.forced_sync ? 1 : 0,
                 map_result.pending_age_ms,
                 map_ms,
                 sun_ms,
                 upload_ms,
                 map_result.joined_worker ? 1 : 0,
                 map_result.completion_age_ms);
  }
  return GPU_stack_link(mat,
                        node,
                        "node_tex_sky_nishita",
                        in,
                        out,
                        GPU_constant(&sky_type),
                        GPU_uniform(&sun_rotation),
                        GPU_uniform(xyz_to_rgb.r),
                        GPU_uniform(xyz_to_rgb.g),
                        GPU_uniform(xyz_to_rgb.b),
                        GPU_uniform(pixel_bottom),
                        GPU_uniform(pixel_top),
                        GPU_uniform(sun_params),
                        sky_texture,
                        GPU_constant(&layer));
}

static void node_shader_update_sky(bNodeTree *ntree, bNode *node)
{
  bNodeSocket *sockVector = bke::node_find_socket(*node, SOCK_IN, "Vector"_ustr);

  NodeTexSky *tex = static_cast<NodeTexSky *>(node->storage);
  bke::node_set_socket_availability(
      *ntree,
      *sockVector,
      !(ELEM(tex->sky_model, SHD_SKY_SINGLE_SCATTERING, SHD_SKY_MULTIPLE_SCATTERING) &&
        tex->sun_disc == 1));
}

static void node_gather_link_searches(GatherLinkSearchOpParams &params)
{
  const NodeDeclaration &declaration = *params.node_type().static_declaration;
  if (params.in_out() == SOCK_OUT) {
    search_link_ops_for_declarations(params, declaration.outputs);
    return;
  }
  if (params.node_tree().typeinfo->validate_link(params.other_socket().type, SOCK_FLOAT)) {
    params.add_item(IFACE_("Vector"), [](LinkSearchOpParams &params) {
      bNode &node = params.add_node("ShaderNodeTexSky"_ustr);
      NodeTexSky *tex = static_cast<NodeTexSky *>(node.storage);
      tex->sun_disc = false;
      params.update_and_connect_available_socket(node, "Vector"_ustr);
    });
  }
}

}  // namespace nodes::node_shader_tex_sky_cc

/* node type definition */
void register_node_type_sh_tex_sky()
{
  namespace file_ns = nodes::node_shader_tex_sky_cc;

  static bke::bNodeType ntype;

  sh_node_type_base(&ntype, "ShaderNodeTexSky"_ustr, SH_NODE_TEX_SKY);
  ntype.ui_name = "Sky Texture";
  ntype.ui_description = "Generate a procedural sky texture";
  ntype.enum_name_legacy = "TEX_SKY";
  ntype.nclass = NODE_CLASS_TEXTURE;
  ntype.declare = file_ns::node_declare;
  ntype.draw_buttons = file_ns::node_shader_buts_tex_sky;
  ntype.default_width = bke::NodeWidth::_160;
  ntype.initfunc = file_ns::node_shader_init_tex_sky;
  bke::node_type_storage(ntype,
                         "NodeTexSky",
                         node_free_standard_storage<NodeTexSky>,
                         node_copy_standard_storage<NodeTexSky>);
  ntype.gpu_fn = file_ns::node_shader_gpu_tex_sky;
  ntype.updatefunc = file_ns::node_shader_update_sky;
  ntype.gather_link_search_ops = file_ns::node_gather_link_searches;

  bke::node_register_type(ntype);
}

}  // namespace blender
