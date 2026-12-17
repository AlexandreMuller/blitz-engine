/* SPDX-FileCopyrightText: 2021 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup eevee
 *
 * Converts the different renderable object types to draw-calls.
 */

#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "DNA_curves_types.h"

#include "GPU_context.hh"
#include "DNA_modifier_types.h"
#include "DNA_particle_types.h"
#include "DNA_pointcloud_types.h"
#include "DNA_volume_types.h"

#include "draw_cache.hh"
#include "draw_common.hh"
#include "draw_sculpt.hh"

#include "eevee_instance.hh"

namespace blender::eevee {

/* -------------------------------------------------------------------- */
/** \name Recalc
 *
 * \{ */

ObjectHandle SyncModule::sync_object(const ObjectRef &ob_ref,
                                     const ResourceHandleRange &res_handle,
                                     uint sub_key)
{
  /* UPBGE */
  /* The following code, specific to upbge, is needed for specific gameobject not tagged/integrated with
   * depsgraph code to prevent missing updates in drawing code. */
  /* Shadows update for GPU deformed objects workaround. */
  if (ob_ref.object->type == OB_MESH) {
    Mesh *me_eval = (Mesh *)ob_ref.object->data;
    if (me_eval->is_running_gpu_animation_playback) {
      ob_ref.object->runtime->last_update_geometry = DEG_get_update_count(inst_.depsgraph) + 1;
    }
  }
  /* End of UPBGE */
  return ObjectHandle(ob_ref, res_handle, inst_.get_recalc_flags(ob_ref), sub_key);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Common
 * \{ */

static inline void geometry_call(PassMain::Sub *sub_pass,
                                 draw::Batch *geom,
                                 ResourceHandleRange resource_handle)
{
  if (sub_pass != nullptr) {
    sub_pass->draw(geom, resource_handle);
  }
}

static inline void geometry_volume_call(PassMain::Sub *pass,
                                        GPUMaterial *gpumat,
                                        Scene *scene,
                                        Object *ob,
                                        draw::Batch *geom,
                                        ResourceHandle res_handle)
{
  BLI_assert(ob->type != OB_VOLUME);
  if (pass != nullptr) {
    PassMain::Sub *object_pass = volume_sub_pass(*pass, scene, ob, gpumat);
    if (object_pass != nullptr) {
      object_pass->draw(geom, {ResourceID(res_handle)});
    }
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Common Helpers
 * \{ */

void SyncModule::sync_common_passes(const Material &material,
                                    FunctionRef<void(const MaterialPass &)> sync_cb,
                                    bool skip_prepass)
{
  sync_cb(material.shadow);
  sync_cb(material.shading);
  if (!skip_prepass) {
    sync_cb(material.prepass);
  }

  sync_cb(material.capture);
  sync_cb(material.lightprobe_sphere_prepass);
  sync_cb(material.lightprobe_sphere_shading);
  sync_cb(material.planar_probe_prepass);
  sync_cb(material.planar_probe_shading);
}

void SyncModule::sync_volume_passes(const ObjectHandle &ob_handle,
                                    const Material &material,
                                    FunctionRef<void(const MaterialPass &, int)> sync_cb)
{
  if (material.volume_occupancy.gpumat == nullptr || material.volume_material.gpumat == nullptr) {
    return;
  }

  blender::Material *blender_mat = GPU_material_get_material(material.volume_material.gpumat);

  for (int instance : IndexRange(ob_handle.instances_count())) {
    /* TODO(fclem): This is against design. Sync shouldn't depend on view properties (camera). */
    VolumeLayer *layer = inst_.pipelines.volume.register_and_get_layer(
        VolumeObjectBounds(inst_.camera, ob_handle, instance));

    if (!layer) {
      continue;
    }

    sync_cb(MaterialPass{material.volume_occupancy.gpumat,
                         layer->occupancy_add(
                             ob_handle.object, blender_mat, material.volume_occupancy.gpumat)},
            instance);

    sync_cb(MaterialPass{material.volume_material.gpumat,
                         layer->material_add(
                             ob_handle.object, blender_mat, material.volume_material.gpumat)},
            instance);
  }
}

void SyncModule::sync_alpha_blended_passes(const ObjectHandle &ob_handle,
                                           const Material &material,
                                           FunctionRef<void(const MaterialPass &, int)> sync_cb)
{
  const bool hide_on_camera = ob_handle.object->visibility_flag & OB_HIDE_CAMERA;
  if (hide_on_camera || !material.is_alpha_blend_transparent) {
    return;
  }

  blender::Material *blender_mat = GPU_material_get_material(material.shading.gpumat);

  for (int instance : IndexRange(ob_handle.instances_count())) {
    PassMain::Sub *prepass = nullptr;
    PassMain::Sub *matpass = nullptr;

    inst_.pipelines.forward.transparent_add(ob_handle.object,
                                            ob_handle.object_to_world(instance).location(),
                                            blender_mat,
                                            material.shading.gpumat,
                                            prepass,
                                            matpass);

    sync_cb(MaterialPass{material.overlap_masking.gpumat, prepass}, instance);
    sync_cb(MaterialPass{material.shading.gpumat, matpass}, instance);
  }
}

void SyncModule::sync_common(const ObjectHandle &ob_handle,
                             Span<Material *> materials,
                             Span<GPUMaterial *> gpu_materials)
{
  bool has_volume = false;
  bool is_alpha_blend = false;
  bool has_transparent_shadows = false;
  bool has_time_dependent_shadows = false;
  bool has_shadow_offset = false;
  float inflate_bounds = 0.0f;

  for (const Material *material : materials) {
    has_volume |= material->has_volume;
    if (material->has_volume && !material->has_surface) {
      continue;
    }

    GPUMaterial *gpu_material = material->shading.gpumat;
    blender::Material *bl_material = GPU_material_get_material(gpu_material);

    const bool has_displacement = GPU_material_has_displacement_output(gpu_material) &&
                                  (bl_material->displacement_method != MA_DISPLACEMENT_BUMP);
    const bool has_time_node = GPU_material_flag_get(gpu_material, GPU_MATFLAG_SCENE_TIME);
    const bool mat_has_shadow_offset = GPU_material_flag_get(gpu_material,
                                                             GPU_MATFLAG_SHADOW_OFFSET);

    is_alpha_blend |= material->is_alpha_blend_transparent;
    has_transparent_shadows |= material->has_transparent_shadows;
    has_shadow_offset |= mat_has_shadow_offset;
    has_time_dependent_shadows |= has_time_node && (material->has_transparent_shadows ||
                                                    has_displacement || mat_has_shadow_offset);

    if (has_displacement || mat_has_shadow_offset) {
      inflate_bounds = math::max(inflate_bounds, bl_material->inflate_bounds);
    }

    inst_.cryptomatte.sync_material(bl_material);
  }

  inst_.cryptomatte.sync_object(ob_handle);

  inst_.shadows.sync_object(ob_handle,
                            is_alpha_blend,
                            has_transparent_shadows,
                            has_time_dependent_shadows,
                            has_shadow_offset);

  if (has_volume) {
    inst_.volume.object_sync(ob_handle);
  }

  if (inflate_bounds != 0.0f) {
    inst_.manager->update_handle_bounds(ob_handle.res_handle, ob_handle, inflate_bounds);
  }

  inst_.manager->extract_object_attributes(ob_handle.res_handle, ob_handle, gpu_materials);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Mesh
 * \{ */

/* UPBGE Fase 3b (3/3): merge de prepass por faixas contíguas de materiais opacos (ver
 * docs/PLANO_PERFORMANCE_CITY_SAMPLE.md §7.10). O prepass deferred não avalia o node tree
 * para materiais opacos "plain" (sem transparência, sem displacement real, sem raycast, sem
 * refração de tela, sem volume-only, pipeline deferred): todos usam o mesmo shader default
 * de prepass. Slots consecutivos qualificados (e com o mesmo cull) são desenhados num único
 * call usando um sub-range do IBO combinado da malha. O gate BGE_PREPASS_MERGE=0 desliga o
 * merge para A/B. */
static bool bge_merged_prepass_enabled()
{
  static const bool enabled = []() {
    const char *env = getenv("BGE_PREPASS_MERGE");
    return env == nullptr || (env[0] != '0' && env[0] != 'f' && env[0] != 'F');
  }();
  return enabled;
}

static bool bge_prepass_merge_debug()
{
  static const bool debug = []() {
    const char *env = getenv("BGE_PREPASS_MERGE_DEBUG");
    return env && (env[0] == '1' || env[0] == 't' || env[0] == 'T');
  }();
  return debug;
}

static bool bge_prepass_slot_mergeable(const Material &material,
                                       GPUMaterial *slot_gpumat,
                                       bool &r_cull_back)
{
  if (!material.has_surface && material.has_volume) {
    return false;
  }
  if (material.prepass.sub_pass == nullptr || material.is_alpha_blend_transparent) {
    return false;
  }
  GPUMaterial *gpumat = material.prepass.gpumat;
  blender::Material *blmat = GPU_material_get_material(slot_gpumat);
  if (blmat == nullptr || blmat->surface_render_method == MA_SURFACE_METHOD_FORWARD) {
    return false;
  }
  if (GPU_material_flag_get(slot_gpumat, GPU_MATFLAG_TRANSPARENT) ||
      GPU_material_flag_get(slot_gpumat, GPU_MATFLAG_RAYCAST) ||
      GPU_material_flag_get(gpumat, GPU_MATFLAG_TRANSPARENT) ||
      GPU_material_flag_get(gpumat, GPU_MATFLAG_RAYCAST))
  {
    return false;
  }
  if (blmat->blend_flag & MA_BL_SS_REFRACTION) {
    return false;
  }
  if ((GPU_material_has_displacement_output(slot_gpumat) ||
       GPU_material_has_displacement_output(gpumat)) &&
      blmat->displacement_method != MA_DISPLACEMENT_BUMP)
  {
    return false;
  }
  r_cull_back = (blmat->blend_flag & MA_BL_CULL_BACKFACE) != 0;
  return true;
}

void SyncModule::sync_mesh(const ObjectRef &ob_ref)
{
  if (!inst_.use_surfaces) {
    return;
  }

  if ((ob_ref.object->dt < OB_SOLID) &&
      (inst_.is_viewport() && inst_.v3d->shading.type != OB_RENDER))
  {
    /** Do not render objects with display type lower than solid when in material preview mode. */
    return;
  }

  ObjectHandle ob_handle = sync_object(ob_ref, inst_.manager->unique_handle(ob_ref));

  bool has_motion = inst_.velocity.step_object_sync(ob_handle);

  MaterialArray &material_array = inst_.materials.material_array_get(ob_handle, has_motion);

  Span<draw::Batch *> mat_geom = DRW_cache_object_surface_material_get(
      ob_handle.object, material_array.gpu_materials);
  if (mat_geom.is_empty()) {
    return;
  }

  const int mat_len = int(material_array.gpu_materials.size());
  Vector<uint8_t, 64> slot_state(mat_len, 0);
  Vector<bool, 64> slot_cull(mat_len, false);
  struct MergedRun {
    int first = -1;
    int last = -1;
    bool double_sided = false;
  };
  Vector<MergedRun, 16> runs;

  const bool merge_allowed = bge_merged_prepass_enabled() &&
                             (ob_handle.object->visibility_flag &
                              (OB_HIDE_RAYCAST | OB_HIDE_CAMERA)) == 0;
  if (merge_allowed) {
    MergedRun current;
    auto close_run = [&]() {
      if (current.first >= 0) {
        runs.append(current);
        current.first = -1;
      }
    };
    for (const int i : material_array.gpu_materials.index_range()) {
      if (mat_geom[i] == nullptr) {
        continue;
      }
      bool cull_back = false;
      const bool ok = bge_prepass_slot_mergeable(
          material_array.materials[i], material_array.gpu_materials[i], cull_back);
      slot_state[i] = ok ? 1 : 2;
      if (!ok) {
        close_run();
        continue;
      }
      slot_cull[i] = cull_back;
      const bool double_sided = !cull_back;
      if (current.first < 0) {
        current = {i, i, double_sided};
      }
      else if (current.double_sided != double_sided) {
        close_run();
        current = {i, i, double_sided};
      }
      else {
        current.last = i;
      }
    }
    close_run();
  }

  if (bge_prepass_merge_debug()) {
    int merged_slots = 0;
    for (const uint8_t state : slot_state) {
      merged_slots += (state == 1);
    }
    fprintf(stderr,
            "[prepass_merge] ob=%s motion=%d slots=%d merged_slots=%d runs=%d\n",
            ob_handle.object->id.name,
            int(has_motion),
            mat_len,
            merged_slots,
            int(runs.size()));
  }

  Vector<Material *, 8> synced_materials;

  for (auto i : material_array.gpu_materials.index_range()) {
    if (mat_geom[i] == nullptr) {
      continue;
    }
    draw::Batch *geom = mat_geom[i];

    Material &material = material_array.materials[i];
    synced_materials.append(&material);

    if (material.has_volume) {
      sync_volume_passes(ob_handle, material, [&](const MaterialPass &pass, int instance) {
        geometry_volume_call(pass.sub_pass,
                             pass.gpumat,
                             inst_.scene,
                             ob_handle.object,
                             geom,
                             ob_handle.res_handle.sub_handle(instance));
      });

      /* Do not render surface if we are rendering a volume object
       * and do not have a surface closure. */
      if (!material.has_surface) {
        continue;
      }
    }

    sync_common_passes(material, [&](const MaterialPass &pass) {
      geometry_call(pass.sub_pass, geom, ob_handle.res_handle);
    }, slot_state[i] == 1);

    sync_alpha_blended_passes(ob_handle, material, [&](const MaterialPass &pass, int instance) {
      geometry_call(pass.sub_pass, geom, ob_handle.res_handle.sub_handle(instance));
    });
  }

  for (const MergedRun &run : runs) {
    draw::Batch *geom = nullptr;
    if (run.first == 0 && run.last == mat_len - 1) {
      geom = DRW_cache_object_surface_get(ob_handle.object);
    }
    else {
      geom = DRW_cache_object_surface_material_range_get(ob_handle.object, run.first, run.last);
    }
    if (geom != nullptr) {
      PassMain::Sub *merged_sub = inst_.pipelines.deferred.merged_prepass_sub_get(
          run.double_sided, has_motion);
      geometry_call(merged_sub, geom, ob_handle.res_handle);
    }
  }

  sync_common(ob_handle, synced_materials.as_span(), material_array.gpu_materials);
}

bool SyncModule::sync_sculpt(const ObjectRef &ob_ref)
{
  if (!inst_.use_surfaces) {
    return false;
  }

  bool pbvh_draw = BKE_sculptsession_use_pbvh_draw(ob_ref.object, inst_.rv3d) &&
                   !inst_.is_image_render;
  if (!pbvh_draw) {
    return false;
  }

  ObjectHandle ob_handle = sync_object(ob_ref, inst_.manager->unique_handle_for_sculpt(ob_ref));

  bool has_motion = false;
  MaterialArray &material_array = inst_.materials.material_array_get(ob_handle, has_motion);

  Vector<Material *, 8> synced_materials;

  for (SculptBatch &batch :
       sculpt_batches_per_material_get(ob_ref.object, material_array.gpu_materials))
  {
    if (batch.batch == nullptr) {
      continue;
    }

    draw::Batch *geom = batch.batch;

    Material &material = material_array.materials[batch.material_slot];
    synced_materials.append(&material);

    if (material.has_volume) {
      sync_volume_passes(ob_handle, material, [&](const MaterialPass &pass, int instance) {
        geometry_volume_call(pass.sub_pass,
                             pass.gpumat,
                             inst_.scene,
                             ob_handle.object,
                             geom,
                             ob_handle.res_handle.sub_handle(instance));
      });

      /* Do not render surface if we are rendering a volume object
       * and do not have a surface closure. */
      if (!material.has_surface) {
        continue;
      }
    }

    sync_common_passes(material, [&](const MaterialPass &pass) {
      geometry_call(pass.sub_pass, geom, ob_handle.res_handle);
    });

    sync_alpha_blended_passes(ob_handle, material, [&](const MaterialPass &pass, int instance) {
      geometry_call(pass.sub_pass, geom, ob_handle.res_handle.sub_handle(instance));
    });
  }

  sync_common(ob_handle, synced_materials.as_span(), material_array.gpu_materials);

  return true;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Point Cloud
 * \{ */

void SyncModule::sync_pointcloud(const ObjectRef &ob_ref)
{
  const int material_slot = POINTCLOUD_MATERIAL_NR;

  ObjectHandle ob_handle = sync_object(ob_ref, inst_.manager->unique_handle(ob_ref));

  bool has_motion = inst_.velocity.step_object_sync(ob_handle);
  eMaterialGeometry mat_geom_type = to_pointcloud_material_geometry(ob_ref.object);

  Material material = inst_.materials.material_get(
      ob_handle, has_motion, material_slot - 1, mat_geom_type);

  auto drawcall_add = [&](const MaterialPass &matpass, bool dual_sided = false) {
    if (matpass.sub_pass == nullptr) {
      return;
    }

    PassMain::Sub &object_pass = matpass.sub_pass->sub("Point Cloud Sub Pass");
    draw::Batch *geometry = pointcloud_sub_pass_setup(
        object_pass, ob_ref, ob_handle.res_handle, matpass.gpumat);

    if (dual_sided) {
      /* WORKAROUND: Hack to generate backfaces. Should also be baked into the Index Buf too at
       * some point in the future. */
      object_pass.push_constant("ptcloud_backface", false);
      object_pass.draw(geometry, ob_handle.res_handle);
      object_pass.push_constant("ptcloud_backface", true);
      object_pass.draw(geometry, ob_handle.res_handle);
    }
    else {
      object_pass.push_constant("ptcloud_backface", false);
      object_pass.draw(geometry, ob_handle.res_handle);
    }
  };

  if (material.has_volume) {
    /* Volumes not supported for now. */
    /* NOTE: Point Cloud volumes used to work at some point,
     * but we didn't catch the regression due to the test being disabled. :( */
    if (!material.has_surface) {
      /* Do not render surface if we are rendering a volume object
       * and do not have a surface closure. */
      return;
    }
  }

  sync_common_passes(material, [&](const MaterialPass &pass) { drawcall_add(pass); });

  sync_alpha_blended_passes(ob_handle, material, [&](const MaterialPass &pass, int /*instance*/) {
    drawcall_add(pass);
  });

  sync_common(ob_handle, {&material}, {material.shading.gpumat});
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Volume Objects
 * \{ */

void SyncModule::sync_volume(const ObjectRef &ob_ref)
{
  if (!inst_.use_volumes) {
    return;
  }

  ObjectHandle ob_handle = sync_object(ob_ref, inst_.manager->unique_handle(ob_ref));

  const int material_slot = VOLUME_MATERIAL_NR;

  /* Motion is not supported on volumes yet. */
  const bool has_motion = false;

  Material material = inst_.materials.material_get(
      ob_handle, has_motion, material_slot - 1, MAT_GEOM_VOLUME);

  if (!material.has_volume) {
    return;
  }

  /* Do not render the object if there is no attribute used in the volume.
   * This mimic Cycles behavior (see #124061). */
  ListBaseT<GPUMaterialAttribute> attr_list = GPU_material_attributes(
      material.volume_material.gpumat);
  if (attr_list.is_empty()) {
    return;
  }

  /* Use bounding box tag empty spaces. */
  draw::Batch *geom = inst_.volume.unit_cube_batch_get();
  bool is_rendered = false;

  sync_volume_passes(ob_handle, material, [&](const MaterialPass &pass, int /*instance*/) {
    if (pass.sub_pass == nullptr) {
      return;
    }
    BLI_assert_msg(!ob_handle.is_range(),
                   "volume_object_grids_init pass setup is object/instance specific.");
    PassMain::Sub *object_pass = volume_sub_pass(
        *pass.sub_pass, inst_.scene, ob_handle.object, pass.gpumat);
    if (object_pass != nullptr) {
      object_pass->draw(geom, ob_handle.res_handle);
      is_rendered = true;
    }
  });

  if (!is_rendered) {
    return;
  }

  inst_.volume.object_sync(ob_handle);

  inst_.manager->extract_object_attributes(
      ob_handle.res_handle, ob_handle, material.volume_material.gpumat);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Hair
 * \{ */

void SyncModule::sync_curves(const ObjectRef &ob_ref, HairParticleInfo const *hair_particle)
{
  if (!inst_.use_curves) {
    return;
  }

  int mat_nr = CURVES_MATERIAL_NR;
  if (hair_particle != nullptr) {
    mat_nr = hair_particle->psys.part->omat;
  }

  ObjectHandle ob_handle = hair_particle ?
                               ObjectHandle(ob_ref,
                                            inst_.manager->resource_handle_for_psys(
                                                ob_ref, ob_ref.object_to_world()),
                                            hair_particle->recalc_flags,
                                            hair_particle->sub_key) :
                               sync_object(ob_ref, inst_.manager->unique_handle(ob_ref));

  bool has_motion = inst_.velocity.step_object_sync(ob_handle, hair_particle);
  Material material = inst_.materials.material_get(
      ob_handle, has_motion, mat_nr - 1, MAT_GEOM_CURVES);

  auto drawcall_add = [&](const MaterialPass &matpass) {
    if (matpass.sub_pass == nullptr) {
      return;
    }
    if (hair_particle != nullptr) {
      PassMain::Sub &sub_pass = matpass.sub_pass->sub("Hair SubPass");
      draw::Batch *geometry = hair_sub_pass_setup(
          sub_pass, inst_.scene, ob_ref, &hair_particle->psys, &hair_particle->md, matpass.gpumat);
      sub_pass.draw(geometry, ob_handle.res_handle);
    }
    else {
      PassMain::Sub &sub_pass = matpass.sub_pass->sub("Curves SubPass");
      const char *error = nullptr;
      draw::Batch *geometry = curves_sub_pass_setup(
          sub_pass, inst_.scene, ob_ref.object, error, matpass.gpumat);
      if (error) {
        inst_.info_append(error);
      }
      sub_pass.draw(geometry, ob_handle.res_handle);
    }
  };

  if (material.has_volume) {
    /* Volumes not supported for now. */
    if (!material.has_surface) {
      /* Do not render surface if we are rendering a volume object
       * and do not have a surface closure. */
      return;
    }
  }

  sync_common_passes(material, [&](const MaterialPass &pass) { drawcall_add(pass); });

  sync_alpha_blended_passes(ob_handle, material, [&](const MaterialPass &pass, int /*instance*/) {
    drawcall_add(pass);
  });

  sync_common(ob_handle, {&material}, {material.shading.gpumat});
}

/** \} */

void foreach_hair_particle(Instance &inst, ObjectRef &ob_ref, HairHandleCallback callback)
{
  uint sub_key = 1;

  for (ModifierData &md : ob_ref.object->modifiers) {
    if (md.type == eModifierType_ParticleSystem) {
      ParticleSystem *particle_sys = reinterpret_cast<ParticleSystemModifierData *>(&md)->psys;
      ParticleSettings *part_settings = particle_sys->part;
      /* Only use the viewport drawing mode for material preview. */
      const int draw_as = (part_settings->draw_as == PART_DRAW_REND || !inst.is_viewport()) ?
                              part_settings->ren_as :
                              part_settings->draw_as;
      if (draw_as != PART_DRAW_PATH ||
          !DRW_object_is_visible_psys_in_active_context(ob_ref.object, particle_sys))
      {
        continue;
      }
      callback({md, *particle_sys, uint(particle_sys->recalc), sub_key++});
    }
  }
}

}  // namespace blender::eevee
