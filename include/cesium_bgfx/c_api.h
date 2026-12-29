/**
 * @file c_api.h
 * @brief Stable C99 interface of cesium-bgfx.
 *
 * Wraps GlobeViewer, GlobeViewerConfig, the camera, EntityManager and
 * SpatialAnalysis behind opaque handles and plain structs, so the library can be
 * used from C, Python (ctypes / cffi / nanobind), Rust (bindgen), C# (P/Invoke),
 * Qt, Flutter (dart:ffi) and other hosts.
 *
 * Conventions
 *  - Every function is `extern "C"`, uses only C99 types, and never throws. Functions
 *    that can fail return a #cb_result (or a null handle / 0) and record a message
 *    that cb_last_error() returns (per thread).
 *  - Strings are UTF-8, NUL-terminated, and copied by the library: a pointer you pass
 *    only needs to live for the duration of the call. Strings the library returns are
 *    valid until the next call on the same thread.
 *  - Angles are degrees, distances metres, colours are RGBA floats in [0, 1].
 *  - Structs that grow in later versions start with `size` (set it to sizeof the
 *    struct): the library reads only the fields your size covers.
 *  - Threads: the render thread is the one that calls cb_viewer_initialize() and
 *    cb_viewer_render_frame(); the functions marked "render thread" must be called
 *    from it between frames. The ones marked "any thread" are safe from any thread
 *    (see GlobeViewer for the semantics).
 *  - ABI: CB_API_VERSION changes when an existing function or struct layout changes.
 */
#ifndef CESIUM_BGFX_C_API_H
#define CESIUM_BGFX_C_API_H

#include <stddef.h>
#include <stdint.h>

#if defined(CESIUM_BGFX_STATIC_DEFINE)
#define CB_API
#elif defined(_WIN32) || defined(__CYGWIN__)
#if defined(cesium_bgfx_EXPORTS)
#define CB_API __declspec(dllexport)
#else
#define CB_API __declspec(dllimport)
#endif
#else
#define CB_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Version of this interface (incremented on incompatible changes). */
#define CB_API_VERSION 1

/** @return CB_API_VERSION of the library you are linked against. Check it at start-up. */
CB_API int cb_api_version(void);
/** @return The library version as "major.minor.patch". */
CB_API const char* cb_library_version(void);

/** Result codes. */
typedef enum cb_result {
    CB_OK = 0,
    CB_ERROR = 1,             /**< see cb_last_error() */
    CB_INVALID_ARGUMENT = 2,  /**< a null handle, a bad key or a value out of range */
    CB_NOT_INITIALIZED = 3,
    CB_NOT_FOUND = 4
} cb_result;

/** @return The message of the last error on this thread, or "" . */
CB_API const char* cb_last_error(void);

/* ------------------------------------------------------------------------- */
/* Handles                                                                    */
/* ------------------------------------------------------------------------- */
typedef struct cb_config cb_config;   /**< a GlobeViewerConfig */
typedef struct cb_viewer cb_viewer;   /**< a GlobeViewer with its window */
typedef struct cb_input cb_input;     /**< the viewer's InputController (valid inside pump_events) */

/* ------------------------------------------------------------------------- */
/* Configuration                                                              */
/* ------------------------------------------------------------------------- */

/** Creates a configuration with the library defaults. Free with cb_config_destroy(). */
CB_API cb_config* cb_config_create(void);
CB_API void cb_config_destroy(cb_config* config);
CB_API cb_config* cb_config_clone(const cb_config* config);

/**
 * Sets a value by its dotted path in GlobeViewerConfig, e.g. "display.width",
 * "quality.msaaSamples", "source.tilesetUrl", "lighting.sunElevationDeg",
 * "camera.longitudeDeg", "shadows.enabled", "atmosphere.physical",
 * "scene.mode" (0 = 3D, 1 = 2D, 2 = Columbus), "hardware.rendererType"
 * (see cb_renderer_type), "postProcess.enabled", "terrainAnalysis.mode".
 * cb_config_keys() lists every key. Numbers convert to the field's type.
 */
CB_API cb_result cb_config_set_number(cb_config* config, const char* key, double value);
CB_API cb_result cb_config_set_bool(cb_config* config, const char* key, int value);
CB_API cb_result cb_config_set_string(cb_config* config, const char* key, const char* value);
CB_API cb_result cb_config_get_number(const cb_config* config, const char* key, double* value);
CB_API cb_result cb_config_get_string(const cb_config* config, const char* key, const char** value);
/** @return A newline separated list of every key and its kind ("number", "bool", "string"). */
CB_API const char* cb_config_keys(void);
/** Applies a quality preset (0 Low, 1 Medium, 2 High, 3 Ultra, 4 Auto). */
CB_API cb_result cb_config_set_quality_preset(cb_config* config, int preset);

/** Values of "hardware.rendererType". */
typedef enum cb_renderer_type {
    CB_RENDERER_AUTO = -1,
    CB_RENDERER_VULKAN = 1,
    CB_RENDERER_OPENGL = 2,
    CB_RENDERER_METAL = 3,
    CB_RENDERER_DIRECT3D11 = 4,
    CB_RENDERER_NOOP = 5
} cb_renderer_type;

/* ------------------------------------------------------------------------- */
/* Window                                                                     */
/* ------------------------------------------------------------------------- */

/** What bgfx draws into. All members are zero for an offscreen (headless) window. */
typedef struct cb_native_handle {
    int wayland;     /**< nonzero: `window` is a wl_surface* and `display` a wl_display* */
    void* window;    /**< HWND, NSWindow* / CAMetalLayer*, X11 Window id, or wl_surface*; NULL = offscreen */
    void* display;   /**< Display* (X11) or wl_display* (Wayland); NULL on Windows and macOS */
} cb_native_handle;

typedef struct cb_window_size {
    uint32_t width, height;                 /**< window coordinates (those of mouse positions) */
    uint32_t framebuffer_width, framebuffer_height; /**< pixels (larger on HiDPI screens) */
} cb_window_size;

/**
 * The host's window. Embed the viewer in any toolkit by implementing these
 * callbacks (see docs/EMBEDDING.md). All callbacks run on the render thread.
 */
typedef struct cb_window_callbacks {
    uint32_t size;      /**< sizeof(cb_window_callbacks) */
    void* user;         /**< passed back to every callback */
    /** Fills in the native handle (see cb_native_handle). Required. */
    void (*native_handle)(void* user, cb_native_handle* out);
    /** Fills in the current size. Required. */
    void (*get_size)(void* user, cb_window_size* out);
    /**
     * Once per frame: handle the toolkit's pending events and forward mouse / key
     * events to `input` with the cb_input_* functions. Return 0 when the window was
     * closed. Optional (NULL = never closes, no input).
     */
    int (*pump_events)(void* user, cb_input* input);
    /** Refresh rate in Hz, or 0. Optional. */
    double (*refresh_rate)(void* user);
} cb_window_callbacks;

/* Input forwarding (inside pump_events). Positions in window coordinates, top left origin. */
CB_API void cb_input_mouse_button(cb_input* input, int button /* 0 left, 1 right, 2 middle */, int pressed, int modifiers);
CB_API void cb_input_cursor_pos(cb_input* input, double x, double y);
CB_API void cb_input_scroll(cb_input* input, double y_offset);
/** `key` uses GLFW-style codes (ASCII for letters / digits, 256 Escape, 262-265 arrows ...: see ControlSettings.h). */
CB_API void cb_input_key(cb_input* input, int key, int pressed);
CB_API void cb_input_focus_lost(cb_input* input);
CB_API void cb_input_finger(cb_input* input, int64_t finger_id, int phase /* 0 down, 1 move, 2 up */, double x, double y);

/* ------------------------------------------------------------------------- */
/* Viewer                                                                     */
/* ------------------------------------------------------------------------- */

/**
 * Creates a viewer drawing into the host's window. The configuration is copied.
 * Nothing is created on the GPU until cb_viewer_initialize().
 */
CB_API cb_viewer* cb_viewer_create(const cb_config* config, const cb_window_callbacks* window);
/**
 * Creates a viewer that renders offscreen at a fixed size (no window system, no
 * display: for servers, CI, screenshots). Needs a Vulkan device (software ones such
 * as lavapipe work). Read frames with cb_viewer_capture_frame().
 */
CB_API cb_viewer* cb_viewer_create_offscreen(const cb_config* config, uint32_t width, uint32_t height);
CB_API void cb_viewer_destroy(cb_viewer* viewer);

/** Creates the GPU and streaming resources. Render thread. */
CB_API cb_result cb_viewer_initialize(cb_viewer* viewer);
/** Renders one frame. @return 1 to continue, 0 once the viewer should close. Render thread. */
CB_API int cb_viewer_render_frame(cb_viewer* viewer);
/** Loops cb_viewer_render_frame() until it ends, then shuts down. @return 0 or an exit code. */
CB_API int cb_viewer_run(cb_viewer* viewer);
CB_API void cb_viewer_shutdown(cb_viewer* viewer);
/** Any thread. */
CB_API void cb_viewer_request_quit(cb_viewer* viewer);
CB_API int cb_viewer_is_initialized(const cb_viewer* viewer);
/** True if depth is reversed (see BgfxContext::isReversedZ). */
CB_API int cb_viewer_uses_reversed_depth(const cb_viewer* viewer);
/** Replaces the whole configuration (applies what changed). Any thread. */
CB_API cb_result cb_viewer_set_config(cb_viewer* viewer, const cb_config* config);
/** Copies the settings in effect into `out` (create it with cb_config_create). */
CB_API cb_result cb_viewer_get_config(const cb_viewer* viewer, cb_config* out);
/**
 * Writes the next rendered frame to a PNG file (the file exists after the frame after
 * next). Works offscreen and in a window. Render thread.
 */
CB_API cb_result cb_viewer_capture_frame(cb_viewer* viewer, const char* png_path);

/* Scene mode: 0 = 3D, 1 = 2D, 2 = Columbus view. Any thread. */
CB_API cb_result cb_viewer_set_scene_mode(cb_viewer* viewer, int mode, double morph_seconds);
CB_API int cb_viewer_get_scene_mode(const cb_viewer* viewer);

/* ------------------------------------------------------------------------- */
/* Camera (GlobeCamera)                                                       */
/* ------------------------------------------------------------------------- */

/** A camera pose: an orbit around a target point on the globe. */
typedef struct cb_camera_view {
    double longitude_deg, latitude_deg;
    double target_height_m;
    double distance_m;
    double heading_deg;
    double pitch_deg; /**< negative = looking down */
} cb_camera_view;

/** Any thread (a snapshot from the end of the last frame). */
CB_API cb_result cb_viewer_get_camera_view(const cb_viewer* viewer, cb_camera_view* out);
/** Any thread; applied at the start of the next frame. */
CB_API cb_result cb_viewer_set_camera_view(cb_viewer* viewer, const cb_camera_view* view);
/** The camera position in ECEF metres. Render thread. */
CB_API cb_result cb_viewer_get_camera_position_ecef(const cb_viewer* viewer, double out_xyz[3]);

/** Result of a pick. */
typedef struct cb_pick_result {
    int hit;                /**< something under the cursor */
    int hit_geometry;       /**< 0 = fell back to the ellipsoid */
    double longitude_deg, latitude_deg, height_m;
    double position_ecef[3];
    char entity_id[128];    /**< set when an entity was picked (else "") */
    char entity_name[128];
    int64_t feature_id;     /**< 3D Tiles feature id, or -1 */
} cb_pick_result;

/** Picks at window coordinates: entities first, then tiles. Render thread, between frames. */
CB_API cb_result cb_viewer_pick(cb_viewer* viewer, double x, double y, cb_pick_result* out);
/** The result of the last Pick action (a click). Any thread. */
CB_API cb_result cb_viewer_last_pick(const cb_viewer* viewer, cb_pick_result* out);

/* ------------------------------------------------------------------------- */
/* Entities (EntityManager)                                                   */
/* ------------------------------------------------------------------------- */

typedef struct cb_color { float r, g, b, a; } cb_color;
typedef struct cb_lonlatheight { double lon_deg, lat_deg, height_m; } cb_lonlatheight;

/** How heights are interpreted: 0 absolute (ellipsoid), 1 clamp to ground, 2 relative to ground. */
typedef enum cb_height_mode { CB_HEIGHT_ABSOLUTE = 0, CB_HEIGHT_CLAMP = 1, CB_HEIGHT_RELATIVE = 2 } cb_height_mode;

/** A pin with an optional label. All entity functions work from any thread. */
CB_API cb_result cb_entity_add_marker(cb_viewer* viewer, const char* id, cb_lonlatheight position, const char* label,
                                      cb_color color, int height_mode);
CB_API cb_result cb_entity_add_polyline(cb_viewer* viewer, const char* id, const cb_lonlatheight* positions, size_t count,
                                        cb_color color, float width_px, int height_mode);
/** A filled polygon with an outline; `positions` is the outer ring. */
CB_API cb_result cb_entity_add_polygon(cb_viewer* viewer, const char* id, const cb_lonlatheight* positions, size_t count,
                                       cb_color fill, cb_color outline, int height_mode);
/** A glTF model (.glb) at a position; angles in degrees. */
CB_API cb_result cb_entity_add_model(cb_viewer* viewer, const char* id, const char* glb_path, cb_lonlatheight position,
                                     float scale, double heading_deg, double pitch_deg, double roll_deg, int height_mode);
CB_API cb_result cb_entity_remove(cb_viewer* viewer, const char* id);
CB_API cb_result cb_entity_set_visible(cb_viewer* viewer, const char* id, int visible);
CB_API void cb_entity_clear(cb_viewer* viewer);
/** Follows an entity with the camera; NULL or "" lets go. */
CB_API cb_result cb_viewer_track_entity(cb_viewer* viewer, const char* id);
/**
 * Loads GeoJSON / KML / CZML from a file (`path`) or from text (`text`, used if not
 * NULL / empty). `format`: 0 auto, 1 GeoJSON, 2 KML, 3 CZML. @return the number of
 * entities loaded, or a negative value on error (see cb_last_error()).
 */
CB_API int64_t cb_vector_source_add(cb_viewer* viewer, const char* layer_id, const char* path, const char* text, int format,
                                    int clamp_to_ground);
CB_API int64_t cb_vector_source_remove(cb_viewer* viewer, const char* layer_id);

/* ------------------------------------------------------------------------- */
/* Spatial analysis (SpatialAnalysis)                                         */
/* ------------------------------------------------------------------------- */

/** Straight, horizontal, vertical and surface distance between two points. Pure maths: any thread. */
typedef struct cb_distance {
    double straight_m;
    double horizontal_m;
    double vertical_m;   /**< b - a */
    double geodesic_m;   /**< along the WGS84 surface, ignoring height */
} cb_distance;
CB_API cb_result cb_measure_distance(cb_lonlatheight a, cb_lonlatheight b, cb_distance* out);
/** Area of a polygon on the WGS84 surface (m^2). Any thread. */
CB_API double cb_polygon_area_geodesic(const cb_lonlatheight* ring, size_t count);

/** The following use the tiles drawn last frame: render thread, between frames. */
/** Length of a path draped onto the loaded surface (where no surface is loaded the path keeps its own heights). */
CB_API cb_result cb_measure_polyline_clamped(cb_viewer* viewer, const cb_lonlatheight* path, size_t count,
                                             double max_segment_m, double* out_length_m);
/** 3D area of a polygon draped onto the surface (m^2). */
CB_API cb_result cb_measure_polygon_area_3d(cb_viewer* viewer, const cb_lonlatheight* ring, size_t count, double* out_area_m2);
/** Height of a point above the surface below it. CB_NOT_FOUND where no surface is loaded. */
CB_API cb_result cb_height_above_terrain(cb_viewer* viewer, cb_lonlatheight position, double* out_height_m);
CB_API cb_result cb_surface_height(cb_viewer* viewer, double lon_deg, double lat_deg, double* out_height_m);

typedef struct cb_los_result {
    int visible;
    double total_m;
    double visible_m;           /**< length of the segment before the obstruction */
    cb_lonlatheight obstruction; /**< valid when not visible */
} cb_los_result;
/**
 * Line of sight from an observer to a target. With a non-NULL `entity_id` the result is
 * drawn: a green segment up to the obstruction and a red one beyond it (entities
 * `<id>/visible`, `<id>/occluded`), replacing a previous result with that id.
 */
CB_API cb_result cb_line_of_sight(cb_viewer* viewer, cb_lonlatheight observer, cb_lonlatheight target, const char* entity_id,
                                  cb_los_result* out);

/** Terrain shading modes. */
typedef enum cb_terrain_mode { CB_TERRAIN_NONE = 0, CB_TERRAIN_ELEVATION = 1, CB_TERRAIN_SLOPE = 2, CB_TERRAIN_ASPECT = 3 } cb_terrain_mode;
typedef struct cb_ramp_stop { float value; cb_color color; } cb_ramp_stop;
typedef struct cb_terrain_analysis {
    uint32_t size;                 /**< sizeof(cb_terrain_analysis) */
    int mode;                      /**< cb_terrain_mode */
    const cb_ramp_stop* ramp;      /**< up to 8 stops; NULL / 0 = default ramp */
    size_t ramp_count;
    float opacity;
    double contour_interval_m;     /**< 0 = no contour lines */
    int contour_index_every;
    cb_color contour_color;
    float contour_width_px;
} cb_terrain_analysis;
/** Fills `out` with the defaults. */
CB_API void cb_terrain_analysis_init(cb_terrain_analysis* out);
CB_API cb_result cb_viewer_set_terrain_analysis(cb_viewer* viewer, const cb_terrain_analysis* settings);

typedef struct cb_viewshed {
    uint32_t size;                 /**< sizeof(cb_viewshed) */
    int enabled;
    cb_lonlatheight observer;
    int observer_relative_to_ground;
    double max_distance_m;
    double heading_deg, pitch_deg, horizontal_fov_deg, vertical_fov_deg;
    cb_color visible_color, occluded_color;
    float opacity;
    uint32_t resolution;           /**< of one cube face of the depth map */
} cb_viewshed;
CB_API void cb_viewshed_init(cb_viewshed* out);
CB_API cb_result cb_viewer_set_viewshed(cb_viewer* viewer, const cb_viewshed* settings);

/* ------------------------------------------------------------------------- */
/* Backend information                                                        */
/* ------------------------------------------------------------------------- */

/** Facts about the renderer in use (after cb_viewer_initialize). */
typedef struct cb_backend_info {
    char renderer[32];
    int homogeneous_depth;   /**< clip depth -1..1 (OpenGL) rather than 0..1 */
    int origin_bottom_left;
    uint32_t max_texture_samplers;
    uint32_t max_texture_size;
    int headless;
    int supported;           /**< every hard requirement is met */
} cb_backend_info;
CB_API cb_result cb_viewer_get_backend_info(const cb_viewer* viewer, cb_backend_info* out);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* CESIUM_BGFX_C_API_H */
