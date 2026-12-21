"""FFT authoring through Blender's existing Ocean modifier and cache baker."""

from array import array
import json
import os
import time

import bpy


RUNTIME_MANIFEST = "runtime.json"
RUNTIME_HEIGHTS = "heights.f32"
_BAKE_START = {}


def ensure_fft_source(context):
    settings = context.scene.blitz_ocean
    source = settings.fft_source
    if source is None:
        mesh = bpy.data.meshes.new("Blitz Ocean FFT Source Mesh")
        mesh.from_pydata([(0, 0, 0)], [], [])
        source = bpy.data.objects.new("Blitz Ocean FFT Source", mesh)
        context.scene.collection.objects.link(source)
        settings.fft_source = source
    modifier = next((item for item in source.modifiers if item.type == 'OCEAN'), None)
    if modifier is None:
        modifier = source.modifiers.new("Ocean FFT Cache", 'OCEAN')
    modifier.geometry_mode = 'GENERATE'
    modifier.resolution = settings.fft_resolution
    modifier.viewport_resolution = settings.fft_resolution
    modifier.spatial_size = int(round(settings.fft_spatial_size))
    modifier.wave_scale = settings.amplitude
    modifier.choppiness = settings.steepness
    modifier.wind_velocity = max(0.1, settings.speed * 20.0)
    modifier.use_normals = True
    modifier.use_foam = True
    modifier.foam_coverage = settings.foam_coverage
    modifier.foam_layer_name = "ocean_fft_foam"
    if modifier.filepath in ("", "//"):
        modifier.filepath = "//blitz_ocean_cache"
    return source, modifier


def _animate_bake_time(context, modifier):
    """The native baker samples animation, not the scene's current time directly."""
    fps = max(1, context.scene.render.fps)
    start = context.scene.frame_start
    end = context.scene.frame_end
    modifier.time = start / fps * context.scene.blitz_ocean.time_scale
    modifier.keyframe_insert(data_path="time", frame=start)
    modifier.time = end / fps * context.scene.blitz_ocean.time_scale
    modifier.keyframe_insert(data_path="time", frame=end)
    animation = modifier.id_data.animation_data
    if animation is None or animation.action is None:
        return
    action = animation.action
    if hasattr(action, "fcurves"):
        curves = list(action.fcurves)
    else:
        curves = []
        for layer in action.layers:
            for strip in layer.strips:
                for channelbag in strip.channelbags:
                    curves.extend(channelbag.fcurves)
    for curve in curves:
        if curve.data_path == 'modifiers["%s"].time' % modifier.name:
            for key in curve.keyframe_points:
                key.interpolation = 'LINEAR'


def cache_paths(context):
    _source, modifier = ensure_fft_source(context)
    directory = bpy.path.abspath(modifier.filepath)
    return {
        'displacement': os.path.join(directory, "disp_{frame:04d}.exr"),
        'normal': os.path.join(directory, "normal_{frame:04d}.exr"),
        'foam': os.path.join(directory, "foam_{frame:04d}.exr"),
        'frame_start': context.scene.frame_start,
        'frame_end': context.scene.frame_end,
    }


def cache_is_complete(context):
    _source, modifier = ensure_fft_source(context)
    started = _BAKE_START.get(modifier.as_pointer())
    paths = cache_paths(context)
    for kind in ('displacement', 'normal', 'foam'):
        pattern = paths[kind]
        if pattern is None:
            return False
        for frame in range(paths['frame_start'], paths['frame_end'] + 1):
            filename = pattern.format(frame=frame)
            if not os.path.isfile(filename) or os.path.getsize(filename) == 0:
                return False
            if started is not None and os.path.getmtime(filename) < started:
                return False
    return True


def bake_fft(context):
    source, modifier = ensure_fft_source(context)
    modifier.frame_start = context.scene.frame_start
    modifier.frame_end = context.scene.frame_end
    _animate_bake_time(context, modifier)
    context.view_layer.objects.active = source
    source.select_set(True)
    bpy.ops.object.ocean_bake(modifier=modifier.name, free=True)
    _BAKE_START[modifier.as_pointer()] = time.time()
    bpy.ops.object.ocean_bake(modifier=modifier.name)
    source.hide_render = True
    source.hide_set(True)
    return cache_paths(context)


def _wait_until_stable(filename, timeout=30.0):
    """Avoid memory-mapping an EXR while the native worker is still writing it."""
    deadline = time.monotonic() + timeout
    previous_size = -1
    while time.monotonic() < deadline:
        size = os.path.getsize(filename)
        if size > 0 and size == previous_size:
            return
        previous_size = size
        time.sleep(0.05)
    raise TimeoutError(f"O arquivo FFT não terminou de ser gravado: {filename}")


def export_runtime_cache(context):
    """Export vertical displacement to a compact, bpy-independent runtime cache."""
    paths = cache_paths(context)
    directory = os.path.dirname(paths['displacement'])
    os.makedirs(directory, exist_ok=True)
    frames = []
    width = height = None
    for frame in range(paths['frame_start'], paths['frame_end'] + 1):
        filename = paths['displacement'].format(frame=frame)
        _wait_until_stable(filename)
        image = bpy.data.images.load(filename, check_existing=False)
        try:
            image.colorspace_settings.name = 'Non-Color'
            size = tuple(image.size)
            if len(image.pixels) == 0 or size[0] == 0 or size[1] == 0:
                raise RuntimeError(f"Não foi possível ler o cache FFT: {filename}")
            if width is None:
                width, height = size
            elif size != (width, height):
                raise RuntimeError("Todos os frames FFT precisam ter a mesma resolução")
            pixels = array('f', [0.0]) * (width * height * 4)
            image.pixels.foreach_get(pixels)
            # Ocean EXR: X horizontal, Y vertical, Z horizontal. Blender images are bottom-up.
            frames.extend(pixels[index] for index in range(1, len(pixels), 4))
        finally:
            bpy.data.images.remove(image)

    heights_path = os.path.join(directory, RUNTIME_HEIGHTS)
    with open(heights_path, "wb") as output:
        array('f', frames).tofile(output)
    manifest = {
        "version": 1,
        "width": width,
        "height": height,
        "frame_start": paths['frame_start'],
        "frame_end": paths['frame_end'],
        "fps": max(1, context.scene.render.fps),
        "time_scale": context.scene.blitz_ocean.time_scale,
        "spatial_size": context.scene.blitz_ocean.fft_spatial_size,
        "heights": RUNTIME_HEIGHTS,
    }
    with open(os.path.join(directory, RUNTIME_MANIFEST), "w", encoding="utf-8") as output:
        json.dump(manifest, output, indent=2)
    return os.path.join(directory, RUNTIME_MANIFEST)


def update_root_cache(context):
    root = bpy.data.objects.get("Blitz Ocean")
    if root is not None:
        root["simulation_mode"] = context.scene.blitz_ocean.simulation_mode
        if context.scene.blitz_ocean.simulation_mode == 'FFT_BAKED':
            _source, modifier = ensure_fft_source(context)
            manifest_path = os.path.join(bpy.path.abspath(modifier.filepath), RUNTIME_MANIFEST)
            root["fft_runtime_manifest"] = bpy.path.relpath(manifest_path)
