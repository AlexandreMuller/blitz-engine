# SPDX-License-Identifier: GPL-2.0-or-later

"""
Solar position for the Sky Texture controller (pure Python, no ``bpy``).

The formulas are the public NOAA solar calculator equations (J. Meeus,
"Astronomical Algorithms"), written independently of the Sun Position add-on so
that the add-on can be used as an external numerical reference in tests.

Conventions:

- Latitude and longitude in degrees; longitude is positive to the east.
- ``utc_offset`` is the civil offset from UTC in hours (UTC+9 -> ``9.0``);
  ``dst`` adds one hour on top of it. The civil time is converted to UTC once.
- Azimuth is measured clockwise from north, in radians in ``[0, 2*pi)``.
- Elevation is in radians, positive above the horizon.
"""

import datetime
import math

__all__ = (
    "SolarPosition",
    "sun_position",
    "sun_direction",
    "day_status",
    "julian_day",
)

# JD of 00:00 UTC on proleptic Gregorian ordinal N is N + 1721424.5.
_JD_OFFSET_FROM_ORDINAL = 1721424.5
_SUNRISE_ZENITH_DEG = 90.833  # standard sunrise/sunset zenith (refraction + disc radius)


class SolarPosition(tuple):
    """``(azimuth, elevation)`` in radians with named access."""

    __slots__ = ()

    def __new__(cls, azimuth, elevation):
        return super().__new__(cls, (azimuth, elevation))

    @property
    def azimuth(self):
        return self[0]

    @property
    def elevation(self):
        return self[1]


def julian_day(year, month, day, utc_hours=0.0):
    """Julian day for a proleptic Gregorian date; ``utc_hours`` may be outside [0, 24)."""
    ordinal = datetime.date(year, month, day).toordinal()
    return ordinal + _JD_OFFSET_FROM_ORDINAL + utc_hours / 24.0


def _sun_terms(t):
    """Declination (rad) and equation of time (minutes) for Julian centuries ``t``."""
    l0 = (280.46646 + t * (36000.76983 + t * 0.0003032)) % 360.0
    m = math.radians(357.52911 + t * (35999.05029 - 0.0001537 * t))
    ecc = 0.016708634 - t * (0.000042037 + 0.0000001267 * t)

    center = (
        math.sin(m) * (1.914602 - t * (0.004817 + 0.000014 * t))
        + math.sin(2.0 * m) * (0.019993 - 0.000101 * t)
        + math.sin(3.0 * m) * 0.000289
    )
    omega = math.radians(125.04 - 1934.136 * t)
    apparent_long = math.radians(l0 + center - 0.00569 - 0.00478 * math.sin(omega))

    mean_obliq = 23.0 + (26.0 + (21.448 - t * (46.815 + t * (0.00059 - t * 0.001813))) / 60.0) / 60.0
    obliq = math.radians(mean_obliq + 0.00256 * math.cos(omega))

    declination = math.asin(math.sin(obliq) * math.sin(apparent_long))

    y = math.tan(obliq / 2.0) ** 2
    l0r = math.radians(l0)
    eq_time = 4.0 * math.degrees(
        y * math.sin(2.0 * l0r)
        - 2.0 * ecc * math.sin(m)
        + 4.0 * ecc * y * math.sin(m) * math.cos(2.0 * l0r)
        - 0.5 * y * y * math.sin(4.0 * l0r)
        - 1.25 * ecc * ecc * math.sin(2.0 * m)
    )
    return declination, eq_time


def _refraction_degrees(elevation_deg):
    """Atmospheric refraction in degrees (NOAA approximation) for a geometric elevation."""
    if elevation_deg > 85.0:
        return 0.0
    te = math.tan(math.radians(elevation_deg))
    if elevation_deg > 5.0:
        arcsec = 58.1 / te - 0.07 / te ** 3 + 0.000086 / te ** 5
    elif elevation_deg > -0.575:
        s1 = -12.79 + elevation_deg * 0.711
        s2 = 103.4 + elevation_deg * s1
        s3 = -518.2 + elevation_deg * s2
        arcsec = 1735.0 + elevation_deg * s3
    else:
        arcsec = -20.774 / te
    return arcsec / 3600.0


def sun_position(
    year,
    month,
    day,
    local_hours,
    latitude,
    longitude,
    utc_offset=0.0,
    dst=False,
    north_offset=0.0,
    refraction=True,
):
    """
    Return the sun ``SolarPosition`` for a civil date and local clock time.

    ``local_hours`` is the wall-clock time in hours and may fall outside
    [0, 24); the date then rolls over continuously. ``north_offset`` (radians)
    is added to the azimuth. Poles are handled exactly (no latitude nudging):
    the azimuth uses ``atan2`` and is defined everywhere except the exact zenith.
    """
    if not (-90.0 <= latitude <= 90.0):
        raise ValueError("latitude must be in [-90, 90] degrees, got %r" % (latitude,))
    if not (-180.0 <= longitude <= 180.0):
        raise ValueError("longitude must be in [-180, 180] degrees, got %r" % (longitude,))
    for name, value in (("local_hours", local_hours), ("utc_offset", utc_offset),
                        ("north_offset", north_offset)):
        if not math.isfinite(value):
            raise ValueError("%s must be finite, got %r" % (name, value))

    zone = utc_offset + (1.0 if dst else 0.0)
    jd = julian_day(year, month, day, local_hours - zone)
    t = (jd - 2451545.0) / 36525.0
    declination, eq_time = _sun_terms(t)

    true_solar_minutes = local_hours * 60.0 + eq_time + 4.0 * longitude - 60.0 * zone
    hour_angle = math.radians(true_solar_minutes / 4.0 - 180.0)

    phi = math.radians(latitude)
    sin_el = (math.sin(phi) * math.sin(declination)
              + math.cos(phi) * math.cos(declination) * math.cos(hour_angle))
    sin_el = max(-1.0, min(1.0, sin_el))
    exo_elevation = math.asin(sin_el)

    azimuth = math.atan2(
        math.sin(hour_angle),
        math.cos(hour_angle) * math.sin(phi) - math.tan(declination) * math.cos(phi),
    ) + math.pi
    azimuth = (azimuth + north_offset) % (2.0 * math.pi)

    elevation = exo_elevation
    if refraction:
        elevation += math.radians(_refraction_degrees(math.degrees(exo_elevation)))
    return SolarPosition(azimuth, elevation)


def sun_direction(azimuth, elevation):
    """Unit vector ``(x east, y north, z up)`` pointing at the sun."""
    ce = math.cos(elevation)
    return (ce * math.sin(azimuth), ce * math.cos(azimuth), math.sin(elevation))


def day_status(year, month, day, latitude, longitude, utc_offset=0.0, dst=False):
    """
    Describe the sun's path for a civil date.

    Returns ``(status, sunrise_hours, sunset_hours)`` where ``status`` is
    ``"NORMAL"``, ``"POLAR_DAY"`` or ``"POLAR_NIGHT"``. Times are local clock
    hours (or ``None`` for polar cases) from the solar-noon declination; they are
    approximate to about a minute and ignore refraction variations.
    """
    zone = utc_offset + (1.0 if dst else 0.0)
    jd = julian_day(year, month, day, 12.0 - zone - longitude / 15.0)
    declination, eq_time = _sun_terms((jd - 2451545.0) / 36525.0)

    phi = math.radians(latitude)
    denominator = math.cos(phi) * math.cos(declination)
    numerator = math.cos(math.radians(_SUNRISE_ZENITH_DEG)) - math.sin(phi) * math.sin(declination)
    if abs(denominator) < 1e-12:
        cos_h0 = math.copysign(math.inf, numerator)
    else:
        cos_h0 = numerator / denominator
    if cos_h0 > 1.0:
        return "POLAR_NIGHT", None, None
    if cos_h0 < -1.0:
        return "POLAR_DAY", None, None

    h0_minutes = 4.0 * math.degrees(math.acos(cos_h0))
    noon = 720.0 - 4.0 * longitude - eq_time + 60.0 * zone
    return "NORMAL", (noon - h0_minutes) / 60.0, (noon + h0_minutes) / 60.0
