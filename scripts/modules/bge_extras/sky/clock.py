# SPDX-License-Identifier: GPL-2.0-or-later

"""
Deterministic simulation clock for the Sky Texture controller (no ``bpy``).

The clock is the source of truth for the in-game civil date and time. It keeps
an integer day (proleptic Gregorian ordinal) and the seconds elapsed in that
day, so precision does not degrade in long sessions: the float part is always
within one day.

State is only advanced through :meth:`SimClock.advance`; it never reads wall
clock time. Feeding the same sequence of steps always produces the same state.
"""

import datetime
import math

__all__ = ("SimClock", "SECONDS_PER_DAY")

SECONDS_PER_DAY = 86400.0
_MIN_ORDINAL = 1  # 0001-01-01
_MAX_ORDINAL = datetime.date.max.toordinal()  # 9999-12-31


class SimClock:
    """
    Civil date/time that advances ``86400 / day_length_s * time_scale`` simulated
    seconds per real second. ``day_length_s`` is the real duration of one game day.
    """

    __slots__ = ("_ordinal", "_seconds", "day_length_s", "time_scale", "paused")

    def __init__(self, year=2024, month=6, day=21, hour=12.0, day_length_s=600.0,
                 time_scale=1.0, paused=False):
        self.day_length_s = 600.0
        self.time_scale = 1.0
        self.paused = bool(paused)
        self._ordinal = _MIN_ORDINAL
        self._seconds = 0.0
        self.set_day_length(day_length_s)
        self.set_time_scale(time_scale)
        self.set_datetime(year, month, day, hour)

    def set_day_length(self, day_length_s):
        if not math.isfinite(day_length_s) or day_length_s <= 0.0:
            raise ValueError("day_length_s must be a positive finite number, got %r" % (day_length_s,))
        self.day_length_s = float(day_length_s)

    def set_time_scale(self, time_scale):
        if not math.isfinite(time_scale):
            raise ValueError("time_scale must be finite, got %r" % (time_scale,))
        self.time_scale = float(time_scale)

    def set_datetime(self, year, month, day, hour=0.0):
        if not math.isfinite(hour) or not (0.0 <= hour < 24.0):
            raise ValueError("hour must be in [0, 24), got %r" % (hour,))
        self._ordinal = datetime.date(year, month, day).toordinal()
        self._seconds = float(hour) * 3600.0

    def advance(self, dt_real):
        """Advance by ``dt_real`` real seconds (negative rewinds). No effect while paused."""
        if not math.isfinite(dt_real):
            raise ValueError("dt_real must be finite, got %r" % (dt_real,))
        if self.paused or dt_real == 0.0:
            return
        self._add_seconds(dt_real * (SECONDS_PER_DAY / self.day_length_s) * self.time_scale)

    def jump_seconds(self, simulated_seconds):
        """Move by simulated (not real) seconds, ignoring pause and scale."""
        if not math.isfinite(simulated_seconds):
            raise ValueError("simulated_seconds must be finite, got %r" % (simulated_seconds,))
        self._add_seconds(simulated_seconds)

    def jump_hours(self, hours):
        self.jump_seconds(hours * 3600.0)

    def jump_days(self, days):
        if int(days) != days:
            raise ValueError("days must be an integer, got %r" % (days,))
        self._add_seconds(int(days) * SECONDS_PER_DAY)

    def _add_seconds(self, simulated_seconds):
        whole_days, remainder = divmod(self._seconds + simulated_seconds, SECONDS_PER_DAY)
        ordinal = self._ordinal + int(whole_days)
        if ordinal < _MIN_ORDINAL:
            ordinal, remainder = _MIN_ORDINAL, 0.0
        elif ordinal > _MAX_ORDINAL:
            ordinal, remainder = _MAX_ORDINAL, SECONDS_PER_DAY - 1.0
        self._ordinal = ordinal
        # divmod of a float may return exactly 86400.0 after rounding.
        self._seconds = min(remainder, math.nextafter(SECONDS_PER_DAY, 0.0))

    @property
    def date(self):
        return datetime.date.fromordinal(self._ordinal)

    @property
    def hour(self):
        """Local clock time in hours, in ``[0, 24)``."""
        return self._seconds / 3600.0

    @property
    def day_fraction(self):
        """Normalised time of day in ``[0, 1)``."""
        return self._seconds / SECONDS_PER_DAY

    def to_state(self):
        return {
            "ordinal": self._ordinal,
            "seconds": self._seconds,
            "day_length_s": self.day_length_s,
            "time_scale": self.time_scale,
            "paused": self.paused,
        }

    @classmethod
    def from_state(cls, state):
        clock = cls(day_length_s=state["day_length_s"], time_scale=state["time_scale"],
                    paused=state["paused"])
        ordinal = int(state["ordinal"])
        seconds = float(state["seconds"])
        if not (_MIN_ORDINAL <= ordinal <= _MAX_ORDINAL) or not (0.0 <= seconds < SECONDS_PER_DAY):
            raise ValueError("invalid clock state: %r" % (state,))
        clock._ordinal = ordinal
        clock._seconds = seconds
        return clock

    def __repr__(self):
        return "SimClock(%s %02d:%02d:%05.2f, day_length_s=%g, time_scale=%g, paused=%s)" % (
            self.date.isoformat(), int(self.hour), int(self.hour * 60) % 60,
            (self._seconds % 60.0), self.day_length_s, self.time_scale, self.paused)
