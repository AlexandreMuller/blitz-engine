bl_info = {
    "name": "Blitz Infinite Ocean",
    "author": "Blitz-Engine",
    "version": (1, 0, 0),
    "blender": (5, 3, 0),
    "location": "View3D > Sidebar > Blitz Ocean",
    "description": "Infinite clipmap ocean, Gerstner waves, depth, foam and baked FFT",
    "category": "Game Engine",
}

import bpy
from bpy.props import StringProperty

from . import clipmap, fft, material, properties


class BLITZ_OCEAN_OT_create(bpy.types.Operator):
    bl_idname = "blitz.ocean_create"
    bl_label = "Criar / Reconstruir oceano"
    bl_description = "Substitui somente a coleção Blitz Ocean"
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        settings = context.scene.blitz_ocean
        paths = fft.cache_paths(context) if settings.simulation_mode == 'FFT_BAKED' else None
        if paths is not None and not fft.cache_is_complete(context):
            self.report({'ERROR'}, "Cache FFT incompleto. Execute Gerar cache FFT primeiro")
            return {'CANCELLED'}
        mat = material.create_material(context, paths)
        root = clipmap.create_clipmap(context, mat)
        for key in (
            "amplitude", "wavelength", "speed", "steepness", "wind_direction",
            "ocean_level", "time_scale", "simulation_mode",
        ):
            root[key] = getattr(settings, key)
        fft.update_root_cache(context)
        context.view_layer.objects.active = root
        root.select_set(True)
        try:
            bpy.ops.logic.python_component_register(
                component_name="blitz_ocean_runtime.ocean_component.OceanFollowComponent")
        except RuntimeError as error:
            self.report({'WARNING'}, f"Clipmap criado; registre o componente manualmente: {error}")
        self.report({'INFO'}, f"Oceano criado com {clipmap.triangle_count(root):,} triângulos")
        return {'FINISHED'}


class BLITZ_OCEAN_OT_material(bpy.types.Operator):
    bl_idname = "blitz.ocean_update_material"
    bl_label = "Atualizar material"
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        settings = context.scene.blitz_ocean
        paths = fft.cache_paths(context) if settings.simulation_mode == 'FFT_BAKED' else None
        if paths is not None and not fft.cache_is_complete(context):
            self.report({'ERROR'}, "Cache FFT incompleto. Execute Gerar cache FFT primeiro")
            return {'CANCELLED'}
        mat = material.create_material(context, paths)
        mat.update_tag()
        context.view_layer.update()
        fft.update_root_cache(context)
        return {'FINISHED'}


class BLITZ_OCEAN_OT_bake(bpy.types.Operator):
    bl_idname = "blitz.ocean_bake_fft"
    bl_label = "Gerar cache FFT"
    bl_description = "Usa o baker Ocean nativo para deslocamento, normais e espuma"
    bl_options = {'REGISTER'}

    def execute(self, context):
        try:
            fft.bake_fft(context)
        except RuntimeError as error:
            self.report({'ERROR'}, str(error))
            return {'CANCELLED'}

        def finish_when_ready():
            try:
                if not fft.cache_is_complete(context):
                    return 0.25
                fft.export_runtime_cache(context)
                fft.update_root_cache(context)
                material.create_material(context, fft.cache_paths(context))
            except (RuntimeError, ReferenceError) as error:
                print(f"Blitz Ocean: falha ao finalizar cache FFT: {error}")
            return None

        bpy.app.timers.register(finish_when_ready, first_interval=0.25)
        self.report({'INFO'}, "Bake FFT iniciado; o material será atualizado ao concluir")
        return {'FINISHED'}


class BLITZ_OCEAN_OT_validate(bpy.types.Operator):
    bl_idname = "blitz.ocean_validate"
    bl_label = "Validar clipmap"

    def execute(self, context):
        root = bpy.data.objects.get(clipmap.ROOT_NAME)
        if root is None:
            self.report({'ERROR'}, "Oceano não encontrado")
            return {'CANCELLED'}
        errors = clipmap.validate_clipmap(root)
        if errors:
            for error in errors:
                self.report({'ERROR'}, error)
            return {'CANCELLED'}
        self.report({'INFO'}, f"Clipmap válido: {clipmap.triangle_count(root):,} triângulos")
        return {'FINISHED'}


class BLITZ_OCEAN_PT_panel(bpy.types.Panel):
    bl_label = "Blitz Infinite Ocean"
    bl_idname = "BLITZ_OCEAN_PT_panel"
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = "Blitz Ocean"

    def draw(self, context):
        layout = self.layout
        settings = context.scene.blitz_ocean
        layout.operator("blitz.ocean_create", icon='MESH_GRID')
        layout.operator("blitz.ocean_validate", icon='CHECKMARK')
        box = layout.box()
        box.label(text="Geometria e LOD")
        for prop in ("resolution", "levels", "base_cell_size", "max_wave_height", "morph_start", "morph_end", "debug_lods"):
            box.prop(settings, prop)
        box = layout.box()
        box.label(text="Ondas")
        box.prop(settings, "simulation_mode")
        for prop in ("time_scale", "amplitude", "wavelength", "speed", "steepness", "wind_direction", "detail_strength"):
            box.prop(settings, prop)
        if settings.simulation_mode == 'FFT_BAKED':
            box.prop(settings, "fft_source")
            box.prop(settings, "fft_spatial_size")
            box.prop(settings, "fft_resolution")
            box.operator("blitz.ocean_bake_fft", icon='FILE_CACHE')
        box = layout.box()
        box.label(text="Água e espuma")
        for prop in ("shallow_color", "deep_color", "absorption", "depth_scale", "roughness", "ior", "refraction_strength", "foam_coverage", "foam_depth", "foam_decay"):
            box.prop(settings, prop)
        layout.operator("blitz.ocean_update_material", icon='MATERIAL')


CLASSES = (
    properties.BLITZ_OCEAN_Settings,
    BLITZ_OCEAN_OT_create,
    BLITZ_OCEAN_OT_material,
    BLITZ_OCEAN_OT_bake,
    BLITZ_OCEAN_OT_validate,
    BLITZ_OCEAN_PT_panel,
)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    properties.register()


def unregister():
    properties.unregister()
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)


if __name__ == "__main__":
    register()
