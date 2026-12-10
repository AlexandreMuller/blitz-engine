# SPDX-License-Identifier: GPL-2.0-or-later

"""
Sky Texture controller: drives sun position and the four atmosphere channels
of a World's Sky Texture node from a deterministic simulation clock.

The controller never reads ``bpy.context``: the World, node, scene and sun
object are explicit arguments. It writes a node property only when the value
it computes differs from the value it last published, so a paused clock or an
unchanged profile causes no writes (and no Sky Texture recomputation).
"""

import math
import weakref

from . import config as config_mod
from . import profile, solar
from .clock import SimClock
from .profile import Issue

__all__ = (
    "SkyController",
    "resolve_node",
    "find_conflicts",
    "bpy_object_sun_sync",
    "kx_object_sun_sync",
)

CONTROLLED_PROPERTIES = ("sun_rotation", "sun_elevation") + tuple(profile.CHANNELS)
_HALF_PI = math.pi / 2.0

# Sky models that use the density/intensity properties (the Preetham and Hosek-Wilkie
# models ignore Air, Aerosols and Ozone). "NISHITA" is the pre-5.0 name.
_ATMOSPHERE_MODELS = frozenset({"SINGLE_SCATTERING", "MULTIPLE_SCATTERING", "NISHITA"})

# (world name, node name) -> weakref to the controller that owns the node.
_OWNERS = {}


def resolve_node(world, node_name=""):
    """
    Return ``(node, issues)`` for the Sky Texture node of ``world``.

    ``node_name`` selects a node explicitly; without it the World must have
    exactly one Sky Texture node. The node must use an atmosphere model
    (single/multiple scattering).
    """
    issues = []
    if world is None:
        return None, [Issue("ERROR", "world", "no World to control")]
    tree = getattr(world, "node_tree", None)
    if not getattr(world, "use_nodes", False) or tree is None:
        return None, [Issue("ERROR", "world", "World %r does not use nodes" % world.name)]

    sky_nodes = [n for n in tree.nodes if n.bl_idname == "ShaderNodeTexSky"]
    if node_name:
        node = tree.nodes.get(node_name)
        if node is None:
            return None, [Issue("ERROR", "node_name", "node %r not found in World %r" % (node_name, world.name))]
        if node.bl_idname != "ShaderNodeTexSky":
            return None, [Issue("ERROR", "node_name", "node %r is not a Sky Texture" % node_name)]
    elif len(sky_nodes) == 1:
        node = sky_nodes[0]
    elif not sky_nodes:
        return None, [Issue("ERROR", "node_name", "World %r has no Sky Texture node" % world.name)]
    else:
        return None, [Issue("ERROR", "node_name", "World %r has %d Sky Texture nodes; set node_name" % (
            world.name, len(sky_nodes)))]

    if getattr(node, "sky_type", "MULTIPLE_SCATTERING") not in _ATMOSPHERE_MODELS:
        issues.append(Issue("ERROR", "node_name", "node %r uses sky_type %r; the controller needs one of %s" % (
            node.name, node.sky_type, ", ".join(sorted(_ATMOSPHERE_MODELS)))))
        return None, issues
    return node, issues


def _action_fcurves(anim):
    """F-curves of the assigned action; supports legacy and slotted (5.x) actions."""
    action = anim.action
    if action is None:
        return []
    legacy = getattr(action, "fcurves", None)
    if legacy is not None:
        return list(legacy)
    fcurves = []
    slot = getattr(anim, "action_slot", None)
    for layer in getattr(action, "layers", ()):
        for strip in layer.strips:
            if slot is not None and hasattr(strip, "channelbag"):
                bag = strip.channelbag(slot)
                if bag is not None:
                    fcurves.extend(bag.fcurves)
    return fcurves


def _animated_properties(world, node):
    """Controlled properties of ``node`` driven by drivers or actions on the World node tree."""
    tree = world.node_tree
    anim = getattr(tree, "animation_data", None)
    if anim is None:
        return []
    prefix = 'nodes["%s"].' % node.name
    found = []
    curves = [(fc, "driver") for fc in anim.drivers]
    curves.extend((fc, "animation") for fc in _action_fcurves(anim))
    for fcurve, kind in curves:
        path = fcurve.data_path
        if path.startswith(prefix) and path[len(prefix):] in CONTROLLED_PROPERTIES:
            found.append((path[len(prefix):], kind))
    return found


def find_conflicts(world, node, scene=None):
    """Return issues for anything else that writes the controlled properties."""
    issues = []
    for prop, kind in _animated_properties(world, node):
        issues.append(Issue("ERROR", "conflict." + prop, "%s property %r is controlled by a %s" % (
            "Sky Texture", prop, kind)))
    sun_pos = getattr(scene, "sun_pos_properties", None) if scene is not None else None
    if sun_pos is not None and getattr(sun_pos, "sky_texture", "") == node.name:
        issues.append(Issue("WARNING", "conflict.sun_position",
                            "the Sun Position add-on is bound to node %r; editing it in the viewport "
                            "will fight this controller" % node.name))
    return issues


def bpy_object_sun_sync(obj, distance, sync_position=True, sync_rotation=True):
    """Return a sync callback moving a ``bpy.types.Object``; the light energy is never touched."""

    def sync(direction, azimuth, elevation):
        if sync_position:
            obj.location = tuple(c * distance for c in direction)
        if sync_rotation:
            obj.rotation_euler = (elevation - _HALF_PI, 0.0, -azimuth)

    return sync


def kx_object_sun_sync(obj, distance, sync_position=True, sync_rotation=True):
    """Return a sync callback moving a ``KX_GameObject`` (world space)."""
    from mathutils import Euler

    def sync(direction, azimuth, elevation):
        if sync_position:
            obj.worldPosition = tuple(c * distance for c in direction)
        if sync_rotation:
            obj.worldOrientation = Euler((elevation - _HALF_PI, 0.0, -azimuth)).to_matrix()

    return sync


class SkyController:
    """
    Owns the controlled properties of one World/Sky node while active.

    Typical use::

        ctrl = SkyController(world, cfg, scene=scene)
        if ctrl.start():
            ctrl.update(dt)   # once per logic tick
    """

    def __init__(self, world, config, scene=None, sun_sync=None, clock=None):
        self.world = world
        self.config = config
        self.scene = scene
        self.node = None
        self._node_name = ""
        self.issues = []
        self.active = False
        self.clock = clock or SimClock(config.year, config.month, config.day, config.hour,
                                       config.day_length_s, config.time_scale, config.paused)
        self._sun_sync = sun_sync
        self._owner_key = None
        self._published = {}
        self._dirty = True
        self.solar = None  # last solar.SolarPosition
        self.values = {}  # last evaluated values (including those not yet written)

    @classmethod
    def from_world(cls, world, scene=None, sun_sync=None):
        """Load the config stored in ``world``; ``None`` when the World has no config."""
        cfg = config_mod.load(world)
        return None if cfg is None else cls(world, cfg, scene=scene, sun_sync=sun_sync)

    def start(self):
        """
        Validate, resolve the node, take ownership and publish the first values.

        Returns ``True`` when active. On failure ``issues`` explains why and the
        node is left untouched. Manual mode (``automatic=False``) never starts.
        """
        self.stop()
        self.issues = list(self.config.validate())
        if not self.config.automatic:
            self.issues.append(Issue("WARNING", "automatic", "automatic mode is off; the controller does not write"))
            return False
        if any(i.severity == "ERROR" for i in self.issues):
            return False

        node, node_issues = resolve_node(self.world, self.config.node_name)
        self.issues.extend(node_issues)
        if node is None:
            return False
        conflicts = find_conflicts(self.world, node, self.scene)
        if self.config.allow_conflicts:
            conflicts = [Issue("WARNING", i.path, i.message) for i in conflicts]
        self.issues.extend(conflicts)
        if any(i.severity == "ERROR" for i in self.issues):
            return False

        key = (self.world.name_full if hasattr(self.world, "name_full") else self.world.name, node.name)
        owner_ref = _OWNERS.get(key)
        owner = owner_ref() if owner_ref is not None else None
        if owner is not None and owner is not self and owner.active:
            self.issues.append(Issue("ERROR", "owner", "node %r is already controlled by another controller" % node.name))
            return False

        self.node = node
        self._node_name = node.name
        self._owner_key = key
        _OWNERS[key] = weakref.ref(self)
        self.active = True
        self._dirty = True
        self._published = {}
        self.update(0.0)
        return self.active

    def stop(self):
        """Stop writing. The node keeps its current values (nothing is restored)."""
        if self._owner_key is not None:
            owner_ref = _OWNERS.get(self._owner_key)
            if owner_ref is not None and owner_ref() is self:
                del _OWNERS[self._owner_key]
        self._owner_key = None
        self.active = False

    def mark_dirty(self):
        """Force re-evaluation (after editing ``config`` fields directly)."""
        self._dirty = True

    def update(self, dt):
        """
        Advance the clock by ``dt`` real seconds and publish changed values.

        Returns the dict of properties written this call (empty when nothing
        changed). A failure disables the controller and records an ERROR issue
        instead of raising inside the game loop.
        """
        if not self.active:
            return {}
        if dt != 0.0 and not self.clock.paused:
            self._dirty = True
        try:
            self.clock.advance(dt)
            if not self._dirty:
                return {}
            self._dirty = False
            values = self.evaluate()
            return self._publish(values)
        except (ValueError, ReferenceError, AttributeError, OverflowError) as exc:
            self.issues.append(Issue("ERROR", "runtime", "%s: %s" % (type(exc).__name__, exc)))
            self.stop()
            return {}

    def evaluate(self):
        """Compute all controlled values for the current clock without writing them."""
        cfg = self.config
        position = solar.sun_position(
            self.clock.date.year, self.clock.date.month, self.clock.date.day, self.clock.hour,
            cfg.latitude, cfg.longitude, cfg.utc_offset, cfg.dst,
            math.radians(cfg.north_offset_deg), cfg.refraction)
        self.solar = position

        elevation_deg = math.degrees(position.elevation)
        day_fraction = self.clock.day_fraction
        values = {
            "sun_rotation": position.azimuth,
            "sun_elevation": max(-_HALF_PI, min(_HALF_PI, position.elevation)),
        }
        for name, channel in cfg.channels.items():
            values[name] = channel.evaluate(day_fraction, elevation_deg)
        self.values = values
        return values

    def _publish(self, values):
        written = {}
        node = self.node
        if self.world.node_tree.nodes.get(self._node_name) != node:
            raise ReferenceError("Sky Texture node %r was removed or replaced" % self._node_name)
        for name, value in values.items():
            if self._published.get(name) != value:
                setattr(node, name, value)
                self._published[name] = value
                written[name] = value
        if self._sun_sync is not None and self.solar is not None and (
                "sun_rotation" in written or "sun_elevation" in written):
            direction = solar.sun_direction(self.solar.azimuth, self.solar.elevation)
            self._sun_sync(direction, self.solar.azimuth, self.solar.elevation)
        return written

    # Game-facing time controls. All of them mark the controller dirty.

    def set_time(self, hour):
        self.clock.set_datetime(self.clock.date.year, self.clock.date.month, self.clock.date.day, hour)
        self._dirty = True

    def set_date(self, year, month, day):
        self.clock.set_datetime(year, month, day, self.clock.hour)
        self._dirty = True

    def set_paused(self, paused):
        self.clock.paused = bool(paused)
        self._dirty = True

    def set_time_scale(self, time_scale):
        self.clock.set_time_scale(time_scale)

    def set_day_length(self, day_length_s):
        self.clock.set_day_length(day_length_s)

    def jump_hours(self, hours):
        self.clock.jump_hours(hours)
        self._dirty = True

    def jump_days(self, days):
        self.clock.jump_days(days)
        self._dirty = True

    def set_location(self, latitude, longitude, utc_offset=None, dst=None):
        probe = config_mod.SkyConfig.from_dict(self.config.to_dict())
        probe.latitude, probe.longitude = latitude, longitude
        if utc_offset is not None:
            probe.utc_offset = utc_offset
        if dst is not None:
            probe.dst = dst
        errors = probe.errors()
        if errors:
            raise ValueError("; ".join(map(repr, errors)))
        self.config.latitude, self.config.longitude = probe.latitude, probe.longitude
        self.config.utc_offset, self.config.dst = probe.utc_offset, probe.dst
        self._dirty = True

    def set_channel(self, name, mode=None, base=None, multiplier=None):
        channel = self.config.channels[name]
        mode_new = channel.mode if mode is None else mode
        base_new = channel.base if base is None else base
        mult_new = channel.multiplier if multiplier is None else multiplier
        probe = profile.Channel(name, mode_new, base_new, mult_new, channel.curve)
        probe.check()
        channel.mode, channel.base, channel.multiplier = mode_new, base_new, mult_new
        self._dirty = True

    def to_state(self):
        """Runtime state for game saves: the clock only (the config lives in the .blend)."""
        return {"api_version": 1, "clock": self.clock.to_state()}

    def restore_state(self, state):
        if state.get("api_version") != 1:
            raise ValueError("unsupported sky state version %r" % (state.get("api_version"),))
        self.clock = SimClock.from_state(state["clock"])
        self._dirty = True
