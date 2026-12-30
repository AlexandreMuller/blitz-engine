/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/**
 * Shadow denoising pipeline (UPBGE).
 *
 * Denoises the shadow sampling noise present in the deferred direct radiance buffers.
 * The pipeline is independent from the TAA/film accumulation and runs right after the deferred
 * light evaluation, before the combine pass:
 *
 * SVGF-lite pipeline (Schied et al., 2017), two passes:
 *
 * - temporal_main: Reprojects the previous frame accumulation using per-pixel velocity
 *   (object + camera motion) and the reconstructed scene depth. History taps are validated
 *   individually (bounds + stored depth), which provides disocclusion detection. The reprojected
 *   history is clamped to the current frame 3x3 neighborhood to avoid ghosting, then blended
 *   with the new noisy radiance using an adaptive factor driven by the accumulated history
 *   length. Alongside the radiance, the temporal pass accumulates the first and second
 *   luminance moments (m1, m2) and the history length: the accumulated variance is the natural
 *   noise gate for the spatial filter. While the history is still short (len < 4), the moments
 *   are augmented with a spatial 3x3 estimate from the current frame so the filter is active
 *   from the first frames. When light direction jitter is off, a 5x5 mean-shift detector lowers
 *   history length/blend on lighting changes (moving occluder or light) to avoid lag blotches.
 *   Two persistent ping-pong history texture arrays are kept (one layer
 *   per closure bin): radiance + view depth, and moments + history length.
 *
 * - atrous_main: Variance-guided a-trous filter. Four iterations with strides 1/2/4/8
 *   (footprint ~30px, enough for the low-frequency penumbra grain), each a 3x3 kernel with
 *   edge-stopping weights: planar depth + normal (geometric discontinuities) and an
 *   exponential luminance weight scaled by the local standard deviation
 *   (w = exp(-|lum_c - lum_s| / (sigma + eps))). Where the variance is ~0 (full light, umbra,
 *   clean highlights) the filter is inert by construction; where it is high (penumbra) it
 *   filters at the matching scale. Clean pixels (sigma below epsilon) keep their value without
 *   iterating. The iterations ping-pong through scratch buffers and the last one encodes the
 *   result back into the direct radiance buffers that the combine pass reads.
 *
 * Penumbra mask + tile compaction + indirect dispatch:
 * - light_eval_frag writes the aggregate shadow visibility to an R8 texture;
 * - tile_classify flags 8x8 tiles containing penumbra noise (partial visibility or mixed
 *   shadowed/lit samples for 1-spp binary shadows) into a noisy tile mask;
 * - tile_compact builds one tile coordinate list + DispatchCommand for the 3x3 dilation D1 of
 *   noisy tiles plus the D1 mask texture. Both temporal_main and atrous_main run on D1, so every
 *   noisy-tile pixel has all of its taps (up to 8px away) reading buffers written this frame and
 *   every pixel in D1 receives the filtered result (no raw 1-spp seams at noisy-tile borders).
 *   Clean tiles outside D1 are never dispatched and keep their exact unfiltered radiance.
 *
 * The whole pipeline is only enabled when Scene.eevee.shadow_use_denoise is set and the SPFD
 * soft shadow path is disabled.
 */

#pragma once

#include "draw_command_shared.hh"
#include "draw_view.bsl.hh"
#include "eevee_closure.bsl.hh"
#include "eevee_colorspace_lib.bsl.hh"
#include "eevee_defines.hh"
#include "eevee_filter.bsl.hh"
#include "eevee_gbuffer_read.bsl.hh"
#include "eevee_reverse_z_lib.bsl.hh"
#include "eevee_velocity.bsl.hh"
#include "gpu_shader_math_base.bsl.hh"
#include "gpu_shader_math_safe.bsl.hh"
#include "gpu_shader_shared_exponent.bsl.hh"
#include "gpu_shader_utildefines.bsl.hh"

namespace eevee::shadow::denoise {

#define SHADOW_DENOISE_GROUP_SIZE 8

/* Rec. 709 luma coefficients. */
float luminance(float3 c)
{
  return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

/* From top left in clockwise order. Same convention as the ray-tracing denoiser. */
float4 bilinear_weights_from_subpixel_coord(float2 co)
{
  float4 weights;
  weights.x = (1.0f - co.x) * co.y;
  weights.y = co.x * co.y;
  weights.z = co.x * (1.0f - co.y);
  weights.w = (1.0f - co.x) * (1.0f - co.y);
  return weights;
}

struct TileClassify {
  [[sampler(0)]] sampler2D shadow_visibility_tx;
  [[image(0, write, UINT_8)]] uimage2D out_tile_mask_img;

  [[shared]] uint tile_vis_flags;
};

/**
 * Reduces the per-pixel shadow visibility into an 8x8 tile mask of noisy penumbra tiles.
 * A tile is noisy if it contains partially occluded visibility or mixes shadowed (vis < 0.5)
 * and lit (vis > 0.5) surface pixels. Mixing 0/1 samples inside a tile catches binary 1-spp
 * penumbras of any orientation and width (no cross-offset sampling blind spots). Full light
 * and umbra interiors have uniform visibility and stay unflagged.
 */
[[compute, local_size(SHADOW_DENOISE_GROUP_SIZE, SHADOW_DENOISE_GROUP_SIZE)]]
void tile_classify([[resource_table]] TileClassify &srt,
                   [[resource_table]] const gbuffer::Reader &reader,
                   [[work_group_id]] const uint3 group_id,
                   [[local_invocation_id]] const uint3 local_id,
                   [[local_invocation_index]] const uint local_index)
{
  if (local_index == 0u) {
    srt.tile_vis_flags = 0u;
  }

  barrier();

  int2 texel = int2(group_id.xy) * SHADOW_DENOISE_GROUP_SIZE + int2(local_id.xy);
  if (in_texture_range(texel, srt.shadow_visibility_tx) &&
      reader.read_header(texel).closure_len() > 0)
  {
    float vis = texelFetch(srt.shadow_visibility_tx, texel, 0).r;
    uint flags = 0u;
    if (vis > 0.01f && vis < 0.99f) {
      flags = 4u;
    }
    if (vis < 0.5f) {
      flags |= 1u;
    }
    else {
      flags |= 2u;
    }
    atomicOr(srt.tile_vis_flags, flags);
  }

  barrier();

  if (local_index == 0u) {
    uint flags = srt.tile_vis_flags;
    uint is_noisy = (((flags & 3u) == 3u) || (flags & 4u) != 0u) ? 1u : 0u;
    imageStore(srt.out_tile_mask_img, int2(group_id.xy), uint4(is_noisy, 0u, 0u, 0u));
  }
}

struct TileCompact {
  [[storage(0, read_write)]] DispatchCommand &dispatch_buf;

  [[storage(1, write)]] uint (&tiles_buf)[];

  [[image(0, read, UINT_8)]] uimage2D in_tile_mask_img;
  [[image(1, write, UINT_8)]] uimage2D out_filter_mask_img;
};

/**
 * Compacts the 3x3 neighborhood of noisy tiles (dilated tile set D1) into a single tile list
 * + indirect dispatch args shared by temporal and a-trous, and writes the D1 mask texture.
 * Every pixel in a noisy tile (M) is at least 8px inside D1, so all of its a-trous taps
 * (max offset 8px for strides 1/2/4/8) land inside D1: scratch taps inside D1 are always
 * initialized this frame, and a-trous writes the denoised result across the whole halo D1
 * instead of leaving raw 1-spp pixels next to filtered tiles.
 * Dispatched with 1 thread per tile (local_size 8x8 over ceil(tiles_extent / 8)).
 */
[[compute, local_size(SHADOW_DENOISE_GROUP_SIZE, SHADOW_DENOISE_GROUP_SIZE)]]
void tile_compact([[resource_table]] TileCompact &srt,
                  [[global_invocation_id]] const uint3 global_id)
{
  int2 tile = int2(global_id.xy);

  if (all(equal(tile, int2(0)))) {
    /* Same Windows/Intel atomics workaround as raytracing::tile_compact (Ref #124060). */
#if (defined(GPU_INTEL) && defined(OS_WIN)) || defined(GLSL_CPP_STUBS)
    atomicExchange(srt.dispatch_buf.num_groups_y, 1u);
    atomicExchange(srt.dispatch_buf.num_groups_z, 1u);
#else
    srt.dispatch_buf.num_groups_y = 1u;
    srt.dispatch_buf.num_groups_z = 1u;
#endif
  }

  if (!in_image_range(tile, srt.in_tile_mask_img)) {
    return;
  }

  bool near_noisy = false;
  for (int y = -1; y <= 1; y++) {
    for (int x = -1; x <= 1; x++) {
      int2 adj = tile + int2(x, y);
      if (in_image_range(adj, srt.in_tile_mask_img)) {
        if (imageLoad(srt.in_tile_mask_img, adj).r != 0u) {
          near_noisy = true;
        }
      }
    }
  }

  imageStore(srt.out_filter_mask_img, tile, uint4(near_noisy ? 1u : 0u, 0u, 0u, 0u));

  if (near_noisy) {
    uint tile_index = atomicAdd(srt.dispatch_buf.num_groups_x, 1u);
    srt.tiles_buf[tile_index] = packUvec2x16(uint2(tile));
  }
}

struct DenoiseTemporal {
  [[specialization_constant(1)]] int closure_count;
  /* True when light directions are jittered per frame (global shadow jitter enabled):
   * frame-to-frame radiance changes are then random sampling, not scene lighting motion,
   * so temporal accumulation runs with its regular blend without the change detector. */
  [[specialization_constant(4)]] bool light_dir_jitter;

  [[storage(0, read)]] uint (&tiles_coord_buf)[];

  /* Full direct radiance array (one layer per active bin), fetched by bin layer directly. */
  [[sampler(0)]] usampler2DArray direct_radiance_txs;
  [[sampler(3)]] sampler2DDepth depth_tx;
  [[sampler(4)]] sampler2D vector_tx;
  [[sampler(5)]] sampler2DArray history_tx;
  /* Moments history: R = m1 (luminance), G = m2 (luminance squared), B = history length.
   * A history length of 0 tags invalidated history (never written or no surface data). */
  [[sampler(6)]] sampler2DArray history_moments_tx;

  [[image(0, write, SFLOAT_16_16_16_16)]] image2DArray out_history_img;
  [[image(1, write, SFLOAT_16_16_16_16)]] image2DArray out_history_moments_img;

  [[resource_table]] CameraVelocity camera;

  float3 load_radiance_direct(int2 texel, int bin) const
  {
    uint data = texelFetch(direct_radiance_txs, int3(texel, bin), 0).r;
    return rgb9e5_decode(data);
  }

  /**
   * Sample one history tap. Returns accumulated radiance in rgb and sample weight in a.
   * A tap is rejected (weight 0) if it is out of bounds, was invalidated, or fails the depth
   * consistency check (disocclusion detection).
   */
  float4 history_tap(int2 tap_texel, int bin, float tap_weight, float scene_z) const
  {
    if (tap_weight <= 0.0f) {
      return float4(0.0f);
    }
    if (!in_texture_range(tap_texel, history_tx)) {
      return float4(0.0f);
    }
    float4 tap = texelFetch(history_tx, int3(tap_texel, bin), 0);
    /* Alpha == 0 tags invalidated history (never written or no surface data). */
    if (tap.a == 0.0f) {
      return float4(0.0f);
    }
    /* Depth consistency check: reject taps belonging to a different surface (disocclusion). */
    float depth_threshold = max(0.05f * abs(scene_z), 1e-3f);
    if (abs(tap.a - scene_z) > depth_threshold) {
      return float4(0.0f);
    }
    return float4(tap.rgb * tap_weight, tap_weight);
  }

  /**
   * Sample one history moments tap. Returns (m1, m2, len) and (0, 0, 0) if out of bounds or
   * invalidated. Consistency (depth) validation is applied by the caller through the weight
   * of the matching radiance history tap.
   */
  float4 history_moments_tap(int2 tap_texel, int bin) const
  {
    if (!in_texture_range(tap_texel, history_moments_tx)) {
      return float4(0.0f);
    }
    float4 tap = texelFetch(history_moments_tx, int3(tap_texel, bin), 0);
    if (tap.b == 0.0f) {
      return float4(0.0f);
    }
    return tap;
  }
};

/**
 * Temporal reprojection and accumulation of the direct (shadowed) radiance.
 *
 * Dispatched indirectly over the compacted temporal tile list (8x8 workgroup per tile).
 * Runs once for all closure bins (specialized by closure_count).
 *
 * Input: Noisy direct radiance, depth, velocity, persistent history.
 * Output: New history (accumulated radiance + view depth).
 */
[[compute, local_size(SHADOW_DENOISE_GROUP_SIZE, SHADOW_DENOISE_GROUP_SIZE)]]
void temporal_main([[resource_table]] DenoiseTemporal &srt,
                   [[resource_table]] const draw::View &views,
                   [[resource_table]] const gbuffer::Reader &reader,
                   [[work_group_id]] const uint3 work_group,
                   [[local_invocation_id]] const uint3 local_id)
{
  uint2 tile_co = unpackUvec2x16(srt.tiles_coord_buf[work_group.x]);
  int2 texel = int2(local_id.xy + tile_co * uint(SHADOW_DENOISE_GROUP_SIZE));
  if (!in_image_range(texel, srt.out_history_img)) {
    return;
  }

  const ViewMatrices view = views.get(0);
  [[resource_table]] const CameraVelocity &cam_vel = srt.camera;

  float2 extent = float2(imageSize(srt.out_history_img).xy);
  float2 uv = (float2(texel) + 0.5f) / extent;

  float depth = reverse_z::read(texelFetch(srt.depth_tx, texel, 0).r);
  float scene_z = view.point_screen_to_view(float3(uv, depth)).z;

  /* Reprojection using per-pixel velocity (object + camera motion). UV space motion. */
  float4 motion = cam_vel.resolve_local(views, srt.vector_tx, texel, depth);
  float2 history_co = (float2(texel) + 0.5f) + motion.xy * extent;
  float velocity_px = length(motion.xy * extent);

  /* Bilinear history sampling setup. */
  float2 history_texel = history_co - 0.5f;
  float2 round_co = floor(history_texel);
  float2 fract_co = history_texel - round_co;
  float4 bilinear_weights = bilinear_weights_from_subpixel_coord(fract_co);
  int2 base_texel = int2(round_co);

  for (int bin = 0; bin < 3; bin++) [[unroll]] {
    /* NOTE: Do not use [[static_branch]] here. The unroll + static_branch combination is
     * mishandled by the shader translator and eats the loop body. The condition is a
     * specialization constant, so the GLSL compiler folds it statically anyway. */
    if (bin < srt.closure_count) {
      int3 out_texel = int3(texel, bin);

      BsdfClosure closure = reader.read_bin(texel, uchar(bin));
      if (closure.type == CLOSURE_NONE_ID) {
        /* No surface data for this bin: invalidate the history so stale data is never reused. */
        imageStore(srt.out_history_img, out_texel, float4(0.0f));
        imageStore(srt.out_history_moments_img, out_texel, float4(0.0f));
      }
      else {
        float3 in_radiance = colorspace::safe_color(srt.load_radiance_direct(texel, bin));

        /* Current frame 3x3 neighborhood statistics in YCoCg for history clamping
         * (mean +/- stddev instead of raw RGB min/max, which is inflated by noisy outliers).
         * Luminance moments (m1, m2) are also used for the spatial variance estimate while
         * history length < 4 and for lighting-change detection. */
        float3 in_radiance_ycocg = colorspace::YCoCg_from_scene_linear(in_radiance);
        float3 y_mean = in_radiance_ycocg;
        float3 y_moment = in_radiance_ycocg * in_radiance_ycocg;
        float y_count = 1.0f;

        float neighbor_m1 = luminance(in_radiance);
        float neighbor_m2 = neighbor_m1 * neighbor_m1;
        float neighbor_count = 1.0f;

        for (int y = -1; y <= 1; y++) {
          for (int x = -1; x <= 1; x++) {
            if (x == 0 && y == 0) {
              continue;
            }
            int2 sample_texel = texel + int2(x, y);
            if (!in_texture_range(sample_texel, srt.direct_radiance_txs)) {
              continue;
            }
            if (reader.read_bin(sample_texel, uchar(bin)).type == CLOSURE_NONE_ID) {
              continue;
            }

            float3 neighbor_radiance = colorspace::safe_color(
                srt.load_radiance_direct(sample_texel, bin));
            float3 neighbor_ycocg = colorspace::YCoCg_from_scene_linear(neighbor_radiance);
            y_mean += neighbor_ycocg;
            y_moment += neighbor_ycocg * neighbor_ycocg;
            y_count += 1.0f;

            float radiance_lum = luminance(neighbor_radiance);
            neighbor_m1 += radiance_lum;
            neighbor_m2 += radiance_lum * radiance_lum;
            neighbor_count += 1.0f;
          }
        }

        y_mean *= safe_rcp(y_count);
        /* Clamp variance at 0 before sqrt: max(0, E[x^2] - E[x]^2) avoids turning
         * negative float32 cancellation on bright HDR values into fake variance. */
        float3 y_variance = max(y_moment * safe_rcp(y_count) - y_mean * y_mean, float3(0.0f));
        /* Minimum deviation of 5% of local magnitude prevents history lock-in on
         * perfectly clean highlights while keeping numeric noise out of the box. */
        float3 y_deviation = max(sqrt(y_variance), max(float3(1e-4f), abs(y_mean) * 0.05f));
        float3 clamp_min_ycocg = y_mean - y_deviation * 0.75f;
        float3 clamp_max_ycocg = y_mean + y_deviation * 0.75f;

        /* Gather and validate the 4 bilinear history taps (disocclusion detection). */
        float4 h_01 = srt.history_tap(base_texel + int2(0, 1), bin, bilinear_weights.x, scene_z);
        float4 h_11 = srt.history_tap(base_texel + int2(1, 1), bin, bilinear_weights.y, scene_z);
        float4 h_10 = srt.history_tap(base_texel + int2(1, 0), bin, bilinear_weights.z, scene_z);
        float4 h_00 = srt.history_tap(base_texel + int2(0, 0), bin, bilinear_weights.w, scene_z);
        float4 history = h_01 + h_11 + h_10 + h_00;

        /* Moments taps, weighted by the matching radiance tap validation. */
        float4 moments = srt.history_moments_tap(base_texel + int2(0, 1), bin) * h_01.a;
        moments += srt.history_moments_tap(base_texel + int2(1, 1), bin) * h_11.a;
        moments += srt.history_moments_tap(base_texel + int2(1, 0), bin) * h_10.a;
        moments += srt.history_moments_tap(base_texel + int2(0, 0), bin) * h_00.a;

        float cur_lum = luminance(in_radiance);
        float cur_m1 = cur_lum;
        float cur_m2 = cur_lum * cur_lum;

        float len = 1.0f;
        float3 out_radiance = in_radiance;
        float out_m1 = cur_m1;
        float out_m2 = cur_m2;

        if (history.w > 1e-3f) {
          /* Reprojected history is stored in linear RGB. Convert to YCoCg, clamp to the
           * local mean +/- deviation box, then convert back. safe_color guards against
           * negative RGB produced by chroma (Co/Cg) clamping near saturated colors. */
          float3 hist_radiance = history.rgb / history.w;
          float3 history_ycocg = colorspace::YCoCg_from_scene_linear(hist_radiance);
          history_ycocg = clamp(history_ycocg, clamp_min_ycocg, clamp_max_ycocg);
          float3 history_radiance = colorspace::safe_color(
              colorspace::scene_linear_from_YCoCg(history_ycocg));

          /* Adaptive accumulation driven by the history length (capped at 64 frames),
           * reduced on fast motion to limit smearing. */
          float raw_len = min(moments.b / history.w + 1.0f, 64.0f);
          float blend = min(1.0f - 1.0f / raw_len, 0.9f);
          blend *= 1.0f - saturate(velocity_px * 0.02f);
          float conf = 1.0f;

          /* Lighting/shadow change detection: an occluder or light moving changes radiance
           * at ground pixels whose surface depth/velocity are unchanged. Comparing a 5x5
           * current mean (25 samples) against the reprojected history mean gives a stable,
           * spatially coherent z-score when weighted by the expected variance of the
           * difference (spatial mean variance + steady-state EMA variance of the history
           * mean). z <= 2.5 keeps full accumulation on static penumbra noise; z -> 5 drops
           * blend and history length so spatial filtering takes over the new lighting. */
          if (!srt.light_dir_jitter) {
            float sum_lum5 = cur_lum;
            float sum_l2_5 = cur_lum * cur_lum;
            for (int y = -2; y <= 2; y++) {
              for (int x = -2; x <= 2; x++) {
                if (x == 0 && y == 0) {
                  continue;
                }
                int2 st = texel + int2(x, y);
                if (!in_texture_range(st, srt.direct_radiance_txs)) {
                  continue;
                }
                float l = luminance(colorspace::safe_color(srt.load_radiance_direct(st, bin)));
                sum_lum5 += l;
                sum_l2_5 += l * l;
              }
            }
            float n5 = 25.0f;
            float mean5 = sum_lum5 * safe_rcp(n5);
            float var5 = max(sum_l2_5 * safe_rcp(n5) - mean5 * mean5, 0.0f);

            float hist_m1 = moments.r * safe_rcp(history.w);
            float hist_m2 = moments.g * safe_rcp(history.w);
            float hist_var = max(hist_m2 - hist_m1 * hist_m1, 0.0f);
            float ema_var_factor = (1.0f - blend) * safe_rcp(1.0f + blend);
            float floor_var = 0.02f * max(hist_m1, mean5) + 1e-4f;
            float var_diff = var5 * safe_rcp(n5) + hist_var * ema_var_factor + floor_var * floor_var;
            float z = abs(hist_m1 - mean5) * safe_rcp(sqrt(var_diff));
            conf = saturate(1.0f - (z - 2.0f) * 0.4f);
          }

          len = 1.0f + (raw_len - 1.0f) * conf;
          blend *= conf;
          out_radiance = mix(in_radiance, history_radiance, blend);
          out_m1 = mix(cur_m1, moments.r / history.w, blend);
          out_m2 = mix(cur_m2, moments.g / history.w, blend);
        }

        /* While the temporal history is still short, augment the moments with the spatial
         * estimate so the variance (and thus the spatial filter) is meaningful right after
         * boot or disocclusion. */
        if (len < 4.0f) {
          float neighbor_count_inv = safe_rcp(neighbor_count);
          float spatial_weight = (4.0f - len) * 0.25f;
          out_m1 = mix(out_m1, neighbor_m1 * neighbor_count_inv, spatial_weight);
          out_m2 = mix(out_m2, neighbor_m2 * neighbor_count_inv, spatial_weight);
        }

        /* Feedback for the next frame. Alpha stores the view depth for disocclusion checks. */
        imageStore(srt.out_history_img, out_texel, float4(out_radiance, scene_z));
        /* Moments feedback: m1, m2 and the history length (0 would invalidate the tap). */
        imageStore(srt.out_history_moments_img, out_texel, float4(out_m1, out_m2, len, 0.0f));
      }
    }
  }
}

struct DenoiseAtrous {
  [[specialization_constant(1)]] int closure_count;
  /* Sampling stride of this iteration: 1, 2, 4 or 8 (footprint ~30px after 4 iterations). */
  [[specialization_constant(2)]] int atrous_stride;
  /* Last iteration: encode the result into the direct radiance buffers instead of the scratch. */
  [[specialization_constant(3)]] bool atrous_final;

  [[storage(0, read)]] uint (&tiles_coord_buf)[];

  /* Input radiance. RGB = radiance, A = variance (only valid from the second iteration on;
   * on the first iteration the variance comes from the moments texture). */
  [[sampler(0)]] sampler2DArray in_radiance_tx;
  /* Moments history (first iteration only): R = m1, G = m2, B = history length. */
  [[sampler(1)]] sampler2DArray in_moments_tx;
  [[sampler(2)]] sampler2DDepth depth_tx;

  /* Full direct radiance array (one layer per active bin). */
  [[image(0, read_write, DEFERRED_RADIANCE_FORMAT)]] uimage2DArray direct_radiance_img;
  /* Scratch output for the non-final iterations (ping-ponged by the caller). */
  [[image(1, write, SFLOAT_16_16_16_16)]] image2DArray out_scratch_img;
  /* Dilated tile mask D1: scratch is only written inside these tiles, so iterations reading
   * the scratch must not gather taps from outside them. */
  [[image(2, read, UINT_8)]] uimage2D in_tile_mask_img;

  void store_radiance_direct(int2 texel, int bin, float3 radiance)
  {
    uint data = rgb9e5_encode(radiance);
    imageStore(direct_radiance_img, int3(texel, bin), uint4(data));
  }
};

/**
 * One iteration of the variance-guided a-trous filter over the accumulated radiance.
 *
 * Dispatched indirectly over the compacted dilated tile list (D1), once per stride
 * (1/2/4/8). Runs once for all closure bins (specialized by closure_count). The final
 * iteration writes the denoised radiance back into the direct radiance buffers read by the
 * combine pass for every surface pixel in D1 (so pixels between noisy tiles receive the
 * temporally accumulated result instead of raw 1-spp noise); the others write radiance +
 * filtered variance into the scratch buffer (written on all D1 tiles). Taps outside D1 are
 * skipped for scratch iterations since scratch outside D1 is never written this frame.
 */
[[compute, local_size(SHADOW_DENOISE_GROUP_SIZE, SHADOW_DENOISE_GROUP_SIZE)]]
void atrous_main([[resource_table]] DenoiseAtrous &srt,
                 [[resource_table]] const draw::View &views,
                 [[resource_table]] const gbuffer::Reader &reader,
                 [[work_group_id]] const uint3 work_group,
                 [[local_invocation_id]] const uint3 local_id)
{
  uint2 tile_co = unpackUvec2x16(srt.tiles_coord_buf[work_group.x]);
  int2 texel = int2(local_id.xy + tile_co * uint(SHADOW_DENOISE_GROUP_SIZE));
  if (!in_image_range(texel, srt.out_scratch_img)) {
    return;
  }

  const ViewMatrices view = views.get(0);
  float2 extent_inv = 1.0f / float2(textureSize(srt.depth_tx, 0).xy);

  for (int bin = 0; bin < 3; bin++) [[unroll]] {
    /* NOTE: Do not use [[static_branch]] here. See temporal_main. */
    if (bin < srt.closure_count) {
      BsdfClosure center_closure = reader.read_bin(texel, uchar(bin));
      /* NOTE: Do not use `continue` here: the unrolled loop body is straight-line code in
       * the generated GLSL and the translator rejects it. */
      if (center_closure.type != CLOSURE_NONE_ID) {
        int3 in_texel = int3(texel, bin);
        float4 center_data = texelFetch(srt.in_radiance_tx, in_texel, 0);
        float3 center_radiance = colorspace::safe_color(center_data.rgb);

        /* Variance of the accumulated signal. On the first iteration it is derived from the
         * luminance moments accumulated by the temporal pass (unbiased estimator); on later
         * iterations it is filtered along with the radiance (alpha channel). */
        float variance = 0.0f;
        if (srt.atrous_stride == 1) {
          float4 moments = texelFetch(srt.in_moments_tx, in_texel, 0);
          float len = max(moments.b, 1.0f);
          float unbiased = len / max(len - 1.0f, 1.0f);
          variance = max(moments.g - moments.r * moments.r, 0.0f) * unbiased;
        }
        else {
          variance = max(center_data.a, 0.0f);
        }

        float3 out_radiance = center_radiance;
        float out_variance = variance;

        float center_depth = reverse_z::read(texelFetch(srt.depth_tx, texel, 0).r);
        float2 center_uv = (float2(texel) + 0.5f) * extent_inv;
        float3 center_P = view.point_screen_to_world(float3(center_uv, center_depth));
        float3 center_N = center_closure.N;
        float center_lum = luminance(center_radiance);
        float sigma = sqrt(variance);

        float3 accum_radiance = center_radiance;
        float accum_variance = variance;
        float weight_accum = 1.0f;

        for (int y = -1; y <= 1; y++) {
          for (int x = -1; x <= 1; x++) {
            if (x == 0 && y == 0) {
              continue;
            }
            /* Discretized 3x3 gaussian kernel: edges weight 0.2, corners 0.05, center 1. */
            float kernel_weight = (x * y == 0) ? 0.2f : 0.05f;
            int2 sample_texel = texel + int2(x, y) * srt.atrous_stride;
            if (!in_texture_range(sample_texel, srt.depth_tx)) {
              continue;
            }
            if (srt.atrous_stride != 1) {
              /* Scratch is only written inside the dilated tile set D1. Pixels inside noisy
               * tiles M have all their taps (max offset 8px) inside D1 by construction. */
              int2 sample_tile = sample_texel / SHADOW_DENOISE_GROUP_SIZE;
              if (imageLoad(srt.in_tile_mask_img, sample_tile).r == 0u) {
                continue;
              }
            }
            float sample_depth = reverse_z::read(texelFetch(srt.depth_tx, sample_texel, 0).r);
            if (sample_depth == 1.0f) {
              /* Background. */
              continue;
            }
            BsdfClosure sample_closure = reader.read_bin(sample_texel, uchar(bin));
            if (sample_closure.type == CLOSURE_NONE_ID) {
              continue;
            }
            int3 sample_layer_texel = int3(sample_texel, bin);
            float4 sample_data = texelFetch(srt.in_radiance_tx, sample_layer_texel, 0);
            float3 sample_radiance = colorspace::safe_color(sample_data.rgb);

            float2 sample_uv = (float2(sample_texel) + 0.5f) * extent_inv;
            float3 sample_P = view.point_screen_to_world(float3(sample_uv, sample_depth));

            float depth_weight = filters::planar_weight(center_N, center_P, sample_P, 10000.0f);
            float normal_weight = filters::angle_weight(center_N, sample_closure.N);
            /* Exponential luminance weight scaled by the local standard deviation (SVGF
             * phi factor k = 2): where the variance is ~0 the weight collapses and the
             * filter is inert, preserving clean highlights by construction; where the
             * variance is high, k > 1 lets the two clusters of binary shadow noise mix. */
            float sample_lum = luminance(sample_radiance);
            float lum_weight = exp(-abs(center_lum - sample_lum) / (sigma * 2.0f + 1e-4f));
            float weight = kernel_weight * depth_weight * normal_weight * lum_weight;

            float sample_variance = 0.0f;
            if (srt.atrous_stride == 1) {
              float4 sample_moments = texelFetch(srt.in_moments_tx, sample_layer_texel, 0);
              float sample_len = max(sample_moments.b, 1.0f);
              float sample_unbiased = sample_len / max(sample_len - 1.0f, 1.0f);
              sample_variance = max(sample_moments.g - sample_moments.r * sample_moments.r, 0.0f) *
                                sample_unbiased;
            }
            else {
              sample_variance = max(sample_data.a, 0.0f);
            }

            accum_radiance += sample_radiance * weight;
            accum_variance += sample_variance * weight;
            weight_accum += weight;
          }
        }

        float weight_accum_inv = safe_rcp(weight_accum);
        out_radiance = accum_radiance * weight_accum_inv;
        out_variance = accum_variance * weight_accum_inv;

        if (srt.atrous_final) {
          srt.store_radiance_direct(texel, bin, out_radiance);
        }
        else {
          imageStore(srt.out_scratch_img, in_texel, float4(out_radiance, out_variance));
        }
      }
    }
  }
}

PipelineCompute temporal(temporal_main);
PipelineCompute atrous(atrous_main);

}  // namespace eevee::shadow::denoise

PipelineCompute eevee_shadow_denoise_tile_classify(eevee::shadow::denoise::tile_classify);
PipelineCompute eevee_shadow_denoise_tile_compact(eevee::shadow::denoise::tile_compact);
