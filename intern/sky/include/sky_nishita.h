/* SPDX-FileCopyrightText: 2020-2025 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup intern_sky_modal
 */

#pragma once

#include <cstdint>

inline constexpr int SKY_MAP_CACHE_MAX_STALENESS_MS = 500;
inline constexpr int SKY_MAP_CACHE_SYNC_MARGIN_MS = 250;
inline constexpr int SKY_MAP_CACHE_DEADLINE_RETRY_MS = 100;
inline constexpr int SKY_MAP_CACHE_SYNC_DEADLINE_MS =
    SKY_MAP_CACHE_MAX_STALENESS_MS - SKY_MAP_CACHE_SYNC_MARGIN_MS;

void SKY_sky_map_async_acquire();
void SKY_sky_map_async_release();
bool SKY_sky_map_async_enabled();
/**
 * Per-owner (World session UID) state. The owner is the ID that owns the node tree containing the
 * consumer; UID 0 means unknown and never participates in asynchronous scheduling.
 * Thread safe. The pending clock holds a steady-clock timestamp in ns (0 when none).
 */
uint64_t SKY_sky_map_owner_generation_get(uint32_t owner);
void SKY_sky_map_owner_generation_advance(uint32_t owner);
void SKY_sky_map_owner_pending_set(uint32_t owner, int64_t since_steady_ns);
int SKY_sky_map_owner_pending_age_ms(uint32_t owner);
/** Consumers created under an older epoch of their owner are discarded by the scheduler. */
uint32_t SKY_sky_map_owner_epoch_get(uint32_t owner);
/** Invalidate consumer state of an owner (scene teardown/switch); also wakes its observers. */
void SKY_sky_map_owner_invalidate(uint32_t owner);

void SKY_single_scattering_precompute_texture(float *pixels,
                                              int stride,
                                              int width,
                                              int height,
                                              float sun_elevation,
                                              float altitude,
                                              float air_density,
                                              float aerosol_density,
                                              float ozone_density);

void SKY_single_scattering_precompute_sun(float sun_elevation,
                                          float angular_diameter,
                                          float altitude,
                                          float air_density,
                                          float aerosol_density,
                                          float r_pixel_bottom[3],
                                          float r_pixel_top[3]);

void SKY_multiple_scattering_precompute_texture(float *pixels,
                                                int stride,
                                                int width,
                                                int height,
                                                float sun_elevation,
                                                float altitude,
                                                float air_density,
                                                float aerosol_density,
                                                float ozone_density);

void SKY_multiple_scattering_precompute_sun(float sun_elevation,
                                            float angular_diameter,
                                            float altitude,
                                            float air_density,
                                            float aerosol_density,
                                            float ozone_density,
                                            float r_pixel_bottom[3],
                                            float r_pixel_top[3]);

float SKY_earth_intersection_angle(float altitude);

/**
 * Multiple scattering LUT snapshots are immutable and cached by exact (bitwise) densities in a
 * thread safe, bounded, single-flight cache. These are diagnostics for tests and teardown:
 * the number of LUT snapshots built since process start, and dropping the cached snapshots.
 */
uint64_t SKY_multiple_scattering_lut_build_count();
void SKY_multiple_scattering_lut_cache_clear();
