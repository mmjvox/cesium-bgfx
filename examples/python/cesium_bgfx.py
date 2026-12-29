"""A small ctypes binding of the cesium-bgfx C API (include/cesium_bgfx/c_api.h).

    import cesium_bgfx as cb
    cfg = cb.Config(**{"source.tilesetUrl": "file:///data/tileset.json", "quality.msaaSamples": 1})
    with cb.Viewer.offscreen(cfg, 1280, 720) as viewer:
        for _ in range(200):
            viewer.render_frame()
        viewer.capture_frame("frame.png")
        viewer.render_frame(); viewer.render_frame()

Only the standard library is needed. Set CESIUM_BGFX_LIBRARY to the shared library
(libcesium_bgfx.so / .dylib / cesium_bgfx.dll), or pass its path to load().
"""
import ctypes as C
import os
import sys

CB_OK, CB_ERROR, CB_INVALID_ARGUMENT, CB_NOT_INITIALIZED, CB_NOT_FOUND = range(5)
API_VERSION = 1


class CameraView(C.Structure):
    _fields_ = [(n, C.c_double) for n in
                ("longitude_deg", "latitude_deg", "target_height_m", "distance_m", "heading_deg", "pitch_deg")]


class LonLatHeight(C.Structure):
    _fields_ = [("lon_deg", C.c_double), ("lat_deg", C.c_double), ("height_m", C.c_double)]


class Distance(C.Structure):
    _fields_ = [("straight_m", C.c_double), ("horizontal_m", C.c_double),
                ("vertical_m", C.c_double), ("geodesic_m", C.c_double)]


class LosResult(C.Structure):
    _fields_ = [("visible", C.c_int), ("total_m", C.c_double), ("visible_m", C.c_double),
                ("obstruction", LonLatHeight)]


_lib = None


def load(path=None):
    """Loads the shared library (once) and declares the functions used here."""
    global _lib
    if _lib is not None:
        return _lib
    path = path or os.environ.get("CESIUM_BGFX_LIBRARY")
    if not path:
        raise RuntimeError("set CESIUM_BGFX_LIBRARY to the cesium_bgfx shared library")
    lib = C.CDLL(path)
    P, S, D, I, U = C.c_void_p, C.c_char_p, C.c_double, C.c_int, C.c_uint32
    sig = {
        "cb_api_version": (I, []), "cb_last_error": (S, []),
        "cb_config_create": (P, []), "cb_config_destroy": (None, [P]),
        "cb_config_set_number": (I, [P, S, D]), "cb_config_set_string": (I, [P, S, S]),
        "cb_config_set_bool": (I, [P, S, I]), "cb_config_keys": (S, []),
        "cb_viewer_create_offscreen": (P, [P, U, U]), "cb_viewer_destroy": (None, [P]),
        "cb_viewer_initialize": (I, [P]), "cb_viewer_render_frame": (I, [P]), "cb_viewer_shutdown": (None, [P]),
        "cb_viewer_capture_frame": (I, [P, S]),
        "cb_viewer_get_camera_view": (I, [P, C.POINTER(CameraView)]),
        "cb_viewer_set_camera_view": (I, [P, C.POINTER(CameraView)]),
        "cb_measure_distance": (I, [LonLatHeight, LonLatHeight, C.POINTER(Distance)]),
        "cb_polygon_area_geodesic": (D, [C.POINTER(LonLatHeight), C.c_size_t]),
        "cb_line_of_sight": (I, [P, LonLatHeight, LonLatHeight, S, C.POINTER(LosResult)]),
        "cb_surface_height": (I, [P, D, D, C.POINTER(D)]),
    }
    for name, (res, args) in sig.items():
        fn = getattr(lib, name)
        fn.restype, fn.argtypes = res, args
    if lib.cb_api_version() != API_VERSION:
        raise RuntimeError("cesium-bgfx C API version mismatch")
    _lib = lib
    return lib


def _check(code):
    if code != CB_OK:
        raise RuntimeError((_lib.cb_last_error() or b"").decode() or "error %d" % code)
    return code


class Config:
    """A configuration; keys are listed by `Config.keys()` (e.g. "shadows.enabled")."""

    def __init__(self, **values):
        load()
        self.handle = _lib.cb_config_create()
        for key, value in values.items():
            self[key] = value

    def __setitem__(self, key, value):
        k = key.encode()
        if isinstance(value, bool):
            _check(_lib.cb_config_set_bool(self.handle, k, int(value)))
        elif isinstance(value, (int, float)):
            _check(_lib.cb_config_set_number(self.handle, k, float(value)))
        else:
            _check(_lib.cb_config_set_string(self.handle, k, str(value).encode()))

    @staticmethod
    def keys():
        load()
        return _lib.cb_config_keys().decode().splitlines()

    def __del__(self):
        if _lib and getattr(self, "handle", None):
            _lib.cb_config_destroy(self.handle)
            self.handle = None


class Viewer:
    def __init__(self, handle, config):
        self.handle, self._config = handle, config

    @classmethod
    def offscreen(cls, config, width, height):
        h = _lib.cb_viewer_create_offscreen(config.handle, width, height)
        if not h:
            _check(CB_ERROR)
        viewer = cls(h, config)
        _check(_lib.cb_viewer_initialize(h))
        return viewer

    def render_frame(self):
        return bool(_lib.cb_viewer_render_frame(self.handle))

    def capture_frame(self, png_path):
        _check(_lib.cb_viewer_capture_frame(self.handle, png_path.encode()))

    def camera_view(self):
        v = CameraView()
        _check(_lib.cb_viewer_get_camera_view(self.handle, C.byref(v)))
        return v

    def set_camera_view(self, view):
        _check(_lib.cb_viewer_set_camera_view(self.handle, C.byref(view)))

    def surface_height(self, lon, lat):
        h = C.c_double()
        code = _lib.cb_surface_height(self.handle, lon, lat, C.byref(h))
        return h.value if code == CB_OK else None

    def line_of_sight(self, observer, target, entity_id=None):
        r = LosResult()
        _check(_lib.cb_line_of_sight(self.handle, LonLatHeight(*observer), LonLatHeight(*target),
                                     entity_id.encode() if entity_id else None, C.byref(r)))
        return r

    def close(self):
        if self.handle:
            _lib.cb_viewer_shutdown(self.handle)
            _lib.cb_viewer_destroy(self.handle)
            self.handle = None

    __enter__ = lambda self: self
    __exit__ = lambda self, *a: self.close()


def measure_distance(a, b):
    load()
    d = Distance()
    _check(_lib.cb_measure_distance(LonLatHeight(*a), LonLatHeight(*b), C.byref(d)))
    return d


def polygon_area(ring):
    load()
    arr = (LonLatHeight * len(ring))(*[LonLatHeight(*p) for p in ring])
    return _lib.cb_polygon_area_geodesic(arr, len(ring))
