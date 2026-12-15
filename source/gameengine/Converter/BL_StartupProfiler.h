/*
 * ***** BEGIN GPL LICENSE BLOCK *****
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 * The Original Code is Copyright (C) 2001-2002 by NaN Holding BV.
 * All rights reserved.
 *
 * The Original Code is: all of this file.
 *
 * ***** END GPL LICENSE BLOCK *****
 */

/** \file gameengine/Converter/BL_StartupProfiler.h
 *  \ingroup bgeconv
 *
 * Coarse startup timing used by the City Sample performance plan. Disabled unless
 * BGE_STARTUP_PROFILE is set to a non-zero value, in which case conversion phases
 * and the first rendered frame are printed to stdout.
 */

#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace BLStartupProfile {

struct Stats {
  double scene_convert_ms = 0.0;
  double convert_mesh_ms = 0.0;
  double material_create_ms = 0.0;
  double on_construction_ms = 0.0;
  double first_frame_ms = -1.0;
  int meshes = 0;
  int materials = 0;
  bool first_frame_pending = false;
  double first_frame_start_ms = 0.0;
};

inline Stats &stats()
{
  static Stats s;
  return s;
}

inline bool enabled()
{
  static const bool is_enabled = []() {
    const char *env = getenv("BGE_STARTUP_PROFILE");
    return env != nullptr && env[0] != '\0' && env[0] != '0';
  }();
  return is_enabled;
}

inline double now_ms()
{
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/* Called at the end of scene conversion: the next rendered frame is the first one. */
inline void print_summary();

inline void mark_conversion_done()
{
  if (!enabled()) {
    return;
  }
  Stats &s = stats();
  s.first_frame_start_ms = now_ms();
  s.first_frame_pending = true;
}

/* Called by the launcher after the first frame is submitted to the GPU. */
inline void mark_first_frame()
{
  if (!enabled()) {
    return;
  }
  Stats &s = stats();
  if (!s.first_frame_pending) {
    return;
  }
  s.first_frame_ms = now_ms() - s.first_frame_start_ms;
  s.first_frame_pending = false;
  print_summary();
}

inline void print_summary()
{
  if (!enabled()) {
    return;
  }
  const Stats &s = stats();
  fprintf(stdout, "\n== BGE_STARTUP_PROFILE ==\n");
  fprintf(stdout, "[convert]     scene %.1f ms | meshes %d | convert_mesh %.1f ms\n",
          s.scene_convert_ms, s.meshes, s.convert_mesh_ms);
  fprintf(stdout,
          "[materials]   count %d | create %.1f ms | on_construction %.1f ms\n",
          s.materials, s.material_create_ms, s.on_construction_ms);
  if (s.first_frame_ms >= 0.0) {
    fprintf(stdout, "[first_frame] %.1f ms after conversion\n", s.first_frame_ms);
  }
  else {
    fprintf(stdout, "[first_frame] pending\n");
  }
  fflush(stdout);
}

}  // namespace BLStartupProfile
