# Embedding cesium-bgfx in another UI toolkit or language

`include/cesium_bgfx/c_api.h` is a stable C99 interface (`CB_API_VERSION 1`). It wraps
`GlobeViewer`, `GlobeViewerConfig`, the camera, entities and the spatial analysis tools
behind opaque handles, so it can be called from C, Python, Rust, C#, Qt, Flutter and so on.
Link `cesium_bgfx_shared` (`libcesium_bgfx.so` / `.dylib` / `cesium_bgfx.dll`) and load it,
or link `cesium_bgfx_static`.

## The shape of an integration

1. **Create a config** (`cb_config_create`, then `cb_config_set_number / _bool / _string` with
   dotted keys such as `source.tilesetUrl`, `shadows.enabled`; `cb_config_keys()` lists all).
2. **Give the library a window.** Either
   * `cb_viewer_create(config, &callbacks)`: *your* window. Implement `native_handle` (HWND,
     NSWindow\*, X11 window id + `Display*`, or `wl_surface*` + `wl_display*`), `get_size`,
     and `pump_events` (forward the toolkit's mouse / key events with `cb_input_*`); or
   * `cb_viewer_create_offscreen(config, w, h)`: no window at all (servers, CI, thumbnails).
3. **Drive it on one thread** (the *render thread*): `cb_viewer_initialize`, then
   `cb_viewer_render_frame` from your timer / paint callback (it returns 0 when the viewer
   wants to close), finally `cb_viewer_shutdown` + `cb_viewer_destroy`. `cb_viewer_run`
   does the loop for you if the library may own the thread.
4. **Change things while running** from any thread: `cb_config_*` + `cb_viewer_set_config`,
   `cb_viewer_set_camera_view`, `cb_entity_*`, `cb_viewer_set_terrain_analysis`,
   `cb_viewer_set_viewshed`. Queries that read the tiles (`cb_viewer_pick`,
   `cb_surface_height`, `cb_line_of_sight`, `cb_measure_*`) belong to the render thread,
   between frames.
5. Check the **return codes**; `cb_last_error()` explains the last failure on this thread.

## C

```c
#include <cesium_bgfx/c_api.h>

static void native_handle(void* user, cb_native_handle* out) {
    out->window = my_toolkit_native_window(user);   /* HWND / X11 Window / ... */
    out->display = my_toolkit_native_display(user); /* Display*; NULL on Windows / macOS */
}
static void get_size(void* user, cb_window_size* out) {
    my_toolkit_size(user, &out->width, &out->height);
    out->framebuffer_width = out->width * my_toolkit_scale(user);
    out->framebuffer_height = out->height * my_toolkit_scale(user);
}
static int pump(void* user, cb_input* input) {
    my_event e;
    while (my_toolkit_poll(user, &e)) {
        if (e.type == MOUSE_MOVE) cb_input_cursor_pos(input, e.x, e.y);
        if (e.type == MOUSE_BUTTON) cb_input_mouse_button(input, e.button, e.pressed, 0);
        if (e.type == WHEEL) cb_input_scroll(input, e.dy);
        if (e.type == CLOSE) return 0;
    }
    return 1;
}

cb_config* cfg = cb_config_create();
cb_config_set_string(cfg, "source.tilesetUrl", "https://example.com/tileset.json");
cb_config_set_bool(cfg, "shadows.enabled", 1);
cb_window_callbacks win = { sizeof win, my_window, native_handle, get_size, pump, NULL };
cb_viewer* viewer = cb_viewer_create(cfg, &win);
if (cb_viewer_initialize(viewer) != CB_OK) fprintf(stderr, "%s\n", cb_last_error());
while (cb_viewer_render_frame(viewer)) { /* your own loop, timers, ... */ }
cb_viewer_destroy(viewer);
```

`tests/c_api_test.c` is a complete, tested C99 program (offscreen).

## Qt

Create a `QWindow` (or a native child `QWidget` with `setAttribute(Qt::WA_NativeWindow)`),
hand `winId()` to `native_handle` (on X11 also `QX11Application` / `xcb` display; on Wayland
the `wl_surface`/`wl_display` from `QPlatformNativeInterface`), return `size()` and
`devicePixelRatio()`-scaled framebuffer size from `get_size`, and forward the events from
`QWindow::mouseMoveEvent` etc. through `cb_input_*` *by storing them and replaying them
in `pump_events`* (the library wants them on the render thread, once per frame). Render from a
`QTimer` / `requestUpdate()` on the GUI thread. Do not let Qt paint into the same window.

## Python (ctypes)

`examples/python/cesium_bgfx.py` is a small, dependency-free binding, tested by
`ctest -R python_ctypes`:

```python
import cesium_bgfx as cb
cb.load("/path/to/libcesium_bgfx.so")        # or set CESIUM_BGFX_LIBRARY
cfg = cb.Config(**{"source.tilesetUrl": "file:///data/tileset.json", "shadows.enabled": True})
with cb.Viewer.offscreen(cfg, 1280, 720) as v:
    for _ in range(300):
        v.render_frame()
    print(v.surface_height(-122.395, 37.79), v.line_of_sight((-122.4, 37.8, 500), (-122.39, 37.79, 20)).visible)
    v.capture_frame("frame.png"); v.render_frame(); v.render_frame()
```

For nanobind / pybind11, wrap the same functions; the handles are plain pointers.

## Rust, C#, Dart

* **Rust**: `bindgen include/cesium_bgfx/c_api.h` (the header is `extern "C"`, no C++ types).
* **C#**: `[DllImport("cesium_bgfx")]` the functions you need; structs are sequential and
  use fixed-size types (`cb_pick_result` carries `char[128]` buffers).
* **Flutter / Dart**: `dart:ffi` with `ffigen` on the header; render from a texture or a
  native child window and drive `cb_viewer_render_frame` from a ticker.

## Rules of thumb

* Strings you pass are copied. Strings you get back (`cb_last_error`, `cb_config_get_string`,
  `cb_config_keys`) are valid until the next such call **on the same thread**.
* Handles are not reference counted: destroy a viewer once, after `cb_viewer_shutdown`.
* Structs with a `size` first member (`cb_window_callbacks`, `cb_terrain_analysis`,
  `cb_viewshed`) are initialised by `cb_*_init` where provided; later versions add fields at
  the end and read only as much as `size` says.
* `cb_api_version()` must equal `CB_API_VERSION` of the header you compiled against.
