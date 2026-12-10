# SPDX-FileCopyrightText: 2009-2023 Blender Authors
#
# SPDX-License-Identifier: GPL-2.0-or-later

import bpy
from bpy.types import Panel
from bpy.app.translations import contexts as i18n_contexts
from rna_prop_ui import PropertyPanel
from bpy_extras.node_utils import find_node_input
from bl_ui.space_properties import PropertiesAnimationMixin


class WorldButtonsPanel:
    bl_space_type = 'PROPERTIES'
    bl_region_type = 'WINDOW'
    bl_context = "world"
    # COMPAT_ENGINES must be defined in each subclass, external engines can add themselves here

    @classmethod
    def poll(cls, context):
        return (context.world and context.engine in cls.COMPAT_ENGINES)


class WORLD_PT_context_world(WorldButtonsPanel, Panel):
    bl_label = ""
    bl_options = {'HIDE_HEADER'}
    COMPAT_ENGINES = {
        'BLENDER_RENDER',
        'BLENDER_EEVEE',
        'BLENDER_WORKBENCH',
    }

    @classmethod
    def poll(cls, context):
        return (context.engine in cls.COMPAT_ENGINES)

    def draw(self, context):
        layout = self.layout

        scene = context.scene
        world = context.world
        space = context.space_data

        if scene:
            layout.template_ID(scene, "world", new="world.new")
        elif world:
            layout.template_ID(space, "pin_id")


class EEVEE_WORLD_PT_mist(WorldButtonsPanel, Panel):
    bl_label = "Mist Pass"
    bl_options = {'DEFAULT_CLOSED'}
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    @classmethod
    def poll(cls, context):
        engine = context.engine
        return context.world and (engine in cls.COMPAT_ENGINES)

    def draw(self, context):
        layout = self.layout
        layout.use_property_split = True

        world = context.world

        col = layout.column(align=True)
        col.prop(world.mist_settings, "start")
        col.prop(world.mist_settings, "depth")

        col = layout.column()
        col.prop(world.mist_settings, "falloff")


class WORLD_PT_animation(WorldButtonsPanel, PropertiesAnimationMixin, PropertyPanel, Panel):
    COMPAT_ENGINES = {
        'BLENDER_RENDER',
        'BLENDER_EEVEE',
        'BLENDER_WORKBENCH',
    }

    def draw(self, context):
        layout = self.layout
        layout.use_property_split = True
        layout.use_property_decorate = False

        # WorldButtonsPanel.poll ensures this is not None.
        world = context.world

        col = layout.column(align=True)
        col.label(text="World")
        self.draw_action_and_slot_selector(context, col, world)

        if node_tree := world.node_tree:
            col = layout.column(align=True)
            col.label(text="Shader Node Tree")
            self.draw_action_and_slot_selector(context, col, node_tree)


class WORLD_PT_custom_props(WorldButtonsPanel, PropertyPanel, Panel):
    COMPAT_ENGINES = {
        'BLENDER_RENDER',
        'BLENDER_EEVEE',
        'BLENDER_WORKBENCH',
    }
    _context_path = "world"
    _property_type = bpy.types.World


class EEVEE_WORLD_PT_surface(WorldButtonsPanel, Panel):
    bl_label = "Surface"
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    @classmethod
    def poll(cls, context):
        engine = context.engine
        return context.world and (engine in cls.COMPAT_ENGINES)

    def draw(self, context):
        layout = self.layout

        world = context.world

        layout.separator()

        layout.use_property_split = True

        ntree = world.node_tree
        node = ntree.get_output_node('EEVEE')

        if node:
            input = find_node_input(node, "Surface")
            if input:
                layout.template_node_view(ntree, node, input)
            else:
                layout.label(text="Incompatible output node")
        else:
            layout.label(text="No output node")


class EEVEE_WORLD_PT_volume(WorldButtonsPanel, Panel):
    bl_label = "Volume"
    bl_translation_context = i18n_contexts.id_id
    bl_options = {'DEFAULT_CLOSED'}
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    @classmethod
    def poll(cls, context):
        engine = context.engine
        world = context.world
        return world and (engine in cls.COMPAT_ENGINES)

    def draw(self, context):
        layout = self.layout

        world = context.world
        ntree = world.node_tree
        node = ntree.get_output_node('EEVEE')

        layout.use_property_split = True

        if world.use_eevee_finite_volume:
            layout.operator("world.convert_volume_to_mesh", icon='WORLD', text="Convert Volume")

        if node:
            input = find_node_input(node, "Volume")
            if input:
                layout.template_node_view(ntree, node, input)
            else:
                layout.label(text="Incompatible output node")
        else:
            layout.label(text="No output node")


class EEVEE_WORLD_PT_settings(WorldButtonsPanel, Panel):
    bl_label = "Settings"
    bl_options = {'DEFAULT_CLOSED'}
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    @classmethod
    def poll(cls, context):
        engine = context.engine
        world = context.world
        return world and (engine in cls.COMPAT_ENGINES)

    def draw(self, context):
        pass


class EEVEE_WORLD_PT_lightprobe(WorldButtonsPanel, Panel):
    bl_label = "Light Probe"
    bl_parent_id = "EEVEE_WORLD_PT_settings"
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    def draw(self, context):
        layout = self.layout

        world = context.world

        layout.use_property_split = True
        layout.prop(world, "probe_resolution", text="Resolution")


class EEVEE_WORLD_PT_sun(WorldButtonsPanel, Panel):
    bl_label = "Sun"
    bl_parent_id = "EEVEE_WORLD_PT_settings"
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    def draw(self, context):
        layout = self.layout

        world = context.world

        layout.use_property_split = True
        layout.prop(world, "sun_threshold", text="Threshold")
        layout.prop(world, "sun_angle", text="Angle")


class EEVEE_WORLD_PT_sun_shadow(WorldButtonsPanel, Panel):
    bl_label = "Shadow"
    bl_parent_id = "EEVEE_WORLD_PT_sun"
    bl_options = {'DEFAULT_CLOSED'}
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    def draw_header(self, context):
        world = context.world
        self.layout.prop(world, "use_sun_shadow", text="")

    def draw(self, context):
        layout = self.layout
        layout.use_property_split = True

        world = context.world

        col = layout.column(align=False, heading="Jitter")
        row = col.row(align=True)
        sub = row.row(align=True)
        sub.prop(world, "use_sun_shadow_jitter", text="")
        sub = sub.row(align=True)
        sub.active = world.use_sun_shadow_jitter
        sub.prop(world, "sun_shadow_jitter_overblur", text="Overblur")

        col.separator()

        col = layout.column()
        col.prop(world, "sun_shadow_filter_radius", text="Filter")
        col.prop(world, "sun_shadow_maximum_resolution", text="Resolution Limit")


class WORLD_PT_viewport_display(WorldButtonsPanel, Panel):
    bl_label = "Viewport Display"
    bl_options = {'DEFAULT_CLOSED'}
    bl_order = 10

    @classmethod
    def poll(cls, context):
        return context.world

    def draw(self, context):
        layout = self.layout
        layout.use_property_split = True
        world = context.world
        layout.prop(world, "color")


def _sky_config_modules():
    from bge_extras.sky import config as sky_config
    from bge_extras.sky import controller as sky_controller
    from bge_extras.sky import profile as sky_profile
    return sky_config, sky_controller, sky_profile


def _context_world(context):
    return getattr(context, "world", None) or getattr(getattr(context, "scene", None), "world", None)


class WORLD_OT_sky_texture_configure(bpy.types.Operator):
    bl_idname = "world.sky_texture_configure"
    bl_label = "Configure Sky Texture"
    bl_description = "Create or replace the persistent Sky Texture game controller configuration"
    bl_options = {'REGISTER', 'UNDO'}

    preset: bpy.props.EnumProperty(
        name="Profile",
        items=(
            ('NEUTRAL', "Neutral", "Keep atmospheric channels fixed at their authored values"),
            ('DAY_CYCLE', "Day Cycle", "Apply the built-in day-cycle atmospheric profile"),
        ),
        default='NEUTRAL',
    )

    @classmethod
    def poll(cls, context):
        return _context_world(context) is not None

    def execute(self, context):
        sky_config, sky_controller, sky_profile = _sky_config_modules()
        world = _context_world(context)
        node, issues = sky_controller.resolve_node(world)
        errors = [issue for issue in issues if issue.severity == "ERROR"]
        if errors:
            self.report({'ERROR'}, "Cannot find a usable Sky Texture node: %s" % errors[0].message)
            return {'CANCELLED'}

        config = sky_config.SkyConfig(
            automatic=True,
            node_name=node.name,
            channels=sky_profile.preset_channels(
                "day_cycle_v1" if self.preset == 'DAY_CYCLE' else "neutral_v1"))
        try:
            sky_config.save(world, config)
        except ValueError as exc:
            self.report({'ERROR'}, str(exc))
            return {'CANCELLED'}
        self.report({'INFO'}, "Sky Texture game controller configured")
        return {'FINISHED'}


class WORLD_OT_sky_texture_toggle(bpy.types.Operator):
    bl_idname = "world.sky_texture_toggle"
    bl_label = "Toggle Sky Texture Controller"
    bl_description = "Enable or disable automatic Sky Texture updates for this World"
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return _context_world(context) is not None

    def execute(self, context):
        sky_config, _, _ = _sky_config_modules()
        world = _context_world(context)
        config = sky_config.load(world)
        if config is None:
            self.report({'ERROR'}, "Configure a Sky Texture controller first")
            return {'CANCELLED'}
        config.automatic = not config.automatic
        try:
            sky_config.save(world, config)
        except ValueError as exc:
            self.report({'ERROR'}, str(exc))
            return {'CANCELLED'}
        self.report({'INFO'}, "Sky Texture controller %s" %
                    ("enabled" if config.automatic else "disabled"))
        return {'FINISHED'}


class WORLD_PT_sky_texture_game(WorldButtonsPanel, Panel):
    bl_label = "Sky Texture for Games"
    bl_options = {'DEFAULT_CLOSED'}
    bl_order = 9
    COMPAT_ENGINES = {'BLENDER_EEVEE'}

    @classmethod
    def poll(cls, context):
        return _context_world(context) is not None and context.engine in cls.COMPAT_ENGINES

    def draw(self, context):
        layout = self.layout
        world = _context_world(context)
        sky_config, _, _ = _sky_config_modules()
        config = sky_config.load(world)

        if config is None:
            layout.label(text="No game controller configured")
            row = layout.row(align=True)
            op = row.operator("world.sky_texture_configure", text="Neutral Profile")
            op.preset = 'NEUTRAL'
            op = row.operator("world.sky_texture_configure", text="Day Cycle")
            op.preset = 'DAY_CYCLE'
            return

        row = layout.row(align=True)
        row.operator(
            "world.sky_texture_toggle",
            text="Disable" if config.automatic else "Enable",
            icon='CHECKMARK' if config.automatic else 'X')
        op = row.operator("world.sky_texture_configure", text="Reset Profile")
        op.preset = 'NEUTRAL'

        layout.label(text="Automatic updates: %s" % ("On" if config.automatic else "Off"))
        layout.use_property_split = True
        col = layout.column(align=True)
        col.label(text="Solar location")
        col.label(text="Latitude: %.4f deg" % config.latitude)
        col.label(text="Longitude: %.4f deg" % config.longitude)
        col.label(text="UTC offset: %+.2f h%s" %
                  (config.utc_offset, " (DST)" if config.dst else ""))
        col.label(text="Date and time")
        col.label(text="%04d-%02d-%02d  %.2f h" %
                  (config.year, config.month, config.day, config.hour))
        col.label(text="Atmospheric profile")
        for name, channel in config.channels.items():
            label = name.replace("_", " ").title()
            if channel.mode == "FIXED":
                col.label(text="%s: %.3f" % (label, channel.base * channel.multiplier))
            else:
                col.label(text="%s: curve (x %.3f)" %
                          (label, channel.base * channel.multiplier))


classes = (
    WORLD_PT_context_world,
    EEVEE_WORLD_PT_surface,
    EEVEE_WORLD_PT_volume,
    EEVEE_WORLD_PT_mist,
    EEVEE_WORLD_PT_settings,
    EEVEE_WORLD_PT_lightprobe,
    EEVEE_WORLD_PT_sun,
    EEVEE_WORLD_PT_sun_shadow,
    WORLD_PT_sky_texture_game,
    WORLD_PT_viewport_display,
    WORLD_PT_animation,
    WORLD_PT_custom_props,
    WORLD_OT_sky_texture_configure,
    WORLD_OT_sky_texture_toggle,
)

if __name__ == "__main__":  # only for live edit.
    from bpy.utils import register_class
    for cls in classes:
        register_class(cls)
