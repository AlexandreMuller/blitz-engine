/* SPDX-FileCopyrightText: 2026 Blitz-Engine contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "gpu_shader_material_interface.bsl.hh"

[[node]]
void node_ocean_waves(float3 position,
                      float time,
                      float time_delta,
                      float amplitude,
                      float wavelength,
                      float speed,
                      float steepness,
                      float direction,
                      float detail,
                      float fade_start,
                      float fade_end,
                      float3 spectral_displacement,
                      float3 spectral_displacement_previous,
                      float3 spectral_displacement_next,
                      float3 spectral_normal,
                      float spectral_foam,
                      float spectral_blend,
                      KernelGlobals &kg,
                      ShadingData &sd,
                      float3 &displacement,
                      float3 &normal,
                      float &foam,
                      float &time_out)
{
  node_ocean_waves_impl(kg,
                        sd,
                        position,
                        time,
                        time_delta,
                        amplitude,
                        wavelength,
                        speed,
                        steepness,
                        direction,
                        detail,
                        fade_start,
                        fade_end,
                        spectral_displacement,
                        spectral_displacement_previous,
                        spectral_displacement_next,
                        spectral_normal,
                        spectral_foam,
                        spectral_blend,
                        displacement,
                        normal,
                        foam,
                        time_out);
}

[[node]]
void node_ocean_surface(float3 position,
                        float3 normal,
                        float4 shallow_color,
                        float4 deep_color,
                        float3 absorption,
                        float depth_scale,
                        float refraction,
                        float shore_foam_depth,
                        float crest_foam,
                        float foam_coverage,
                        float foam_decay,
                        float time,
                        KernelGlobals &kg,
                        ShadingData &sd,
                        float4 &color,
                        float &depth_out,
                        float &foam_out)
{
  node_ocean_surface_impl(kg,
                          sd,
                          position,
                          normal,
                          shallow_color,
                          deep_color,
                          absorption,
                          depth_scale,
                          refraction,
                          shore_foam_depth,
                          crest_foam,
                          foam_coverage,
                          foam_decay,
                          time,
                          color,
                          depth_out,
                          foam_out);
}
