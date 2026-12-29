"""Drives the shared library through examples/python/cesium_bgfx.py (ctypes). Exit 77 = skipped."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "examples", "python"))
import cesium_bgfx as cb

lib_path, tileset, out_dir = sys.argv[1], sys.argv[2], sys.argv[3]
cb.load(lib_path)

d = cb.measure_distance((10, 45, 0), (10, 45, 100))
assert abs(d.straight_m - 100) < 1e-6 and abs(d.vertical_m - 100) < 1e-9, d.straight_m
area = cb.polygon_area([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)])
assert abs(area - 12308.78e6) < 12308.78e6 * 0.002, area
assert "shadows.enabled bool" in cb.Config.keys()
try:
    cb.Config(**{"no.such.key": 1})
    raise SystemExit("a bad key was accepted")
except RuntimeError as e:
    assert "no.such.key" in str(e)

cfg = cb.Config(**{"source.tilesetUrl": "file://" + tileset, "quality.msaaSamples": 1, "display.vsync": False,
                   "camera.longitudeDeg": -122.395, "camera.latitudeDeg": 37.783, "camera.distance": 1800.0,
                   "camera.pitchDeg": -35.0, "clouds.enabled": False})
try:
    viewer = cb.Viewer.offscreen(cfg, 320, 200)
except RuntimeError as e:
    print("SKIP:", e)
    raise SystemExit(77)
with viewer:
    for _ in range(300):
        assert viewer.render_frame()
    h = viewer.surface_height(-122.395, 37.790)
    assert h is not None and 5 < h < 150, h
    los = viewer.line_of_sight((-122.395, 37.79, 800.0), (-122.393, 37.788, 200.0), "py-los")
    assert los.visible, "a high observer sees the target"
    png = os.path.join(out_dir, "python.png")
    viewer.capture_frame(png)
    for _ in range(4):
        viewer.render_frame()
    assert os.path.getsize(png) > 100
print("python ctypes: ok")
