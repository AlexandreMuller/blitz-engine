"""BGE runtime for Blitz Ocean. This module intentionally does not import bpy."""

from array import array
import json
import math
import os

try:
    import bge
except ImportError:
    bge = None
from mathutils import Vector


class OceanHeightCache:
    """Lazy, bilinear CPU sampler for the compact cache exported by the addon."""

    def __init__(self, manifest_path):
        manifest_path = (bge.logic.expandPath(manifest_path)
                         if bge is not None else os.path.abspath(manifest_path))
        with open(manifest_path, "r", encoding="utf-8") as source:
            manifest = json.load(source)
        if manifest.get("version") != 1:
            raise ValueError("Versão do cache FFT não suportada")
        self.width = int(manifest["width"])
        self.height = int(manifest["height"])
        self.frame_start = int(manifest["frame_start"])
        self.frame_end = int(manifest["frame_end"])
        self.fps = float(manifest["fps"])
        self.time_scale = max(1.0e-8, float(manifest.get("time_scale", 1.0)))
        self.spatial_size = float(manifest["spatial_size"])
        self.path = os.path.join(os.path.dirname(manifest_path), manifest["heights"])
        self._frames = {}

    def _frame_data(self, frame):
        frame_count = self.frame_end - self.frame_start + 1
        frame = self.frame_start + (frame - self.frame_start) % frame_count
        if frame in self._frames:
            return self._frames[frame]
        values = array('f')
        with open(self.path, "rb") as source:
            source.seek((frame - self.frame_start) * self.width * self.height * 4)
            values.fromfile(source, self.width * self.height)
        self._frames[frame] = values
        # Previous/current/next are sufficient for interpolation and keep memory bounded.
        if len(self._frames) > 3:
            self._frames.pop(next(iter(self._frames)))
        return values

    def _sample(self, values, x, y):
        u = (x / self.spatial_size + 0.5) * self.width - 0.5
        v = (y / self.spatial_size + 0.5) * self.height - 0.5
        x0 = math.floor(u)
        y0 = math.floor(v)
        tx = u - x0
        ty = v - y0
        x1 = (x0 + 1) % self.width
        y1 = (y0 + 1) % self.height
        x0 %= self.width
        y0 %= self.height
        a = values[y0 * self.width + x0]
        b = values[y0 * self.width + x1]
        c = values[y1 * self.width + x0]
        d = values[y1 * self.width + x1]
        return (a * (1.0 - tx) + b * tx) * (1.0 - ty) + (c * (1.0 - tx) + d * tx) * ty

    def height_at(self, x, y, time):
        frame = self.frame_start + time * self.fps / self.time_scale
        frame0 = math.floor(frame)
        fraction = frame - frame0
        a = self._sample(self._frame_data(frame0), x, y)
        b = self._sample(self._frame_data(frame0 + 1), x, y)
        return a * (1.0 - fraction) + b * fraction


ComponentBase = bge.types.KX_PythonComponent if bge is not None else object


class OceanFollowComponent(ComponentBase):
    """Snap static clipmap patches and provide CPU-side wave queries."""

    args = {}

    def start(self, args):
        self._patches = []
        self._horizon = None
        self._horizon_snap = 1.0
        self._fft_cache = None
        self._time = 0.0
        for obj in self.object.children:
            if obj.get("ocean_horizon", False):
                self._horizon = obj
            elif "ocean_lod" in obj:
                cell = float(obj["ocean_cell_size"])
                self._patches.append((obj, cell))
                self._horizon_snap = max(self._horizon_snap, 2.0 * cell)
        self._patches.sort(key=lambda item: item[0]["ocean_lod"])
        self.update()

    def update(self):
        camera = self.object.scene.active_camera
        if camera is None:
            return
        self._time = bge.logic.getFrameTime() * float(self.object.get("time_scale", 1.0))
        cx, cy = camera.worldPosition.x, camera.worldPosition.y
        for patch, cell in self._patches:
            snap = 2.0 * cell
            patch.worldPosition.x = math.floor(cx / snap) * snap
            patch.worldPosition.y = math.floor(cy / snap) * snap
        if self._horizon is not None:
            self._horizon.worldPosition.x = math.floor(cx / self._horizon_snap) * self._horizon_snap
            self._horizon.worldPosition.y = math.floor(cy / self._horizon_snap) * self._horizon_snap

    @staticmethod
    def _wave_parameters():
        # Keep this table identical to node_ocean_waves in eevee_nodetree_lib.bsl.hh.
        return (
            (0.00, 1.00, 1.00, 1.00),
            (0.85, 0.55, 0.53, 1.17),
            (-0.55, 0.32, 0.31, 0.83),
            (1.75, 0.18, 0.17, 1.41),
        )

    def height_at(self, x, y, time=None):
        """Return the visible surface height, using wrapped/bilinear FFT sampling when enabled."""
        root = self.object
        t = self._time if time is None else float(time)
        if root.get("simulation_mode", "GERSTNER") == "FFT_BAKED":
            if self._fft_cache is None:
                manifest = root.get("fft_runtime_manifest", "")
                if not manifest:
                    raise RuntimeError("Gere e exporte o cache FFT antes das consultas de altura")
                self._fft_cache = OceanHeightCache(manifest)
            return float(root.get("ocean_level", 0.0)) + self._fft_cache.height_at(x, y, t)

        amplitude = float(root.get("amplitude", 0.65))
        wavelength = float(root.get("wavelength", 18.0))
        speed = float(root.get("speed", 1.0))
        direction = float(root.get("wind_direction", 0.65))
        height = float(root.get("ocean_level", 0.0))
        for angle, amp_scale, len_scale, speed_scale in self._wave_parameters():
            theta = direction + angle
            k = math.tau / max(0.01, wavelength * len_scale)
            c = math.sqrt(9.81 / k)
            phase = k * (math.cos(theta) * x + math.sin(theta) * y - c * speed * speed_scale * t)
            height += amplitude * amp_scale * math.sin(phase)
        return height

    def normal_at(self, x, y, time=None, epsilon=0.05):
        h_left = self.height_at(x - epsilon, y, time)
        h_right = self.height_at(x + epsilon, y, time)
        h_down = self.height_at(x, y - epsilon, time)
        h_up = self.height_at(x, y + epsilon, time)
        return Vector((h_left - h_right, h_down - h_up, 2.0 * epsilon)).normalized()
