/* SPDX-FileCopyrightText: 2026 Blitz-Engine contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

/** Infinite-ocean material helpers. Geometry/clipmap ownership stays outside the renderer. */

float ocean_hash(float2 p)
{
  return fract(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453123f);
}

float ocean_noise(float2 p)
{
  float2 cell = floor(p);
  float2 f = fract(p);
  f = f * f * (3.0f - 2.0f * f);
  return mix(mix(ocean_hash(cell), ocean_hash(cell + float2(1, 0)), f.x),
             mix(ocean_hash(cell + float2(0, 1)), ocean_hash(cell + float2(1, 1)), f.x),
             f.y);
}

float ocean_fbm(float2 p)
{
  /* Rotate between octaves so grid cells of the base value noise never align. */
  float value = 0.5f * ocean_noise(p);
  float norm = 0.5f;
  for (int octave = 0; octave < 3; octave++) {
    p = float2(0.8f * p.x + 0.6f * p.y, -0.6f * p.x + 0.8f * p.y) * 2.03f +
        float2(13.7f, 7.3f);
    value += 0.5f * ocean_noise(p);
    norm += 0.5f;
  }
  return value / norm;
}

void ocean_gerstner_add(float2 p,
                        float time,
                        float direction,
                        float amplitude,
                        float wavelength,
                        float speed,
                        float steepness,
                        float3 &displacement,
                        float2 &height_gradient,
                        float &folding)
{
  float k = 6.28318530718f / max(0.01f, wavelength);
  float c = sqrt(9.81f / k);
  float2 d = float2(cos(direction), sin(direction));
  float phase = k * (dot(d, p) - c * speed * time);
  float sine = sin(phase);
  float cosine = cos(phase);
  displacement += float3(d.x * steepness * amplitude * cosine,
                         amplitude * sine,
                         d.y * steepness * amplitude * cosine);
  height_gradient += amplitude * k * d * cosine;
  folding += steepness * sine;
}
