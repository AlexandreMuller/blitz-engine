# SPDX-License-Identifier: GPL-2.0-or-later

"""
Atmospheric profile for the Sky Texture controller (no ``bpy``).

Each channel (Air, Aerosols, Ozone, Sun Intensity) has a base value, a
multiplier and either a fixed value or a non-negative curve.

Curve domains:

- ``HOUR``: ``x`` is the normalised civil time of day in ``[0, 1)``; the curve is
  periodic, so 23:59 -> 00:00 is continuous.
- ``ELEVATION``: ``x`` is the solar elevation in degrees in ``[-90, 90]``; the
  curve is not periodic and holds its end values outside the first/last point.

Interpolation is monotone cubic (Fritsch-Carlson/PCHIP tangents), which never
overshoots between control points, so a non-negative curve stays non-negative.
"""

import math

__all__ = (
    "CHANNELS",
    "RNA_MIN",
    "RNA_MAX",
    "Curve",
    "Channel",
    "Issue",
    "default_channels",
    "preset_channels",
    "PRESET_NAMES",
)

# Sky Texture node property -> UI label.
CHANNELS = {
    "air_density": "Air",
    "aerosol_density": "Aerosols",
    "ozone_density": "Ozone",
    "sun_intensity": "Sun Intensity",
}

RNA_MIN = 0.0
RNA_MAX = 1000.0

MODE_FIXED = "FIXED"
MODE_CURVE = "CURVE"
DOMAIN_HOUR = "HOUR"
DOMAIN_ELEVATION = "ELEVATION"

_DOMAIN_RANGE = {
    DOMAIN_HOUR: (0.0, 1.0),  # upper bound exclusive
    DOMAIN_ELEVATION: (-90.0, 90.0),
}


class Issue:
    """A validation message. ``severity`` is ``"ERROR"`` or ``"WARNING"``."""

    __slots__ = ("severity", "path", "message")

    def __init__(self, severity, path, message):
        self.severity = severity
        self.path = path
        self.message = message

    def __repr__(self):
        return "%s %s: %s" % (self.severity, self.path, self.message)

    def __eq__(self, other):
        return (isinstance(other, Issue) and
                (self.severity, self.path, self.message) == (other.severity, other.path, other.message))

    def __hash__(self):
        return hash((self.severity, self.path, self.message))


def _finite(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _pchip_tangents(xs, ys, periodic):
    """Tangents for monotone cubic interpolation; periodic adds a one-period wrap."""
    n = len(xs)
    if periodic:
        px = [xs[-1] - 1.0] + list(xs) + [xs[0] + 1.0]
        py = [ys[-1]] + list(ys) + [ys[0]]
    else:
        px, py = list(xs), list(ys)

    h = [px[i + 1] - px[i] for i in range(len(px) - 1)]
    d = [(py[i + 1] - py[i]) / h[i] for i in range(len(h))]

    def interior(i):  # tangent at px[i], 0 < i < len(px)-1
        d0, d1 = d[i - 1], d[i]
        if d0 * d1 <= 0.0:
            return 0.0
        w1 = 2.0 * h[i] + h[i - 1]
        w2 = h[i] + 2.0 * h[i - 1]
        return (w1 + w2) / (w1 / d0 + w2 / d1)

    if periodic:
        return [interior(i) for i in range(1, n + 1)]
    if n == 2:
        return [d[0], d[0]]
    tangents = [d[0]] + [interior(i) for i in range(1, n - 1)] + [d[-1]]
    return tangents


class Curve:
    """Non-negative monotone-cubic curve defined by ``points = [(x, y), ...]``."""

    __slots__ = ("domain", "points", "_xs", "_ys", "_tangents")

    def __init__(self, domain, points):
        self.domain = domain
        self.points = [(float(x), float(y)) for x, y in points]
        self._xs = self._ys = self._tangents = None

    def validate(self, path="curve"):
        issues = []
        if self.domain not in _DOMAIN_RANGE:
            issues.append(Issue("ERROR", path + ".domain", "unknown domain %r" % (self.domain,)))
            return issues
        if not self.points:
            issues.append(Issue("ERROR", path + ".points", "a curve needs at least one point"))
            return issues
        lo, hi = _DOMAIN_RANGE[self.domain]
        last_x = None
        for index, (x, y) in enumerate(self.points):
            where = "%s.points[%d]" % (path, index)
            if not math.isfinite(x) or not math.isfinite(y):
                issues.append(Issue("ERROR", where, "point values must be finite"))
                continue
            if y < 0.0:
                issues.append(Issue("ERROR", where, "y must be >= 0, got %g" % y))
            inside = (lo <= x < hi) if self.domain == DOMAIN_HOUR else (lo <= x <= hi)
            if not inside:
                issues.append(Issue("ERROR", where, "x=%g is outside the %s domain %s" % (
                    x, self.domain, ("[0, 1)" if self.domain == DOMAIN_HOUR else "[-90, 90] degrees"))))
            if last_x is not None and x <= last_x:
                issues.append(Issue("ERROR", where, "x values must be strictly increasing"))
            last_x = x
        return issues

    def _prepare(self):
        issues = self.validate()
        errors = [i for i in issues if i.severity == "ERROR"]
        if errors:
            raise ValueError("invalid curve: %s" % "; ".join(map(repr, errors)))
        self._xs = [p[0] for p in self.points]
        self._ys = [p[1] for p in self.points]
        if len(self.points) == 1:
            self._tangents = [0.0]
        else:
            self._tangents = _pchip_tangents(self._xs, self._ys, self.domain == DOMAIN_HOUR)

    def invalidate(self):
        """Drop cached tangents; call after editing ``points``."""
        self._xs = self._ys = self._tangents = None

    def evaluate(self, x):
        if self._tangents is None:
            self._prepare()
        xs, ys, ms = self._xs, self._ys, self._tangents
        n = len(xs)
        if n == 1:
            return ys[0]
        if not math.isfinite(x):
            raise ValueError("curve input must be finite, got %r" % (x,))

        if self.domain == DOMAIN_HOUR:
            x = x % 1.0
            if x < xs[0]:
                x_lo, y_lo, m_lo = xs[-1] - 1.0, ys[-1], ms[-1]
                x_hi, y_hi, m_hi = xs[0], ys[0], ms[0]
            elif x >= xs[-1]:
                x_lo, y_lo, m_lo = xs[-1], ys[-1], ms[-1]
                x_hi, y_hi, m_hi = xs[0] + 1.0, ys[0], ms[0]
            else:
                i = _segment(xs, x)
                x_lo, y_lo, m_lo = xs[i], ys[i], ms[i]
                x_hi, y_hi, m_hi = xs[i + 1], ys[i + 1], ms[i + 1]
        else:
            if x <= xs[0]:
                return ys[0]
            if x >= xs[-1]:
                return ys[-1]
            i = _segment(xs, x)
            x_lo, y_lo, m_lo = xs[i], ys[i], ms[i]
            x_hi, y_hi, m_hi = xs[i + 1], ys[i + 1], ms[i + 1]

        h = x_hi - x_lo
        s = (x - x_lo) / h
        s2, s3 = s * s, s * s * s
        value = ((2 * s3 - 3 * s2 + 1) * y_lo + (s3 - 2 * s2 + s) * h * m_lo
                 + (-2 * s3 + 3 * s2) * y_hi + (s3 - s2) * h * m_hi)
        return max(value, 0.0)

    def to_dict(self):
        return {"domain": self.domain, "points": [[x, y] for x, y in self.points]}

    @classmethod
    def from_dict(cls, data):
        return cls(data.get("domain", DOMAIN_HOUR), data.get("points", []))


def _segment(xs, x):
    """Index i with xs[i] <= x < xs[i+1] (binary search)."""
    lo, hi = 0, len(xs) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if xs[mid] <= x:
            lo = mid
        else:
            hi = mid
    return lo


class Channel:
    """One controlled node property."""

    __slots__ = ("name", "mode", "base", "multiplier", "curve")

    def __init__(self, name, mode=MODE_FIXED, base=1.0, multiplier=1.0, curve=None):
        self.name = name
        self.mode = mode
        self.base = base
        self.multiplier = multiplier
        self.curve = curve if curve is not None else Curve(DOMAIN_HOUR, [(0.0, 1.0)])

    def validate(self, path=None):
        path = path or ("channels." + self.name)
        issues = []
        if self.name not in CHANNELS:
            issues.append(Issue("ERROR", path, "unknown channel %r" % (self.name,)))
        if self.mode not in (MODE_FIXED, MODE_CURVE):
            issues.append(Issue("ERROR", path + ".mode", "mode must be FIXED or CURVE"))
        for field in ("base", "multiplier"):
            value = getattr(self, field)
            if not _finite(value):
                issues.append(Issue("ERROR", "%s.%s" % (path, field), "must be a finite number"))
            elif value < 0.0:
                issues.append(Issue("ERROR", "%s.%s" % (path, field), "must be >= 0, got %g" % value))
            elif field == "base" and value > RNA_MAX:
                issues.append(Issue("WARNING", "%s.%s" % (path, field),
                                    "%g exceeds the node range and will be clamped to %g" % (value, RNA_MAX)))
        if self.mode == MODE_CURVE:
            issues.extend(self.curve.validate(path + ".curve"))
        return issues

    @property
    def uses_elevation(self):
        return self.mode == MODE_CURVE and self.curve.domain == DOMAIN_ELEVATION

    def check(self):
        """Raise ``ValueError`` if the channel has validation errors."""
        errors = [i for i in self.validate() if i.severity == "ERROR"]
        if errors:
            raise ValueError("invalid channel %s: %s" % (self.name, "; ".join(map(repr, errors))))

    def evaluate(self, day_fraction, elevation_deg):
        """
        Final value clamped to the node range. Call :meth:`check` after editing;
        evaluation only guards against non-finite results to stay cheap per tick.
        """
        if self.mode == MODE_FIXED:
            value = self.base
        else:
            x = day_fraction if self.curve.domain == DOMAIN_HOUR else elevation_deg
            value = self.base * self.multiplier * self.curve.evaluate(x)
        if not math.isfinite(value):
            raise ValueError("channel %s evaluated to a non-finite value" % self.name)
        return min(max(value, RNA_MIN), RNA_MAX)

    def to_dict(self):
        return {"mode": self.mode, "base": self.base, "multiplier": self.multiplier,
                "curve": self.curve.to_dict()}

    @classmethod
    def from_dict(cls, name, data):
        curve = Curve.from_dict(data["curve"]) if "curve" in data else None
        return cls(name, data.get("mode", MODE_FIXED), data.get("base", 1.0),
                   data.get("multiplier", 1.0), curve)


def default_channels():
    """Neutral profile: all channels fixed at 1.0 with a flat curve."""
    return {name: Channel(name) for name in CHANNELS}


# Artistic presets (editable starting points, not physical models). Versioned by name.
_PRESETS = {
    "neutral_v1": {},
    "day_cycle_v1": {
        "sun_intensity": ("HOUR", [(0.0, 0.0), (0.22, 0.0), (0.27, 0.6), (0.5, 1.0), (0.73, 0.6), (0.78, 0.0)]),
        "aerosol_density": ("HOUR", [(0.0, 0.6), (0.25, 1.6), (0.5, 0.8), (0.75, 1.6)]),
        "air_density": ("HOUR", [(0.0, 1.0), (0.25, 1.3), (0.5, 1.0), (0.75, 1.3)]),
        "ozone_density": ("HOUR", [(0.0, 1.0), (0.25, 1.5), (0.5, 1.0), (0.75, 1.5)]),
    },
}
PRESET_NAMES = tuple(_PRESETS)


def preset_channels(name):
    """Return a fresh channel dict for the named artistic preset."""
    if name not in _PRESETS:
        raise KeyError("unknown preset %r; available: %s" % (name, ", ".join(PRESET_NAMES)))
    channels = default_channels()
    for channel_name, (domain, points) in _PRESETS[name].items():
        channel = channels[channel_name]
        channel.mode = MODE_CURVE
        channel.curve = Curve(domain, points)
    return channels
