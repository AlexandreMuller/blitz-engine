# SPDX-License-Identifier: GPL-2.0-or-later

"""
Sky Texture controller: solar position and atmosphere profile for games.

The pure-Python parts (:mod:`solar`, :mod:`clock`, :mod:`profile`,
:mod:`config`, :mod:`controller`) do not import ``bpy`` and are unit-testable.
The game API lives in :mod:`bge_extras.sky.game` (``API_VERSION`` 1).
"""

from . import clock, config, controller, profile, solar
from .clock import SimClock
from .config import SkyConfig
from .controller import SkyController

API_VERSION = 1

__all__ = (
    "API_VERSION",
    "SimClock",
    "SkyConfig",
    "SkyController",
    "clock",
    "config",
    "controller",
    "profile",
    "solar",
)
