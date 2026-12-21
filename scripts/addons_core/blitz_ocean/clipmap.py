"""Static clipmap construction. Runtime code never rebuilds these meshes."""

import math
import bpy
from mathutils import Vector


ROOT_NAME = "Blitz Ocean"
PATCH_PREFIX = "Blitz Ocean LOD"
HORIZON_NAME = "Blitz Ocean Horizon"


def _smoothstep(edge0, edge1, value):
    t = max(0.0, min(1.0, (value - edge0) / max(1.0e-8, edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def _patch_data(resolution, cell_size, ring, morph_start, morph_end):
    half = resolution // 2
    hole = resolution // 4
    vertices = []
    coarse = []
    morph = []
    faces = []
    indices = {}

    def vertex(x, y):
        key = (x, y)
        if key in indices:
            return indices[key]
        index = len(vertices)
        indices[key] = index
        px = x * cell_size
        py = y * cell_size
        cx = math.floor(x / 2.0) * 2 * cell_size
        cy = math.floor(y / 2.0) * 2 * cell_size
        edge = max(abs(x), abs(y)) / max(1.0, float(half))
        vertices.append((px, py, 0.0))
        coarse.append((cx, cy, 0.0))
        morph.append(_smoothstep(morph_start, morph_end, edge))
        return index

    for y in range(-half, half):
        for x in range(-half, half):
            if ring and -hole <= x < hole and -hole <= y < hole:
                continue
            a = vertex(x, y)
            b = vertex(x + 1, y)
            c = vertex(x + 1, y + 1)
            d = vertex(x, y + 1)
            faces.append((a, b, c, d))
    return vertices, faces, coarse, morph


def _mesh_object(name, collection, data, material, bounds_height=0.0):
    vertices, faces, coarse, morph = data
    vertices = list(vertices)
    coarse = list(coarse)
    morph = list(morph)
    if bounds_height > 0.0:
        # Loose vertices affect culling bounds but produce no rendered primitives.
        vertices.extend(((0, 0, -bounds_height), (0, 0, bounds_height)))
        coarse.extend(((0, 0, -bounds_height), (0, 0, bounds_height)))
        morph.extend((0.0, 0.0))
    mesh = bpy.data.meshes.new(name + " Mesh")
    mesh.from_pydata(vertices, [], faces)
    mesh.update()

    attr = mesh.attributes.new("ocean_coarse", 'FLOAT_VECTOR', 'POINT')
    attr.data.foreach_set("vector", [component for value in coarse for component in value])
    attr = mesh.attributes.new("ocean_morph", 'FLOAT', 'POINT')
    attr.data.foreach_set("value", morph)

    obj = bpy.data.objects.new(name, mesh)
    collection.objects.link(obj)
    obj.data.materials.append(material)
    for polygon in mesh.polygons:
        polygon.use_smooth = True
    return obj


def _collection(scene):
    collection = bpy.data.collections.get(ROOT_NAME)
    if collection is None:
        collection = bpy.data.collections.new(ROOT_NAME)
        scene.collection.children.link(collection)
    return collection


def _remove_previous():
    collection = bpy.data.collections.get(ROOT_NAME)
    if collection is None:
        return
    for obj in list(collection.objects):
        mesh = obj.data if obj.type == 'MESH' else None
        bpy.data.objects.remove(obj, do_unlink=True)
        if mesh and mesh.users == 0:
            bpy.data.meshes.remove(mesh)
    bpy.data.collections.remove(collection)


def create_clipmap(context, material):
    """Return a configured root. Replaces only the addon-owned collection."""
    settings = context.scene.blitz_ocean
    _remove_previous()
    collection = _collection(context.scene)

    root = bpy.data.objects.new(ROOT_NAME, None)
    collection.objects.link(root)
    root.empty_display_type = 'PLAIN_AXES'
    root.empty_display_size = 2.0
    root.location.z = settings.ocean_level
    root["blitz_ocean_root"] = True
    root["resolution"] = settings.resolution
    root["base_cell_size"] = settings.base_cell_size
    root["levels"] = settings.levels
    root["ocean_level"] = settings.ocean_level
    root["max_wave_height"] = settings.max_wave_height
    root["time_scale"] = settings.time_scale
    root["component_module"] = "blitz_ocean_runtime.ocean_component"
    root["component_class"] = "OceanFollowComponent"

    lod_colors = (
        (0.10, 0.75, 0.20, 1.0), (0.10, 0.45, 0.95, 1.0),
        (0.95, 0.75, 0.10, 1.0), (0.95, 0.30, 0.10, 1.0),
        (0.75, 0.15, 0.90, 1.0), (0.10, 0.85, 0.85, 1.0),
        (0.90, 0.20, 0.40, 1.0), (0.55, 0.55, 0.55, 1.0),
        (0.35, 0.75, 0.45, 1.0), (0.75, 0.55, 0.30, 1.0),
    )

    for level in range(settings.levels):
        cell = settings.base_cell_size * (2 ** level)
        data = _patch_data(
            settings.resolution, cell, level > 0,
            settings.morph_start, settings.morph_end,
        )
        obj = _mesh_object(
            f"{PATCH_PREFIX} {level:02d}", collection, data, material,
            bounds_height=settings.max_wave_height,
        )
        obj.parent = root
        obj.color = lod_colors[level % len(lod_colors)]
        obj["ocean_lod"] = level
        obj["ocean_cell_size"] = cell
        # Shader displacement is not included in Blender's base bounds.
        # Keep an explicit conservative vertical extent for runtime systems.
        obj["ocean_bounds_min_z"] = -settings.max_wave_height
        obj["ocean_bounds_max_z"] = settings.max_wave_height

    horizon_extent = settings.horizon_distance
    last_cell = settings.base_cell_size * (2 ** (settings.levels - 1))
    inner = settings.resolution * 0.5 * last_cell
    outer = max(horizon_extent, inner * 1.01)
    # Four non-overlapping quads leave exactly the outermost clipmap square open.
    horizon_vertices = [
        (-outer, -outer, 0), (-inner, -outer, 0), (-inner, outer, 0), (-outer, outer, 0),
        (inner, -outer, 0), (outer, -outer, 0), (outer, outer, 0), (inner, outer, 0),
        (-inner, -outer, 0), (inner, -outer, 0), (inner, -inner, 0), (-inner, -inner, 0),
        (-inner, inner, 0), (inner, inner, 0), (inner, outer, 0), (-inner, outer, 0),
    ]
    horizon_data = (
        horizon_vertices,
        [(0, 1, 2, 3), (4, 5, 6, 7), (8, 9, 10, 11), (12, 13, 14, 15)],
        list(horizon_vertices),
        [0.0] * len(horizon_vertices),
    )
    horizon = _mesh_object(
        HORIZON_NAME, collection, horizon_data, material,
        bounds_height=settings.max_wave_height,
    )
    horizon.parent = root
    horizon["ocean_horizon"] = True
    horizon["ocean_lod"] = settings.levels
    horizon.color = lod_colors[settings.levels % len(lod_colors)]
    return root


def validate_clipmap(root):
    errors = []
    patches = [obj for obj in root.children if "ocean_lod" in obj and not obj.get("ocean_horizon")]
    if len(patches) != int(root.get("levels", 0)):
        errors.append("Quantidade de patches difere de levels")
    for obj in patches:
        mesh = obj.data
        if "ocean_coarse" not in mesh.attributes or "ocean_morph" not in mesh.attributes:
            errors.append(f"{obj.name}: atributos de morph ausentes")
        level = int(obj["ocean_lod"])
        resolution = int(root["resolution"])
        expected = resolution * resolution
        if level > 0:
            expected -= (resolution // 2) * (resolution // 2)
        if len(mesh.polygons) != expected:
            errors.append(f"{obj.name}: {len(mesh.polygons)} faces, esperado {expected}")
    return errors


def triangle_count(root):
    return sum(sum(len(poly.vertices) - 2 for poly in obj.data.polygons)
               for obj in root.children if obj.type == 'MESH')
