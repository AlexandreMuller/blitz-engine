/* SPDX-FileCopyrightText: 2026 Blitz-Engine contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup shdnodes
 */

#include "node_shader_util.hh"

namespace blender {
namespace nodes::node_shader_ocean_cc {

static void waves_declare(NodeDeclarationBuilder &b)
{
  b.is_function_node();
  b.add_input<decl::Vector>("Position"_ustr).hide_value();
  b.add_input<decl::Float>("Time"_ustr).default_value(0.0f).min(-100000.0f).max(100000.0f);
  b.add_input<decl::Float>("Time Delta"_ustr).default_value(1.0f / 60.0f).min(0.0f).max(1.0f);
  b.add_input<decl::Float>("Amplitude"_ustr).default_value(0.65f).min(0.0f).max(20.0f);
  b.add_input<decl::Float>("Wavelength"_ustr).default_value(18.0f).min(0.1f).max(1000.0f);
  b.add_input<decl::Float>("Speed"_ustr).default_value(1.0f).min(0.0f).max(20.0f);
  b.add_input<decl::Float>("Steepness"_ustr).default_value(0.65f).min(0.0f).max(1.0f);
  b.add_input<decl::Float>("Direction"_ustr).default_value(0.65f).subtype(PROP_ANGLE);
  b.add_input<decl::Float>("Detail"_ustr).default_value(0.35f).min(0.0f).max(4.0f);
  b.add_input<decl::Float>("Fade Start"_ustr).default_value(120.0f).min(0.0f);
  b.add_input<decl::Float>("Fade End"_ustr).default_value(700.0f).min(0.001f);
  b.add_input<decl::Vector>("Spectral Displacement"_ustr).hide_value();
  b.add_input<decl::Vector>("Spectral Displacement Previous"_ustr).hide_value();
  b.add_input<decl::Vector>("Spectral Displacement Next"_ustr).hide_value();
  b.add_input<decl::Vector>("Spectral Normal"_ustr).default_value({0.0f, 0.0f, 1.0f}).hide_value();
  b.add_input<decl::Float>("Spectral Foam"_ustr).default_value(0.0f).min(0.0f).max(1.0f).hide_value();
  b.add_input<decl::Float>("Spectral Blend"_ustr).default_value(0.0f).min(0.0f).max(1.0f).subtype(PROP_FACTOR);
  b.add_output<decl::Vector>("Displacement"_ustr);
  b.add_output<decl::Vector>("Normal"_ustr);
  b.add_output<decl::Float>("Foam"_ustr);
  b.add_output<decl::Float>("Time"_ustr);
}

static int waves_gpu(GPUMaterial *mat,
                     bNode *node,
                     bNodeExecData * /*execdata*/,
                     GPUNodeStack *in,
                     GPUNodeStack *out)
{
  if (!in[0].link) {
    GPU_link(mat, "world_position_get", GPU_shading_data(), &in[0].link);
  }
  GPU_material_flag_set(mat, GPU_MATFLAG_OCEAN);
  return GPU_stack_link(mat,
                        node,
                        "node_ocean_waves",
                        in,
                        out,
                        GPU_kernel_globals(),
                        GPU_shading_data());
}

static void surface_declare(NodeDeclarationBuilder &b)
{
  b.is_function_node();
  b.add_input<decl::Vector>("Position"_ustr).hide_value();
  b.add_input<decl::Vector>("Normal"_ustr).hide_value();
  b.add_input<decl::Color>("Shallow Color"_ustr).default_value({0.035f, 0.30f, 0.34f, 1.0f});
  b.add_input<decl::Color>("Deep Color"_ustr).default_value({0.004f, 0.035f, 0.09f, 1.0f});
  b.add_input<decl::Vector>("Absorption"_ustr).default_value({0.35f, 0.08f, 0.04f});
  b.add_input<decl::Float>("Depth Scale"_ustr).default_value(0.20f).min(0.0f).max(10.0f);
  b.add_input<decl::Float>("Refraction"_ustr).default_value(0.12f).min(0.0f).max(1.0f);
  b.add_input<decl::Float>("Shore Foam Depth"_ustr).default_value(0.65f).min(0.0f).max(20.0f);
  b.add_input<decl::Float>("Crest Foam"_ustr).default_value(0.0f).min(0.0f).max(1.0f).hide_value();
  b.add_input<decl::Float>("Foam Coverage"_ustr).default_value(0.65f).min(0.0f).max(1.0f);
  b.add_input<decl::Float>("Foam Decay"_ustr).default_value(0.92f).min(0.0f).max(1.0f);
  b.add_input<decl::Float>("Time"_ustr).default_value(0.0f).hide_value();
  b.add_output<decl::Color>("Color"_ustr);
  b.add_output<decl::Float>("Depth"_ustr);
  b.add_output<decl::Float>("Foam"_ustr);
}

static int surface_gpu(GPUMaterial *mat,
                       bNode *node,
                       bNodeExecData * /*execdata*/,
                       GPUNodeStack *in,
                       GPUNodeStack *out)
{
  if (!in[0].link) {
    GPU_link(mat, "world_position_get", GPU_shading_data(), &in[0].link);
  }
  if (!in[1].link) {
    GPU_link(mat, "world_normals_get", GPU_shading_data(), &in[1].link);
  }
  return GPU_stack_link(mat,
                        node,
                        "node_ocean_surface",
                        in,
                        out,
                        GPU_kernel_globals(),
                        GPU_shading_data());
}

}  // namespace nodes::node_shader_ocean_cc

void register_node_type_sh_ocean_waves()
{
  namespace file_ns = nodes::node_shader_ocean_cc;
  static bke::bNodeType ntype;
  sh_node_type_base(&ntype, "ShaderNodeOceanWaves"_ustr, SH_NODE_OCEAN_WAVES);
  ntype.ui_name = "Ocean Waves";
  ntype.ui_description = "Gerstner or baked-FFT ocean displacement, normals and crest foam";
  ntype.enum_name_legacy = "OCEAN_WAVES";
  ntype.nclass = NODE_CLASS_CONVERTER;
  ntype.add_ui_poll = object_eevee_shader_nodes_poll;
  ntype.declare = file_ns::waves_declare;
  ntype.gpu_fn = file_ns::waves_gpu;
  bke::node_register_type(ntype);
}

void register_node_type_sh_ocean_surface()
{
  namespace file_ns = nodes::node_shader_ocean_cc;
  static bke::bNodeType ntype;
  sh_node_type_base(&ntype, "ShaderNodeOceanSurface"_ustr, SH_NODE_OCEAN_SURFACE);
  ntype.ui_name = "Ocean Surface";
  ntype.ui_description = "Depth absorption, screen refraction and shoreline/crest foam";
  ntype.enum_name_legacy = "OCEAN_SURFACE";
  ntype.nclass = NODE_CLASS_CONVERTER;
  ntype.add_ui_poll = object_eevee_shader_nodes_poll;
  ntype.declare = file_ns::surface_declare;
  ntype.gpu_fn = file_ns::surface_gpu;
  bke::node_register_type(ntype);
}

}  // namespace blender
