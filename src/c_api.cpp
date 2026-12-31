#include <cesium_bgfx/c_api.h>

#include <cesium_bgfx/GlobeViewer.h>
#include <cesium_bgfx/OffscreenWindow.h>
#include <cesium_bgfx/VectorMath.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <string>

using namespace cesium_bgfx;

// ---------------------------------------------------------------------------------------------
// Handles
// ---------------------------------------------------------------------------------------------
struct cb_config {
    GlobeViewerConfig value;
    std::string scratch; // the string cb_config_get_string returns
};

struct cb_input {
    InputController* controller = nullptr;
};

namespace {

thread_local std::string tError;
thread_local std::string tScratch;

cb_result fail(cb_result code, const std::string& message) {
    tError = message;
    return code;
}

template <typename F>
cb_result guarded(F&& body) noexcept {
    try {
        return body();
    } catch (const std::exception& e) {
        return fail(CB_ERROR, e.what());
    } catch (...) {
        return fail(CB_ERROR, "unknown exception");
    }
}

Color toColor(const cb_color& c) { return Color(c.r, c.g, c.b, c.a); }
LonLatHeight toLlh(const cb_lonlatheight& p) { return {p.lon_deg, p.lat_deg, p.height_m}; }
cb_lonlatheight fromLlh(const LonLatHeight& p) { return {p.lonDeg, p.latDeg, p.heightMeters}; }
HeightMode toHeightMode(int mode) {
    return mode == CB_HEIGHT_CLAMP ? HeightMode::ClampToGround : (mode == CB_HEIGHT_RELATIVE ? HeightMode::RelativeToGround : HeightMode::Absolute);
}
std::vector<LonLatHeight> toPath(const cb_lonlatheight* p, size_t n) {
    std::vector<LonLatHeight> out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) out.push_back(toLlh(p[i]));
    return out;
}

template <size_t N>
void copyString(char (&dst)[N], const std::string& src) {
    std::snprintf(dst, N, "%s", src.c_str());
}

// ----- window adapter -----
class CWindow final : public Window {
public:
    explicit CWindow(const cb_window_callbacks& cb) : _cb(cb) {}
    NativeWindowHandle nativeHandle() const override {
        cb_native_handle h{};
        if (_cb.native_handle) _cb.native_handle(_cb.user, &h);
        NativeWindowHandle out;
        out.kind = h.wayland ? NativeWindowHandle::Kind::Wayland : NativeWindowHandle::Kind::Default;
        out.window = h.window;
        out.display = h.display;
        return out;
    }
    WindowSize size() const override {
        cb_window_size s{};
        if (_cb.get_size) _cb.get_size(_cb.user, &s);
        return {s.width, s.height, s.framebuffer_width, s.framebuffer_height};
    }
    double refreshRate() const override { return _cb.refresh_rate ? _cb.refresh_rate(_cb.user) : 0.0; }
    bool pumpEvents(InputController& input) override {
        if (!_cb.pump_events) return true;
        cb_input handle;
        handle.controller = &input;
        return _cb.pump_events(_cb.user, &handle) != 0;
    }

private:
    cb_window_callbacks _cb;
};

// ----- config keys -----
struct KeyInfo {
    enum Kind { Number, Bool, String } kind;
    std::function<void(GlobeViewerConfig&, double)> setNumber;
    std::function<double(const GlobeViewerConfig&)> getNumber;
    std::function<void(GlobeViewerConfig&, const std::string&)> setString;
    std::function<std::string(const GlobeViewerConfig&)> getString;
};

#define KEY_NUM(path, expr) \
    m[path] = {KeyInfo::Number, [](GlobeViewerConfig& c, double v) { (expr) = static_cast<std::remove_reference_t<decltype(expr)>>(v); }, \
               [](const GlobeViewerConfig& c) { return static_cast<double>(expr); }, {}, {}};
#define KEY_BOOL(path, expr) \
    m[path] = {KeyInfo::Bool, [](GlobeViewerConfig& c, double v) { (expr) = v != 0.0; }, \
               [](const GlobeViewerConfig& c) { return (expr) ? 1.0 : 0.0; }, {}, {}};
#define KEY_STR(path, expr) \
    m[path] = {KeyInfo::String, {}, {}, [](GlobeViewerConfig& c, const std::string& v) { (expr) = v; }, \
               [](const GlobeViewerConfig& c) { return std::string(expr); }};
#define KEY_ENUM(path, expr, type) \
    m[path] = {KeyInfo::Number, [](GlobeViewerConfig& c, double v) { (expr) = static_cast<type>(static_cast<int>(v)); }, \
               [](const GlobeViewerConfig& c) { return static_cast<double>(static_cast<int>(expr)); }, {}, {}};

const std::map<std::string, KeyInfo>& keys() {
    static const std::map<std::string, KeyInfo> table = [] {
        std::map<std::string, KeyInfo> m;
        KEY_STR("display.title", c.display.title)
        KEY_NUM("display.width", c.display.width)
        KEY_NUM("display.height", c.display.height)
        KEY_BOOL("display.fullscreen", c.display.fullscreen)
        KEY_BOOL("display.resizable", c.display.resizable)
        KEY_BOOL("display.vsync", c.display.vsync)
        KEY_NUM("display.maxFps", c.display.maxFps)
        KEY_BOOL("display.hud", c.display.hud)
        KEY_NUM("quality.maximumScreenSpaceError", c.quality.maximumScreenSpaceError)
        KEY_NUM("quality.msaaSamples", c.quality.msaaSamples)
        KEY_BOOL("quality.anisotropicFiltering", c.quality.anisotropicFiltering)
        KEY_BOOL("quality.forbidHoles", c.quality.forbidHoles)
        KEY_BOOL("quality.autoDetect", c.quality.autoDetect)
        KEY_BOOL("quality.adaptive.enabled", c.quality.adaptive.enabled)
        KEY_NUM("quality.adaptive.targetFps", c.quality.adaptive.targetFps)
        KEY_NUM("hardware.workerThreads", c.hardware.workerThreads)
        KEY_NUM("hardware.maximumSimultaneousTileLoads", c.hardware.maximumSimultaneousTileLoads)
        KEY_NUM("hardware.maximumCachedBytes", c.hardware.maximumCachedBytes)
        KEY_BOOL("hardware.autoTune", c.hardware.autoTune)
        KEY_BOOL("hardware.diskCache.enabled", c.hardware.diskCache.enabled)
        KEY_STR("hardware.diskCache.path", c.hardware.diskCache.path)
        // cb_renderer_type values are part of the stable ABI; bgfx's enum values are not.
        m["hardware.rendererType"] = {
            KeyInfo::Number,
            [](GlobeViewerConfig& c, double v) {
                switch (static_cast<int>(v)) {
                    case CB_RENDERER_VULKAN: c.hardware.rendererType = bgfx::RendererType::Vulkan; break;
                    case CB_RENDERER_OPENGL: c.hardware.rendererType = bgfx::RendererType::OpenGL; break;
                    case CB_RENDERER_METAL: c.hardware.rendererType = bgfx::RendererType::Metal; break;
                    case CB_RENDERER_DIRECT3D11: c.hardware.rendererType = bgfx::RendererType::Direct3D11; break;
                    case CB_RENDERER_NOOP: c.hardware.rendererType = bgfx::RendererType::Noop; break;
                    default: c.hardware.rendererType = bgfx::RendererType::Count; break;
                }
            },
            [](const GlobeViewerConfig& c) {
                switch (c.hardware.rendererType) {
                    case bgfx::RendererType::Vulkan: return static_cast<double>(CB_RENDERER_VULKAN);
                    case bgfx::RendererType::OpenGL: return static_cast<double>(CB_RENDERER_OPENGL);
                    case bgfx::RendererType::Metal: return static_cast<double>(CB_RENDERER_METAL);
                    case bgfx::RendererType::Direct3D11: return static_cast<double>(CB_RENDERER_DIRECT3D11);
                    case bgfx::RendererType::Noop: return static_cast<double>(CB_RENDERER_NOOP);
                    default: return static_cast<double>(CB_RENDERER_AUTO);
                }
            },
            {}, {}};
        KEY_STR("source.tilesetUrl", c.source.tilesetUrl)
        KEY_NUM("source.ionAssetId", c.source.ionAssetId)
        KEY_STR("source.ionAccessToken", c.source.ionAccessToken)
        KEY_NUM("source.overlayIonAssetId", c.source.overlayIonAssetId)
        KEY_STR("source.overlayTmsUrl", c.source.overlayTmsUrl)
        KEY_NUM("lighting.sunAzimuthDeg", c.lighting.sunAzimuthDeg)
        KEY_NUM("lighting.sunElevationDeg", c.lighting.sunElevationDeg)
        KEY_NUM("lighting.sunIntensity", c.lighting.sunIntensity)
        KEY_NUM("lighting.ambientStrength", c.lighting.ambientStrength)
        KEY_BOOL("lighting.sunFromClock", c.lighting.sunFromClock)
        KEY_NUM("camera.longitudeDeg", c.camera.longitudeDeg)
        KEY_NUM("camera.latitudeDeg", c.camera.latitudeDeg)
        KEY_NUM("camera.targetHeight", c.camera.targetHeight)
        KEY_NUM("camera.distance", c.camera.distance)
        KEY_NUM("camera.headingDeg", c.camera.headingDeg)
        KEY_NUM("camera.pitchDeg", c.camera.pitchDeg)
        KEY_STR("screenshot.path", c.screenshot.path)
        KEY_NUM("screenshot.timeoutSec", c.screenshot.timeoutSec)
        KEY_ENUM("scene.mode", c.scene.mode, SceneMode)
        KEY_NUM("scene.morphDurationSeconds", c.scene.morphDurationSeconds)
        KEY_NUM("scene.terrainExaggeration", c.scene.terrainExaggeration)
        KEY_BOOL("scene.undergroundInspection", c.scene.undergroundInspection)
        KEY_BOOL("shadows.enabled", c.shadows.enabled)
        KEY_NUM("shadows.resolution", c.shadows.resolution)
        KEY_NUM("shadows.maxDistance", c.shadows.maxDistance)
        KEY_BOOL("ocean.enabled", c.ocean.enabled)
        KEY_NUM("ocean.seaLevel", c.ocean.seaLevel)
        KEY_BOOL("ocean.proceduralCoastline", c.ocean.proceduralCoastline)
        KEY_BOOL("atmosphere.physical", c.atmosphere.physical)
        KEY_BOOL("clouds.enabled", c.clouds.enabled)
        KEY_NUM("clouds.coverage", c.clouds.coverage)
        KEY_BOOL("nightLights.enabled", c.nightLights.enabled)
        KEY_BOOL("postProcess.enabled", c.postProcess.enabled)
        KEY_BOOL("postProcess.fxaa", c.postProcess.fxaa)
        KEY_BOOL("postProcess.bloom.enabled", c.postProcess.bloom.enabled)
        KEY_BOOL("postProcess.ssao.enabled", c.postProcess.ssao.enabled)
        KEY_NUM("postProcess.exposure", c.postProcess.exposure)
        KEY_ENUM("terrainAnalysis.mode", c.terrainAnalysis.mode, TerrainShadingMode)
        KEY_NUM("terrainAnalysis.contourIntervalMeters", c.terrainAnalysis.contourIntervalMeters)
        KEY_NUM("terrainAnalysis.opacity", c.terrainAnalysis.opacity)
        KEY_BOOL("viewshed.enabled", c.viewshed.enabled)
        KEY_NUM("viewshed.maxDistanceMeters", c.viewshed.maxDistanceMeters)
        KEY_BOOL("handleQuitSignals", c.handleQuitSignals)
        return m;
    }();
    return table;
}

} // namespace

struct cb_viewer {
    std::shared_ptr<Window> window;
    std::unique_ptr<GlobeViewer> viewer;
};

#define CHECK_PTR(p) \
    if (!(p)) return fail(CB_INVALID_ARGUMENT, "null argument " #p)

extern "C" {

int cb_api_version(void) { return CB_API_VERSION; }
const char* cb_library_version(void) { return "0.1.0"; }
const char* cb_last_error(void) { return tError.c_str(); }

// ---- config ----
cb_config* cb_config_create(void) {
    try {
        return new cb_config();
    } catch (...) {
        return nullptr;
    }
}
void cb_config_destroy(cb_config* config) { delete config; }
cb_config* cb_config_clone(const cb_config* config) {
    try {
        return config ? new cb_config{config->value, {}} : nullptr;
    } catch (...) {
        return nullptr;
    }
}

cb_result cb_config_set_number(cb_config* config, const char* key, double value) {
    return guarded([&] {
        CHECK_PTR(config);
        CHECK_PTR(key);
        const auto it = keys().find(key);
        if (it == keys().end() || !it->second.setNumber) return fail(CB_INVALID_ARGUMENT, std::string("no numeric key ") + key);
        it->second.setNumber(config->value, value);
        return CB_OK;
    });
}
cb_result cb_config_set_bool(cb_config* config, const char* key, int value) { return cb_config_set_number(config, key, value ? 1.0 : 0.0); }
cb_result cb_config_set_string(cb_config* config, const char* key, const char* value) {
    return guarded([&] {
        CHECK_PTR(config);
        CHECK_PTR(key);
        CHECK_PTR(value);
        const auto it = keys().find(key);
        if (it == keys().end() || !it->second.setString) return fail(CB_INVALID_ARGUMENT, std::string("no string key ") + key);
        it->second.setString(config->value, value);
        return CB_OK;
    });
}
cb_result cb_config_get_number(const cb_config* config, const char* key, double* value) {
    return guarded([&] {
        CHECK_PTR(config);
        CHECK_PTR(key);
        CHECK_PTR(value);
        const auto it = keys().find(key);
        if (it == keys().end() || !it->second.getNumber) return fail(CB_INVALID_ARGUMENT, std::string("no numeric key ") + key);
        *value = it->second.getNumber(config->value);
        return CB_OK;
    });
}
cb_result cb_config_get_string(const cb_config* config, const char* key, const char** value) {
    return guarded([&] {
        CHECK_PTR(config);
        CHECK_PTR(key);
        CHECK_PTR(value);
        const auto it = keys().find(key);
        if (it == keys().end() || !it->second.getString) return fail(CB_INVALID_ARGUMENT, std::string("no string key ") + key);
        tScratch = it->second.getString(config->value);
        *value = tScratch.c_str();
        return CB_OK;
    });
}
const char* cb_config_keys(void) {
    static const std::string list = [] {
        std::string s;
        for (const auto& [name, info] : keys()) {
            s += name + (info.kind == KeyInfo::Number ? " number\n" : (info.kind == KeyInfo::Bool ? " bool\n" : " string\n"));
        }
        return s;
    }();
    return list.c_str();
}
cb_result cb_config_set_quality_preset(cb_config* config, int preset) {
    return guarded([&] {
        CHECK_PTR(config);
        if (preset < 0 || preset > 4) return fail(CB_INVALID_ARGUMENT, "preset out of range");
        config->value.quality = QualitySettings::fromPreset(static_cast<QualityPreset>(preset));
        return CB_OK;
    });
}

// ---- input ----
void cb_input_mouse_button(cb_input* in, int button, int pressed, int modifiers) {
    if (in && in->controller) in->controller->onMouseButton(static_cast<MouseButton>(button), pressed != 0, static_cast<uint8_t>(modifiers));
}
void cb_input_cursor_pos(cb_input* in, double x, double y) {
    if (in && in->controller) in->controller->onCursorPos(x, y);
}
void cb_input_scroll(cb_input* in, double y) {
    if (in && in->controller) in->controller->onScroll(y);
}
void cb_input_key(cb_input* in, int key, int pressed) {
    if (in && in->controller) in->controller->onKey(static_cast<Key>(key), pressed != 0);
}
void cb_input_focus_lost(cb_input* in) {
    if (in && in->controller) in->controller->onFocusLost();
}
void cb_input_finger(cb_input* in, int64_t id, int phase, double x, double y) {
    if (!in || !in->controller) return;
    if (phase == 0) in->controller->onFingerDown(id, x, y);
    else if (phase == 1) in->controller->onFingerMove(id, x, y);
    else in->controller->onFingerUp(id);
}

// ---- viewer ----
cb_viewer* cb_viewer_create(const cb_config* config, const cb_window_callbacks* window) {
    try {
        if (!config || !window || !window->native_handle || !window->get_size) {
            fail(CB_INVALID_ARGUMENT, "config and window callbacks (native_handle, get_size) are required");
            return nullptr;
        }
        auto v = std::make_unique<cb_viewer>();
        v->window = std::make_shared<CWindow>(*window);
        v->viewer = std::make_unique<GlobeViewer>(config->value, v->window);
        return v.release();
    } catch (const std::exception& e) {
        fail(CB_ERROR, e.what());
        return nullptr;
    }
}
cb_viewer* cb_viewer_create_offscreen(const cb_config* config, uint32_t width, uint32_t height) {
    try {
        if (!config || width == 0 || height == 0) {
            fail(CB_INVALID_ARGUMENT, "config and a non-zero size are required");
            return nullptr;
        }
        GlobeViewerConfig c = config->value;
        c.display.width = width;
        c.display.height = height;
        auto v = std::make_unique<cb_viewer>();
        v->window = std::make_shared<OffscreenWindow>(width, height);
        v->viewer = std::make_unique<GlobeViewer>(std::move(c), v->window);
        return v.release();
    } catch (const std::exception& e) {
        fail(CB_ERROR, e.what());
        return nullptr;
    }
}
void cb_viewer_destroy(cb_viewer* viewer) {
    try {
        delete viewer;
    } catch (...) {
    }
}
cb_result cb_viewer_initialize(cb_viewer* v) {
    return guarded([&] {
        CHECK_PTR(v);
        return v->viewer->initialize() ? CB_OK : fail(CB_ERROR, "initialization failed (see the log on stderr)");
    });
}
int cb_viewer_render_frame(cb_viewer* v) {
    try {
        return v && v->viewer->renderFrame() ? 1 : 0;
    } catch (const std::exception& e) {
        fail(CB_ERROR, e.what());
        return 0;
    }
}
int cb_viewer_run(cb_viewer* v) {
    try {
        return v ? v->viewer->run() : 1;
    } catch (const std::exception& e) {
        fail(CB_ERROR, e.what());
        return 1;
    }
}
void cb_viewer_shutdown(cb_viewer* v) {
    try {
        if (v) v->viewer->shutdown();
    } catch (...) {
    }
}
void cb_viewer_request_quit(cb_viewer* v) {
    if (v) v->viewer->requestQuit();
}
int cb_viewer_is_initialized(const cb_viewer* v) { return v && v->viewer->isInitialized() ? 1 : 0; }
int cb_viewer_uses_reversed_depth(const cb_viewer* v) { return v && v->viewer->usesReversedDepth() ? 1 : 0; }
cb_result cb_viewer_set_config(cb_viewer* v, const cb_config* config) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(config);
        return v->viewer->setConfig(config->value) ? CB_OK : fail(CB_ERROR, "the settings could not be applied");
    });
}
cb_result cb_viewer_get_config(const cb_viewer* v, cb_config* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        out->value = v->viewer->config();
        return CB_OK;
    });
}
cb_result cb_viewer_capture_frame(cb_viewer* v, const char* path) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(path);
        if (!v->viewer->isInitialized()) return fail(CB_NOT_INITIALIZED, "the viewer is not initialized");
        v->viewer->captureFrame(path);
        return CB_OK;
    });
}
cb_result cb_viewer_set_scene_mode(cb_viewer* v, int mode, double morph) {
    return guarded([&] {
        CHECK_PTR(v);
        if (mode < 0 || mode > 2) return fail(CB_INVALID_ARGUMENT, "mode must be 0, 1 or 2");
        // The C values (3D, 2D, Columbus) are the SceneMode order.
        return v->viewer->setSceneMode(static_cast<SceneMode>(mode), morph) ? CB_OK : CB_ERROR;
    });
}
int cb_viewer_get_scene_mode(const cb_viewer* v) { return v ? static_cast<int>(v->viewer->sceneMode()) : 0; }

// ---- camera ----
cb_result cb_viewer_get_camera_view(const cb_viewer* v, cb_camera_view* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        const GlobeCamera::View view = v->viewer->cameraView();
        *out = {view.longitudeDeg, view.latitudeDeg, view.targetHeightMeters, view.distanceMeters, view.headingDeg, view.pitchDeg};
        return CB_OK;
    });
}
cb_result cb_viewer_set_camera_view(cb_viewer* v, const cb_camera_view* in) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(in);
        GlobeCamera::View view;
        view.longitudeDeg = in->longitude_deg;
        view.latitudeDeg = in->latitude_deg;
        view.targetHeightMeters = in->target_height_m;
        view.distanceMeters = in->distance_m;
        view.headingDeg = in->heading_deg;
        view.pitchDeg = in->pitch_deg;
        v->viewer->setCameraView(view);
        return CB_OK;
    });
}
cb_result cb_viewer_get_camera_position_ecef(const cb_viewer* v, double out[3]) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        const glm::dvec3 p = v->viewer->camera().getPositionEcef();
        out[0] = p.x;
        out[1] = p.y;
        out[2] = p.z;
        return CB_OK;
    });
}

namespace {
void fillPick(const PickResult& r, cb_pick_result* out) {
    std::memset(out, 0, sizeof(*out));
    out->hit = r.hit;
    out->hit_geometry = r.hitGeometry;
    out->longitude_deg = r.longitudeDeg;
    out->latitude_deg = r.latitudeDeg;
    out->height_m = r.heightMeters;
    out->position_ecef[0] = r.positionEcef.x;
    out->position_ecef[1] = r.positionEcef.y;
    out->position_ecef[2] = r.positionEcef.z;
    copyString(out->entity_id, r.entityId);
    copyString(out->entity_name, r.entityName);
    out->feature_id = r.featureId;
}
} // namespace

cb_result cb_viewer_pick(cb_viewer* v, double x, double y, cb_pick_result* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        fillPick(v->viewer->pick(x, y), out);
        return CB_OK;
    });
}
cb_result cb_viewer_last_pick(const cb_viewer* v, cb_pick_result* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        fillPick(v->viewer->lastPick(), out);
        return CB_OK;
    });
}

// ---- entities ----
cb_result cb_entity_add_marker(cb_viewer* v, const char* id, cb_lonlatheight position, const char* label, cb_color color, int heightMode) {
    return guarded([&] {
        CHECK_PTR(v);
        Entity e;
        e.id = id ? id : "";
        e.name = label ? label : "";
        e.position.value = toLlh(position);
        BillboardGraphics b;
        b.color = toColor(color);
        b.heightMode = toHeightMode(heightMode);
        e.billboard = b;
        if (label && *label) {
            LabelGraphics l;
            l.text = label;
            l.heightMode = toHeightMode(heightMode);
            e.label = l;
        }
        v->viewer->addEntity(std::move(e));
        return CB_OK;
    });
}
cb_result cb_entity_add_polyline(cb_viewer* v, const char* id, const cb_lonlatheight* pos, size_t n, cb_color color, float width, int heightMode) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(pos);
        Entity e;
        e.id = id ? id : "";
        PolylineGraphics p;
        p.positions = toPath(pos, n);
        p.color = toColor(color);
        p.widthPixels = width;
        p.heightMode = toHeightMode(heightMode);
        e.polyline = std::move(p);
        v->viewer->addEntity(std::move(e));
        return CB_OK;
    });
}
cb_result cb_entity_add_polygon(cb_viewer* v, const char* id, const cb_lonlatheight* pos, size_t n, cb_color fill, cb_color outline, int heightMode) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(pos);
        Entity e;
        e.id = id ? id : "";
        PolygonGraphics p;
        p.rings.push_back(toPath(pos, n));
        p.fillColor = toColor(fill);
        p.outlineColor = toColor(outline);
        p.heightMode = toHeightMode(heightMode);
        e.polygon = std::move(p);
        v->viewer->addEntity(std::move(e));
        return CB_OK;
    });
}
cb_result cb_entity_add_model(cb_viewer* v, const char* id, const char* glb, cb_lonlatheight position, float scale, double heading, double pitch, double roll, int heightMode) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(glb);
        Entity e;
        e.id = id ? id : "";
        e.position.value = toLlh(position);
        ModelGraphics m;
        m.uri = glb;
        m.scale = scale;
        m.headingDeg = heading;
        m.pitchDeg = pitch;
        m.rollDeg = roll;
        m.heightMode = toHeightMode(heightMode);
        e.model = std::move(m);
        v->viewer->addEntity(std::move(e));
        return CB_OK;
    });
}
cb_result cb_entity_remove(cb_viewer* v, const char* id) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(id);
        return v->viewer->removeEntity(id) ? CB_OK : CB_NOT_FOUND;
    });
}
cb_result cb_entity_set_visible(cb_viewer* v, const char* id, int visible) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(id);
        return v->viewer->setEntityVisible(id, visible != 0) ? CB_OK : CB_NOT_FOUND;
    });
}
void cb_entity_clear(cb_viewer* v) {
    if (v) v->viewer->clearEntities();
}
cb_result cb_viewer_track_entity(cb_viewer* v, const char* id) {
    return guarded([&] {
        CHECK_PTR(v);
        v->viewer->setTrackedEntity(id ? id : "");
        return CB_OK;
    });
}
int64_t cb_vector_source_add(cb_viewer* v, const char* layer, const char* path, const char* text, int format, int clamp) {
    try {
        if (!v || ((!path || !*path) && (!text || !*text))) {
            fail(CB_INVALID_ARGUMENT, "a viewer and a path or text are required");
            return -1;
        }
        VectorSource s;
        s.format = format == 1 ? VectorFormat::GeoJson : (format == 2 ? VectorFormat::Kml : (format == 3 ? VectorFormat::Czml : VectorFormat::Auto));
        s.path = path ? path : "";
        s.text = text ? text : "";
        s.layerId = layer ? layer : "";
        if (clamp) s.defaults.heightMode = HeightMode::ClampToGround;
        const VectorSourceResult r = v->viewer->addVectorSource(s);
        if (!r.ok()) {
            fail(CB_ERROR, r.errors.front());
            return -1;
        }
        return static_cast<int64_t>(r.entityCount);
    } catch (const std::exception& e) {
        fail(CB_ERROR, e.what());
        return -1;
    }
}
int64_t cb_vector_source_remove(cb_viewer* v, const char* layer) {
    if (!v || !layer) return -1;
    try {
        return static_cast<int64_t>(v->viewer->removeVectorSource(layer));
    } catch (...) {
        return -1;
    }
}

// ---- analysis ----
cb_result cb_measure_distance(cb_lonlatheight a, cb_lonlatheight b, cb_distance* out) {
    return guarded([&] {
        CHECK_PTR(out);
        const DistanceMeasurement m = SpatialAnalysis::measureDistance(toLlh(a), toLlh(b));
        *out = {m.straightMeters, m.horizontalMeters, m.verticalMeters, m.geodesicMeters};
        return CB_OK;
    });
}
double cb_polygon_area_geodesic(const cb_lonlatheight* ring, size_t count) {
    if (!ring) return 0.0;
    try {
        return SpatialAnalysis::polygonAreaGeodesic(toPath(ring, count));
    } catch (...) {
        return 0.0;
    }
}
cb_result cb_measure_polyline_clamped(cb_viewer* v, const cb_lonlatheight* path, size_t n, double maxSeg, double* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(path);
        CHECK_PTR(out);
        *out = v->viewer->analysis().polylineDistanceClamped(toPath(path, n), maxSeg > 0 ? maxSeg : 25.0);
        return CB_OK;
    });
}
cb_result cb_measure_polygon_area_3d(cb_viewer* v, const cb_lonlatheight* ring, size_t n, double* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(ring);
        CHECK_PTR(out);
        SpatialAnalysis& sa = v->viewer->analysis();
        *out = SpatialAnalysis::polygonArea3D({toPath(ring, n)}, [&sa](double lon, double lat) { return sa.surfaceHeight(lon, lat); });
        return CB_OK;
    });
}
cb_result cb_height_above_terrain(cb_viewer* v, cb_lonlatheight position, double* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        const auto h = v->viewer->analysis().heightAboveTerrain(toLlh(position));
        if (!h) return fail(CB_NOT_FOUND, "no surface is loaded there");
        *out = *h;
        return CB_OK;
    });
}
cb_result cb_surface_height(cb_viewer* v, double lon, double lat, double* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        const auto h = v->viewer->analysis().surfaceHeight(lon, lat);
        if (!h) return fail(CB_NOT_FOUND, "no surface is loaded there");
        *out = *h;
        return CB_OK;
    });
}
cb_result cb_line_of_sight(cb_viewer* v, cb_lonlatheight observer, cb_lonlatheight target, const char* id, cb_los_result* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        const LineOfSightResult r = (id && *id) ? v->viewer->addLineOfSight(toLlh(observer), toLlh(target), id)
                                                : v->viewer->analysis().lineOfSight(toLlh(observer), toLlh(target));
        out->visible = r.visible;
        out->total_m = r.totalMeters;
        out->visible_m = r.visibleMeters;
        out->obstruction = fromLlh(r.obstruction);
        return CB_OK;
    });
}

void cb_terrain_analysis_init(cb_terrain_analysis* out) {
    if (!out) return;
    const TerrainAnalysisSettings d;
    *out = {};
    out->size = sizeof(cb_terrain_analysis);
    out->mode = CB_TERRAIN_NONE;
    out->opacity = d.opacity;
    out->contour_index_every = d.contourIndexEvery;
    out->contour_color = {d.contourColor.r, d.contourColor.g, d.contourColor.b, d.contourColor.a};
    out->contour_width_px = d.contourWidthPixels;
}
cb_result cb_viewer_set_terrain_analysis(cb_viewer* v, const cb_terrain_analysis* in) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(in);
        TerrainAnalysisSettings s;
        s.mode = static_cast<TerrainShadingMode>(in->mode);
        for (size_t i = 0; in->ramp && i < in->ramp_count && i < 8; ++i) {
            s.ramp.push_back({in->ramp[i].value, toColor(in->ramp[i].color)});
        }
        s.opacity = in->opacity;
        s.contourIntervalMeters = in->contour_interval_m;
        s.contourIndexEvery = in->contour_index_every;
        s.contourColor = toColor(in->contour_color);
        s.contourWidthPixels = in->contour_width_px;
        return v->viewer->setTerrainAnalysis(s) ? CB_OK : CB_ERROR;
    });
}
void cb_viewshed_init(cb_viewshed* out) {
    if (!out) return;
    const ViewshedSettings d;
    *out = {};
    out->size = sizeof(cb_viewshed);
    out->observer_relative_to_ground = d.observerRelativeToGround;
    out->max_distance_m = d.maxDistanceMeters;
    out->horizontal_fov_deg = d.horizontalFovDeg;
    out->vertical_fov_deg = d.verticalFovDeg;
    out->visible_color = {d.visibleColor.r, d.visibleColor.g, d.visibleColor.b, d.visibleColor.a};
    out->occluded_color = {d.occludedColor.r, d.occludedColor.g, d.occludedColor.b, d.occludedColor.a};
    out->opacity = d.opacity;
    out->resolution = d.resolution;
}
cb_result cb_viewer_set_viewshed(cb_viewer* v, const cb_viewshed* in) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(in);
        ViewshedSettings s;
        s.enabled = in->enabled != 0;
        s.observer = toLlh(in->observer);
        s.observerRelativeToGround = in->observer_relative_to_ground != 0;
        s.maxDistanceMeters = in->max_distance_m;
        s.headingDeg = in->heading_deg;
        s.pitchDeg = in->pitch_deg;
        s.horizontalFovDeg = in->horizontal_fov_deg;
        s.verticalFovDeg = in->vertical_fov_deg;
        s.visibleColor = toColor(in->visible_color);
        s.occludedColor = toColor(in->occluded_color);
        s.opacity = in->opacity;
        s.resolution = in->resolution;
        return v->viewer->setViewshed(s) ? CB_OK : CB_ERROR;
    });
}

cb_result cb_viewer_get_backend_info(const cb_viewer* v, cb_backend_info* out) {
    return guarded([&] {
        CHECK_PTR(v);
        CHECK_PTR(out);
        if (!v->viewer->isInitialized()) return fail(CB_NOT_INITIALIZED, "the viewer is not initialized");
        const BackendReport r = v->viewer->backendReport();
        std::memset(out, 0, sizeof(*out));
        copyString(out->renderer, r.rendererName);
        out->homogeneous_depth = r.homogeneousDepth;
        out->origin_bottom_left = r.originBottomLeft;
        out->max_texture_samplers = r.maxTextureSamplers;
        out->max_texture_size = r.maxTextureSize;
        out->headless = v->viewer->isHeadless();
        out->supported = r.supported;
        return CB_OK;
    });
}

} // extern "C"
