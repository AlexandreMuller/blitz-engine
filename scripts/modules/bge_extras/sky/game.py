# SPDX-License-Identifier: GPL-2.0-or-later

"""
Game API (version 1) of the Sky Texture controller.

Attach one Python controller (module mode) to an Always sensor, e.g.
``bge_extras.sky.game.tick`` and the controller starts itself on the first tick::

    from bge_extras.sky import game
    game.tick(cont)            # in a Python controller, every logic tick
    game.get(scene).jump_hours(6)

Or drive it explicitly with :func:`start` / :func:`update`. The configuration
is read from the World's ``bge_sky`` property (authored in the editor). A World
without it, or with automatic mode off, is left exactly as authored.
"""

import sys

from . import config as config_mod
from .controller import SkyController, kx_object_sun_sync

__all__ = ("API_VERSION", "start", "update", "tick", "stop", "get", "issues")

API_VERSION = 1

_controllers = {}  # bpy scene name -> SkyController
_failed = {}  # bpy scene name -> issues, so a failed start is reported once
_kx_scenes = {}  # bpy scene name -> KX_Scene of the running game (detects a game restart)


def _log(message):
    sys.stderr.write("[bge_extras.sky] %s\n" % message)
    sys.stderr.flush()


def _resolve_scenes(scene):
    """Return ``(kx_scene, bpy_scene)`` for a KX_Scene, a bpy Scene or ``None`` (current)."""
    import bpy
    from bge import logic

    if scene is None:
        scene = logic.getCurrentScene()
    if hasattr(scene, "objects") and hasattr(scene, "active_camera"):
        kx_scene = scene
        bpy_scene = bpy.data.scenes.get(kx_scene.name)
    else:
        bpy_scene = scene
        kx_scene = next((s for s in logic.getSceneList() if s.name == bpy_scene.name), None)
    if bpy_scene is None:
        raise RuntimeError("no Blender scene matches %r" % (getattr(scene, "name", scene),))
    return kx_scene, bpy_scene


def get(scene=None):
    """Return the running :class:`SkyController` of the scene, or ``None``."""
    _, bpy_scene = _resolve_scenes(scene)
    return _controllers.get(bpy_scene.name)


def issues(scene=None):
    """Validation issues of the last start attempt (empty when running or never attempted)."""
    _, bpy_scene = _resolve_scenes(scene)
    ctrl = _controllers.get(bpy_scene.name)
    return list(ctrl.issues) if ctrl is not None else list(_failed.get(bpy_scene.name, ()))


def start(scene=None):
    """
    Start the controller for the scene's World. Returns it, or ``None`` when the
    World has no configuration, automatic mode is off, or validation failed
    (the reason is logged and available through :func:`issues`).
    """
    kx_scene, bpy_scene = _resolve_scenes(scene)
    stop(bpy_scene)
    _failed[bpy_scene.name] = []  # replaced by the real result below; keeps tick() from retrying
    _kx_scenes[bpy_scene.name] = kx_scene
    world = bpy_scene.world
    if world is None:
        return None
    try:
        cfg = config_mod.load(world)
    except ValueError as exc:
        _log("scene %r: %s" % (bpy_scene.name, exc))
        return None
    if cfg is None:
        return None
    if cfg.world_name:
        import bpy
        world = bpy.data.worlds.get(cfg.world_name)

    sun_sync = None
    if cfg.sun_object.name and kx_scene is not None:
        kx_obj = kx_scene.objects.get(cfg.sun_object.name)
        if kx_obj is None:
            _log("scene %r: sun object %r not found; skipping object sync" % (bpy_scene.name, cfg.sun_object.name))
        else:
            sun_sync = kx_object_sun_sync(kx_obj, cfg.sun_object.distance,
                                          cfg.sun_object.sync_position, cfg.sun_object.sync_rotation)

    ctrl = SkyController(world, cfg, scene=bpy_scene, sun_sync=sun_sync)
    if not ctrl.start():
        _failed[bpy_scene.name] = list(ctrl.issues)
        for issue in ctrl.issues:
            if issue.severity == "ERROR":
                _log("scene %r: %r" % (bpy_scene.name, issue))
        return None
    for issue in ctrl.issues:
        _log("scene %r: %r" % (bpy_scene.name, issue))
    _failed.pop(bpy_scene.name, None)
    _controllers[bpy_scene.name] = ctrl
    return ctrl


def update(scene=None, dt=None):
    """
    Advance the clock by ``dt`` real seconds (default: one logic tick, scaled by
    the engine time scale) and publish changed values.
    """
    from bge import logic

    ctrl = get(scene)
    if ctrl is None:
        return {}
    if dt is None:
        dt = logic.getTimeScale() / max(logic.getLogicTicRate(), 1.0)
    return ctrl.update(dt)


def tick(cont):
    """Python-controller entry: start on first call, then update every logic tick."""
    scene = cont.owner.scene
    kx_scene, bpy_scene = _resolve_scenes(scene)
    name = bpy_scene.name
    if _kx_scenes.get(name) is not kx_scene or (name not in _controllers and name not in _failed):
        start(scene)
    update(scene)


def stop(scene=None):
    """Stop controlling the scene's World. Node values are kept as they are."""
    _, bpy_scene = _resolve_scenes(scene)
    ctrl = _controllers.pop(bpy_scene.name, None)
    if ctrl is not None:
        ctrl.stop()
    _failed.pop(bpy_scene.name, None)
    _kx_scenes.pop(bpy_scene.name, None)
