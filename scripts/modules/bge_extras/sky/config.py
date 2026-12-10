# SPDX-License-Identifier: GPL-2.0-or-later

"""
Persistent configuration of the Sky Texture controller (no ``bpy``).

The configuration is stored as a JSON string in the ID property ``bge_sky`` of
the World. ID properties live in the ``.blend`` independent of any add-on, so a
file keeps its settings when the authoring add-on is not installed and the
runtime reads them without ``bpy.context``.

Angles in the file use degrees (``north_offset_deg``, latitude, longitude);
the controller converts to radians once when it writes node properties.
"""

import json
import math
from dataclasses import dataclass, field

from . import profile
from .profile import Issue

__all__ = (
    "CONFIG_VERSION",
    "ID_PROPERTY",
    "SkyConfig",
    "SunObjectConfig",
    "load",
    "save",
    "has_config",
)

CONFIG_VERSION = 1
ID_PROPERTY = "bge_sky"

_MAX_DAY_LENGTH_S = 365.0 * 86400.0


@dataclass
class SunObjectConfig:
    """Optional Sun object synchronisation. Never touches the light energy."""

    name: str = ""
    distance: float = 100.0
    sync_position: bool = True
    sync_rotation: bool = True


@dataclass
class SkyConfig:
    version: int = CONFIG_VERSION
    automatic: bool = False  # opt-in; manual mode never writes to the node
    world_name: str = ""  # empty: the evaluated scene's World
    node_name: str = ""  # empty: the only Sky Texture node of the World
    latitude: float = 0.0
    longitude: float = 0.0
    utc_offset: float = 0.0
    dst: bool = False
    north_offset_deg: float = 0.0
    refraction: bool = True
    year: int = 2024
    month: int = 6
    day: int = 21
    hour: float = 12.0
    day_length_s: float = 600.0
    time_scale: float = 1.0
    paused: bool = False
    allow_conflicts: bool = False
    sun_object: SunObjectConfig = field(default_factory=SunObjectConfig)
    channels: dict = field(default_factory=profile.default_channels)

    def validate(self):
        """Return a list of :class:`Issue`. Errors prevent the controller from starting."""
        issues = []

        def err(path, message):
            issues.append(Issue("ERROR", path, message))

        def number(path, value, lo=None, hi=None):
            if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(value):
                err(path, "must be a finite number, got %r" % (value,))
                return False
            if (lo is not None and value < lo) or (hi is not None and value > hi):
                err(path, "must be in [%s, %s], got %g" % (lo, hi, value))
                return False
            return True

        if self.version != CONFIG_VERSION:
            err("version", "unsupported configuration version %r (supported: %d)" % (
                self.version, CONFIG_VERSION))
        number("latitude", self.latitude, -90.0, 90.0)
        number("longitude", self.longitude, -180.0, 180.0)
        number("utc_offset", self.utc_offset, -14.0, 14.0)
        number("north_offset_deg", self.north_offset_deg, -360.0, 360.0)
        number("hour", self.hour)
        if isinstance(self.hour, (int, float)) and math.isfinite(self.hour) and not (0.0 <= self.hour < 24.0):
            err("hour", "must be in [0, 24), got %g" % self.hour)
        if number("day_length_s", self.day_length_s, 0.0, _MAX_DAY_LENGTH_S) and self.day_length_s <= 0.0:
            err("day_length_s", "must be > 0")
        number("time_scale", self.time_scale)
        if not all(isinstance(v, int) and not isinstance(v, bool) for v in (self.year, self.month, self.day)):
            err("date", "year, month and day must be integers")
        else:
            try:
                import datetime
                datetime.date(self.year, self.month, self.day)
            except ValueError as exc:
                err("date", str(exc))

        if set(self.channels) != set(profile.CHANNELS):
            err("channels", "expected channels %s" % ", ".join(profile.CHANNELS))
        for channel in self.channels.values():
            issues.extend(channel.validate())
        return issues

    def errors(self):
        return [i for i in self.validate() if i.severity == "ERROR"]

    def to_dict(self):
        return {
            "version": self.version,
            "automatic": self.automatic,
            "world_name": self.world_name,
            "node_name": self.node_name,
            "latitude": self.latitude,
            "longitude": self.longitude,
            "utc_offset": self.utc_offset,
            "dst": self.dst,
            "north_offset_deg": self.north_offset_deg,
            "refraction": self.refraction,
            "date": [self.year, self.month, self.day],
            "hour": self.hour,
            "day_length_s": self.day_length_s,
            "time_scale": self.time_scale,
            "paused": self.paused,
            "allow_conflicts": self.allow_conflicts,
            "sun_object": {
                "name": self.sun_object.name,
                "distance": self.sun_object.distance,
                "sync_position": self.sun_object.sync_position,
                "sync_rotation": self.sun_object.sync_rotation,
            },
            "channels": {name: ch.to_dict() for name, ch in self.channels.items()},
        }

    @classmethod
    def from_dict(cls, data):
        """Build a config; missing keys use defaults, unknown keys are ignored."""
        cfg = cls()
        cfg.version = data.get("version", CONFIG_VERSION)
        for key in ("automatic", "world_name", "node_name", "latitude", "longitude", "utc_offset", "dst",
                    "north_offset_deg", "refraction", "hour", "day_length_s", "time_scale", "paused",
                    "allow_conflicts"):
            if key in data:
                setattr(cfg, key, data[key])
        if "date" in data:
            cfg.year, cfg.month, cfg.day = data["date"]
        if "sun_object" in data:
            cfg.sun_object = SunObjectConfig(**{
                k: v for k, v in data["sun_object"].items() if k in SunObjectConfig.__dataclass_fields__})
        if "channels" in data:
            cfg.channels = profile.default_channels()
            for name, channel_data in data["channels"].items():
                if name in profile.CHANNELS:
                    cfg.channels[name] = profile.Channel.from_dict(name, channel_data)
        return cfg

    def to_json(self):
        return json.dumps(self.to_dict(), sort_keys=True, separators=(",", ":"), allow_nan=False)

    @classmethod
    def from_json(cls, text):
        return cls.from_dict(json.loads(text))


def has_config(id_block):
    return ID_PROPERTY in id_block.keys()


def load(id_block):
    """
    Read the config stored in ``id_block`` (a World or any ID-property mapping).

    Returns ``None`` when the property is absent (feature off, nothing changes).
    Raises ``ValueError`` with a readable message when the stored data is corrupt.
    """
    if not has_config(id_block):
        return None
    raw = id_block[ID_PROPERTY]
    try:
        return SkyConfig.from_json(str(raw))
    except (ValueError, TypeError, KeyError, AttributeError) as exc:
        raise ValueError("invalid '%s' data on %r: %s" % (ID_PROPERTY, getattr(id_block, "name", id_block), exc)) from exc


def save(id_block, config):
    """Store ``config`` in ``id_block``. Refuses configs that fail validation."""
    errors = config.errors()
    if errors:
        raise ValueError("refusing to save an invalid config: %s" % "; ".join(map(repr, errors)))
    id_block[ID_PROPERTY] = config.to_json()
