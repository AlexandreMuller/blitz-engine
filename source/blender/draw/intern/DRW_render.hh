/* SPDX-FileCopyrightText: 2016 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup draw
 */

/* This is the Render Functions used by Realtime engines to draw with OpenGL */

#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "BKE_mesh_wrapper.hh"
#include "BKE_subdiv_modifier.hh"
#include "BLI_math_vector_types.hh"
#include "DNA_object_enums.h"
#include "DNA_object_types.h"

#include "GPU_batch.hh"
#include "GPU_material.hh"

#include "draw_meshlet.hh"

namespace blender::gpu {
class StorageBuf;
}

namespace blender {

namespace gpu {
class Batch;
class Shader;
class Texture;
class UniformBuf;
class FrameBuffer;
}  // namespace gpu
struct ARegion;
struct bContext;
struct DefaultFramebufferList;
struct DefaultTextureList;
struct Depsgraph;
struct DupliObject;
struct GPUMaterial;
struct Mesh;
struct Object;
struct ParticleSystem;
struct rcti;
struct RegionView3D;
struct RenderEngine;
struct RenderEngineType;
struct RenderLayer;
struct RenderResult;
struct SpaceLink;
struct TaskGraph;
struct View3D;
struct ViewLayer;
struct DRWContext;
struct World;
struct DRWData;
struct DRWViewData;
struct GPUViewport;
struct DRWTextStore;
struct GPUViewport;
struct bToolRef;
namespace draw {
class TextureFromPool;
class ObjectRef;
class Manager;
}  // namespace draw

/* TODO: Put it somewhere else? */
struct BoundSphere {
  float center[3], radius;
};

struct DrawEngine {
  static constexpr int GPU_INFO_SIZE = 512; /* IMA_MAX_RENDER_TEXT_SIZE */

  char info[GPU_INFO_SIZE] = {'\0'};

  bool used = false;

  virtual ~DrawEngine() = default;

  virtual StringRefNull name_get() = 0;

  /** True if the render engine takes the render border into account. */
  virtual bool uses_render_border() const
  {
    return false;
  }

  /* Functions called for viewport. */

  /** Init engine. Run first and for every redraw. */
  virtual void init() = 0;
  /** Scene synchronization. Command buffers building. */
  virtual void begin_sync() = 0;
  virtual void object_sync(draw::ObjectRef &ob_ref, draw::Manager &manager) = 0;
  virtual void end_sync() = 0;
  /** Command Submission. */
  virtual void draw(draw::Manager &manager) = 0;

  /* Called when closing blender.
   * Cleanup all lazily initialized static members that have GPU resources.
   * Implemented on a case by case basis and called directly. */
  //  static void exit(){};

  struct Pointer {
    DrawEngine *instance = nullptr;

    ~Pointer()
    {
      free_instance();
    }

    void free_instance()
    {
      delete instance;
      instance = nullptr;
    }

    void set_used(bool used)
    {
      if (used) {
        if (instance == nullptr) {
          instance = create_instance();
        }
        instance->used = true;
      }
      else if (instance) {
        instance->used = false;
      }
    }

    virtual DrawEngine *create_instance() = 0;
  };
};

/* Viewport. */

/**
 * Returns a TextureFromPool stored in the given view data for the pass identified by the given
 * pass name. Engines should call this function for each of the passes needed by the viewport
 * compositor in every redraw, then it should allocate the texture and write the pass data to it.
 * The texture should cover the entire viewport.
 */
draw::TextureFromPool &DRW_viewport_pass_texture_get(const char *pass_name);

/**
 * Returns true if the pass with the given name exists.
 */
bool DRW_viewport_pass_texture_exists(const char *pass_name);

void DRW_viewport_request_redraw();

void DRW_render_to_image(
    RenderEngine *engine,
    Depsgraph *depsgraph,
    ::std::function<void(RenderEngine *, RenderLayer *, const rcti)> render_view_cb,
    ::std::function<void(RenderResult *)> store_metadata_cb);

void DRW_render_object_iter(RenderEngine *engine,
                            Depsgraph *depsgraph,
                            ::std::function<void(draw::ObjectRef &, RenderEngine *, Depsgraph *)>);

void DRW_render_set_time(RenderEngine *engine, Depsgraph *depsgraph, int frame, float subframe);

/**
 * Assume a valid GL context is bound (and that the gl_context_mutex has been acquired).
 * This function only setup DST and execute the given function.
 * \warning similar to DRW_render_to_image you cannot use default lists (`dfbl` & `dtxl`).
 */
void DRW_custom_pipeline_begin(DRWContext &draw_ctx, Depsgraph *depsgraph);
void DRW_custom_pipeline_end(DRWContext &draw_ctx);

/**
 * Used when the render engine want to redo another cache populate inside the same render frame.
 * Assumes it is called between `DRW_custom_pipeline_begin/end()`.
 */
void DRW_cache_restart();

/* Settings. */

bool DRW_object_is_renderable(const Object *ob);
/**
 * Does `ob` needs to be rendered in edit mode.
 *
 * When using duplicate linked meshes, objects that are not in edit-mode will be drawn as
 * it is in edit mode, when another object with the same mesh is in edit mode.
 * This will not be the case when one of the objects are influenced by modifiers.
 */
bool DRW_object_is_in_edit_mode(const Object *ob);
/**
 * Return whether this object is visible depending if
 * we are rendering or drawing in the viewport.
 */
int DRW_object_visibility_in_active_context(const Object *ob);
bool DRW_object_use_hide_faces(const Object *ob);

bool DRW_object_is_visible_psys_in_active_context(const Object *object,
                                                  const ParticleSystem *psys);

/**
 * Convenient accessor for object data, that also automatically returns
 * the base or tessellated mesh depending if GPU subdivision is enabled.
 */
template<typename T> T &DRW_object_get_data_for_drawing(const Object &object)
{
  return *id_cast<T *>(object.data);
}

inline Mesh &DRW_mesh_get_for_drawing(Mesh &mesh)
{
  /* For drawing we want either the base mesh if GPU subdivision is enabled, or the
   * tessellated mesh if GPU subdivision is disabled. */
  if (BKE_subsurf_modifier_has_gpu_subdiv(&mesh)) {
    return mesh;
  }
  return *BKE_mesh_wrapper_ensure_subdivision(&mesh);
}

template<> inline Mesh &DRW_object_get_data_for_drawing(const Object &object)
{
  BLI_assert(object.type == OB_MESH);
  return DRW_mesh_get_for_drawing(*id_cast<Mesh *>(object.data));
}

/**
 * Same as DRW_object_get_data_for_drawing, but for the editmesh cage,
 * if it exists.
 */
const Mesh *DRW_object_get_editmesh_cage_for_drawing(const Object &object);

/* Draw State. */

/* -------------------------------------------------------------------- */
/** \name Draw Context
 * \{ */

struct DRWContext {
 private:
  /** Render State: No persistent data between draw calls. */
  static thread_local DRWContext *g_context;
  /** Timings recorded for performance overlay. */
  float last_sync_time_;
  float last_submission_time_;

  /* TODO(fclem): Private? */
 public:
  /* TODO: clean up this struct a bit. */
  /** Cache generation */
  DRWData *data = nullptr;
  /** Active view data structure for one of the 2 stereo view. */
  DRWViewData *view_data_active = nullptr;

  /** Optional associated viewport. Can be nullptr. */
  GPUViewport *viewport = nullptr;
  /** Size of the viewport or the final render frame. */
  float2 size = {0, 0};
  float2 inv_size = {0, 0};

  /** Returns the viewport's default frame-buffer. */
  gpu::FrameBuffer *default_framebuffer();
  /** Returns the viewport's default frame-buffer list. Not all of them might be available. */
  DefaultFramebufferList *viewport_framebuffer_list_get() const;
  /** Returns the viewport's default texture list. Not all of them might be available. */
  DefaultTextureList *viewport_texture_list_get() const;

  const enum Mode {
    /** Render for display of 2D or 3D area. Runs on main thread. */
    VIEWPORT = 0,

    /* These viewport modes will render without some overlays (i.e. no text). */

    /** Render for a 3D viewport in XR. Runs on main thread. */
    VIEWPORT_XR,
    /** Render for a 3D viewport offscreen render (python). Runs on main thread. */
    VIEWPORT_OFFSCREEN,
    /**
     * Render for a 3D viewport image render (Render Viewport Preview, also VSE scene strips).
     * Runs on main thread.
     */
    VIEWPORT_RENDER,

    /** Render for object mode selection. Runs on main thread. */
    SELECT_OBJECT,
    /** Render for object material selection. Runs on main thread. */
    SELECT_OBJECT_MATERIAL,
    /** Render for edit mesh selection. Runs on main thread. */
    SELECT_EDIT_MESH,

    /** Render for depth picking (auto-depth). Runs on main thread. */
    DEPTH,
    DEPTH_ACTIVE_OBJECT,

    /** Render for F12 final render. Can run in any thread. */
    RENDER,
    /** Used by custom pipeline. Can run in any thread. */
    CUSTOM,
  } mode;

  struct {
    bool draw_background = false;
  } options;

  /** Convenience pointer to text_store owned by the viewport */
  DRWTextStore **text_store_p = nullptr;

  /** Contains list of objects that needs to be extracted from other objects. */
  Set<Object *> delayed_extraction;

  /* TODO(fclem): Public. */

  /** Current rendering context. Avoid too many lookups while drawing. */

  /** Evaluated Depsgraph. */
  Depsgraph *depsgraph = nullptr;
  /** Evaluated Scene. */
  Scene *scene = nullptr;
  /** Evaluated ViewLayer. */
  ViewLayer *view_layer = nullptr;

  /**
   * Last resort (some functions take this as an arg so we can't easily avoid).
   * May be nullptr when used for selection or depth buffer.
   */
  const bContext *evil_C = nullptr;
  /** Can be nullptr depending on context. */
  ARegion *region = nullptr;
  /** Can be nullptr depending on context. */
  SpaceLink *space_data = nullptr;
  /** Can be nullptr depending on context. */
  RegionView3D *rv3d = nullptr;
  /** Can be nullptr depending on context. */
  View3D *v3d = nullptr;
  /* Active tool in the current context. Might be nullptr. */
  bToolRef *active_tool = nullptr;
  /** Use 'object_edit' for edit-mode */
  Object *obact = nullptr;
  Object *object_pose = nullptr;
  Object *object_edit = nullptr;

  eObjectMode object_mode = OB_MODE_OBJECT;

 public:
  /**
   * If `viewport` is not specified, `DRWData` will be considered temporary and discarded on exit.
   * If `C` is nullptr, it means that the context is **not** associated with any UI or operator.
   * If `region` is nullptr, it will be sourced from the context `C` or left as nullptr otherwise.
   * If `v3d` is nullptr, it will be sourced from the context `C` or left as nullptr otherwise.
   */
  DRWContext(Mode mode,
             Depsgraph *depsgraph,
             GPUViewport *viewport,
             const bContext *C = nullptr,
             ARegion *region = nullptr,
             View3D *v3d = nullptr);
  DRWContext(Mode mode,
             Depsgraph *depsgraph,
             const int2 size = {1, 1},
             const bContext *C = nullptr,
             ARegion *region = nullptr,
             View3D *v3d = nullptr);

  ~DRWContext();

  /**
   * Acquire `data` and `view_data_active`.
   * Needs to be called before enabling any draw engine.
   * IMPORTANT: This can be called multiple times before release_data.
   * IMPORTANT: This must be called with an active GPUContext.
   */
  void acquire_data();

  /**
   * Make sure to release acquired DRWData. If created on the fly, make sure to destroy them.
   * IMPORTANT: This needs to be called with the same active GPUContext `acquire_data()` was called
   * with.
   */
  void release_data();

  /**
   * Enable engines from context. Not needed for Mode::RENDER and Mode::CUSTOM.
   *
   * `render_engine_type` specify the engine to use in OB_MATERIAL or OB_RENDER modes.
   * `gpencil_engine_needed` should be set to true if the grease pencil engine is needed.
   */
  void enable_engines(bool gpencil_engine_needed = false,
                      RenderEngineType *render_engine_type = nullptr);

  /** Free unused engine data. */
  void engines_data_validate();

  using iter_callback_t =
      ::std::function<void(struct DupliCacheManager &, struct ExtractionGraph &)>;

  /** Run the sync phase with data extraction. iter_callback defines which object to sync. */
  void sync(iter_callback_t iter_callback);
  /** Run enabled engine init and sync callbacks. iter_callback defines which object to sync. */
  void engines_init_and_sync(iter_callback_t iter_callback);
  /** Run enabled engine init and draw scene callbacks. */
  void engines_draw_scene();

  static DRWContext &get_active()
  {
    return *g_context;
  }

  float2 viewport_size_get() const
  {
    return size;
  }

  /** Return true if any #DRWContext is active on this thread. */
  static bool is_active()
  {
    return g_context != nullptr;
  }

  bool is_select() const
  {
    return ELEM(mode, SELECT_OBJECT, SELECT_OBJECT_MATERIAL, SELECT_EDIT_MESH);
  }
  bool is_material_select() const
  {
    return ELEM(mode, SELECT_OBJECT_MATERIAL);
  }
  bool is_depth() const
  {
    return ELEM(mode, DEPTH, DEPTH_ACTIVE_OBJECT);
  }
  bool is_image_render() const
  {
    return ELEM(mode, VIEWPORT_RENDER, RENDER);
  }
  bool is_scene_render() const
  {
    return ELEM(mode, RENDER);
  }
  bool is_viewport_image_render() const
  {
    return ELEM(mode, VIEWPORT_RENDER);
  }
  bool is_viewport_xr() const
  {
    return ELEM(mode, VIEWPORT_XR);
  }
  float last_sync_time() const
  {
    return last_sync_time_;
  }
  float last_submission_time() const
  {
    return last_submission_time_;
  }

  /** True if current viewport is drawn during playback. */
  bool is_playback() const;
  /** True if current viewport is drawn during navigation operator. */
  bool is_navigating() const;
  /** True if current viewport is drawn during painting operator. */
  bool is_painting() const;
  /** True if current viewport is drawn during transforming operator. */
  bool is_transforming() const;
  /** True if viewport compositor is enabled when drawing with this context. */
  bool is_viewport_compositor_used() const;
  bool is_background_drawing() const; //UPBGE
};

/** \} */

const DRWContext *DRW_context_get();

/*****************************UPBGE***********************************/
void DRW_game_render_loop(struct bContext *C,
                          struct GPUViewport *viewport,
                          struct Depsgraph *depsgraph,
                          const struct rcti *window,
                          bool is_overlay_pass);

/** True while executing inside DRW_game_render_loop (game render path, main or overlay pass).
 * Used to gate game-only EEVEE behavior (e.g. Fase B1 temporal accumulation resets). */
bool DRW_game_render_loop_is_active();

/** UPBGE Fase B1: true when BGE_TAA_RESET=1 (restore legacy per-frame TAA accumulation resets
 * and the convergence freeze in game). Default (unset or 0) keeps temporal accumulation alive
 * during camera motion and depsgraph updates. */
bool DRW_bge_taa_legacy_reset();

void DRW_game_python_loop_end(struct ViewLayer *view_layer);

/* Game render loop instrumentation (UPBGE/Blitz-Engine).
 * Enabled with env var BGE_RENDER_PROFILE=1. Timings are accumulated per game frame
 * and dumped as averages every `dump_interval` frames. All accumulation is a no-op
 * when disabled (single bool check). */
struct DRWGameProfileStats {
  /* True when timers should be collected: BGE_RENDER_PROFILE or BGE_GPU_PROFILE is set. */
  bool enabled = false;
  /* True when the periodic text dump is active (BGE_RENDER_PROFILE only). */
  bool dump_enabled = false;
  /* Optional log file. Set when BGE_RENDER_PROFILE is a file path instead of a boolean.
   * The game runtime may re-attach stdout to a console, so writing to our own file is
   * the only reliable capture. Null means stdout. */
  FILE *log_file = nullptr;
  int frame_count = 0;
  int dump_interval = 60;
  int samples_per_frame = 0;
  int camera_passes = 0;
  /* draw_context.cc: DRW_game_render_loop. */
  float t_acquire = 0.0f;
  float t_sync = 0.0f;
  float t_draw = 0.0f;
  float t_release = 0.0f;
  /* engines_init_and_sync() breakdown. */
  float t_sync_init_begin = 0.0f;
  float t_sync_objects = 0.0f;
  float t_sync_end = 0.0f;
  /* eevee_instance.cc. */
  float t_eevee_init = 0.0f;
  float t_eevee_begin_sync = 0.0f;
  float t_eevee_object_sync = 0.0f;
  float t_eevee_end_sync = 0.0f;
  /* eevee render_sample(). */
  float t_rs_probes = 0.0f;
  float t_rs_main_view = 0.0f;
  float t_rs_misc = 0.0f;
  /* Fase 3: breakdown of ShadingView::render() stages (the content of main_view.render()). */
  float t_sv_setup = 0.0f;      /* acquire fbs/buffers + clears. */
  float t_sv_lights = 0.0f;     /* background clear, lights.set_view, hiz source. */
  float t_sv_volume_pre = 0.0f; /* volume.draw_prepass. */
  float t_sv_deferred = 0.0f;   /* pipelines.deferred.render. */
  float t_sv_volume = 0.0f;     /* volume.draw_compute + draw_resolve. */
  float t_sv_ao = 0.0f;         /* ambient_occlusion.render_pass. */
  float t_sv_forward = 0.0f;    /* pipelines.forward.render. */
  float t_sv_postfx_film = 0.0f;/* render_postfx + film.accumulate. */
  /* Fase 3: breakdown inside DeferredLayer::render (the content of the deferred stage). */
  float t_df_setup = 0.0f;      /* framebuffer/stencil clears + prepass. */
  float t_df_shadows = 0.0f;    /* hiz swap/update + volume/sphere probes set_view + shadows.render. */
  float t_df_gbuffer = 0.0f;    /* gbuffer bind + submit(gbuffer_ps). */
  float t_df_eval_light = 0.0f; /* direct radiance acquire + eval_light + subsurface submit. */
  float t_df_denoise = 0.0f;    /* shadow denoise temporal + bilateral submits. */
  float t_df_combine = 0.0f;    /* combine submit + feedback copies. */
  /* KX_Scene.cpp RenderAfterCameraSetup(). */
  float t_kx_tag_loop = 0.0f;
  float t_kx_tag_eval = 0.0f;
  float t_kx_depsgraph = 0.0f;
  float t_kx_2dfilter_blit = 0.0f;
  int64_t n_objects_iter = 0;
  int64_t n_objects_populated = 0;
  int64_t n_kx_objects = 0;
  /* Fase 2c: frustum culling potential (objects inside/outside camera frustum). */
  int64_t n_frustum_in = 0;
  int64_t n_frustum_out = 0;
  /* Fase 2c: last computed shadow expand (meters). Negative = culling disabled. */
  float shadow_expand = -1.0f;
  /* How many lamps EEVEE's object_sync actually receives per frame (Fase 2c diagnostics). */
  int64_t n_eevee_synced_lights = 0;
  /* Fase B1 diagnostics: how often each sampling.reset() trigger fired per frame
   * (camera_has_motion / depsgraph update count) and the resulting sampling state.
   * Fase 0 (GPU plan): split trigger detection from the reset actually applied,
   * since B1 suppresses the reset during the game render loop. */
  float n_taa_cam_motion_trigger = 0.0f;
  float n_taa_cam_reset_applied = 0.0f;
  float n_taa_depsgraph_trigger = 0.0f;
  float n_taa_depsgraph_reset_applied = 0.0f;
  float bge_viewport_sample = 0.0f;
  float bge_interactive_mode = 0.0f;

  void reset_frame();
  void dump_frame();
};

DRWGameProfileStats &DRW_game_profile_get();

/* UPBGE Fase 0 (PLANO_PERFORMANCE_GPU_ESCALABILIDADE §3.1): camera propagation chain trace.
 * Enabled with env var BGE_CAM_TRACE=<file.jsonl>. Writes one JSON line per stage per frame,
 * all sharing the same "f" frame id, so the chain KX SceneGraph -> ob_orig -> ob_eval ->
 * rv3d->viewmat -> EEVEE VelocityModule can be validated stage by stage.
 * No-op when the env var is unset (single bool check per call).
 * `m16` is a 16-float column-major matrix (or nullptr for event-only stages). */
void DRW_bge_cam_trace_begin_frame(bool use_viewport_render);
void DRW_bge_cam_trace_stage(const char *stage,
                             const char *camera_name,
                             const float *m16,
                             bool dirty_or_flag,
                             const char *extra_json);

/* UPBGE GPU plan §5: asynchronous GPU timestamp telemetry + CPU wait buckets + GPU work
 * counters. Enabled with env var BGE_GPU_PROFILE=<file.jsonl> (a boolean-like value writes
 * to stdout). All entry points are near-zero-cost no-ops when disabled.
 * Emitted JSONL record types:
 *  - "header": exe/gpu/driver/timestamp_period_ns (config fingerprint).
 *  - "cpu_frame": per-frame CPU wait buckets, DRW timers and work counters.
 *  - "gpu_frame": per-frame GPU pass durations, keyed to the frame they were recorded for
 *    (published a few frames later, never blocking).
 * Frame ids are 1-based, same convention as BGE_CAM_TRACE (Python bench frames are 0-based). */
bool DRW_game_gpu_profile_is_enabled();
/* Called from KX_KetsjiEngine::BeginFrame, after the (render-ahead) swap of the previous
 * frame: polls finished GPU frames, then starts the new frame's GPU timestamp recording. */
void DRW_game_gpu_profile_begin_frame();
/* Called from KX_KetsjiEngine::EndFrame: emits the "cpu_frame" record. */
void DRW_game_gpu_profile_end_frame();
/* Blocking flush of pending GPU profile frames; call once at engine shutdown. */
void DRW_game_gpu_profile_flush();

/* GPU work counters filled by the draw engine / game engine (UPBGE GPU plan §5.5).
 * Reset and emitted per frame by the BGE_GPU_PROFILE writer. */
struct DRWGameWorkCounters {
  /* eevee_shadow.cc (from the asynchronously polled ShadowStatistics). */
  int shadow_page_used = 0;
  int shadow_page_update = 0;
  int shadow_page_allocated = 0;
  int shadow_page_rendered = 0;
  int shadow_view_needed = 0;
  bool shadow_stats_valid = false;
  /* eevee_raytrace.cc. */
  int rt_closure_bins_active = 0;
  bool rt_fast_gi_active = false;
  /* KX_GameObject::UpdateLod. */
  int lod_switches = 0;
  /* LOD-selected meshes before draw culling; triangles are mesh polygon counts. */
  struct LodLevelStats {
    uint64_t object_count = 0;
    uint64_t mesh_triangles = 0;
  };
  std::vector<LodLevelStats> lod_levels;
  uint64_t view_work_dropped = 0;
  struct ViewWorkResult {
    uint64_t source_frame = 0;
    uint32_t invocation = 0;
    uint32_t view_index = 0;
    uint32_t view_capacity = 0;
    uint64_t triangles_submitted = 0;
    bool valid = false;
    bool shadow = false;
    bool shadow_view_active = false;
    uint32_t shadow_tilemap_data_index = 0;
    uint32_t shadow_light_resource_id = 0;
    uint32_t shadow_light_tilemap_index = 0;
    uint32_t shadow_projection_type = 0;
    uint32_t shadow_tilemap_lod = 0;
  };
  std::vector<ViewWorkResult> view_work_results;

  void reset_frame();
  void add_lod_level(unsigned int level, uint64_t mesh_triangles);
};

DRWGameWorkCounters &DRW_game_work_counters_get();

enum class DRWGameViewWorkPhase : uint8_t {
  Camera,
  Shadow,
};

struct DRWGameViewWorkContext {
  uint32_t result_base = 0;
  uint32_t view_count = 0;
  bool enabled = false;
};

class DRWGameViewWorkScope {
  bool pushed_ = false;

 public:
  DRWGameViewWorkScope(DRWGameViewWorkPhase phase,
                       uint32_t view_count,
                       uint32_t logical_view_index_base = 0);
  ~DRWGameViewWorkScope();

  DRWGameViewWorkScope(const DRWGameViewWorkScope &) = delete;
  DRWGameViewWorkScope &operator=(const DRWGameViewWorkScope &) = delete;
};

DRWGameViewWorkContext DRW_game_view_work_context_get();
gpu::StorageBuf *DRW_game_view_work_buffer_get();
const int *DRW_game_view_work_result_base_ptr_get();
void DRW_game_view_work_add_direct_triangles(uint64_t triangles, bool valid);
void DRW_game_view_work_invalidate();

/* RAII scoped timer: accumulates seconds into `dest` on scope exit.
 * When `enabled` is false, timings are written to a throwaway slot (near-zero cost). */
class DRWGameProfileTimer {
 public:
  DRWGameProfileTimer(bool enabled, float &dest)
      : dest_(enabled ? dest : dummy_dest()), t0_(std::chrono::steady_clock::now())
  {
  }
  explicit DRWGameProfileTimer(float &dest)
      : dest_(dest), t0_(std::chrono::steady_clock::now())
  {
  }
  ~DRWGameProfileTimer()
  {
    dest_ += std::chrono::duration<float>(std::chrono::steady_clock::now() - t0_).count();
  }

 private:
  static float &dummy_dest()
  {
    static float dummy = 0.0f;
    return dummy;
  }
  float &dest_;
  std::chrono::steady_clock::time_point t0_;
};

#define DRW_PROFILE_SCOPE(dest) DRWGameProfileTimer _drw_profile_timer(dest)
void DRW_game_viewport_render_loop_end();
void DRW_transform_to_display_image_render(gpu::Texture *tex);


/* Viewport render debug  */
void DRW_start_debug_bge_viewport();
void DRW_end_debug_bge_viewport();
void DRW_debug_line_bge(const float v1[3], const float v2[3], const float color[4]);
void DRW_debug_box_2D_bge(const float xco, const float yco, const float xsize, const float ysize);
void DRW_debug_text_2D_bge(const float xco, const float yco, const char *str);
void drw_debug_draw_bge(Scene *scene);
void DRW_schedule_mesh_gpu_free(struct Mesh *mesh);
/*********/

/**************************END OF UPBGE*******************************/

}  // namespace blender
