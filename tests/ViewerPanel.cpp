#include "ViewerPanel.h"

#include <cesium_bgfx/GlobeViewer.h>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <vector>

namespace {

constexpr int64_t kGoogleTilesAssetId = 2275207;

// Where "Remember token" keeps the token: a file only the user can read.
std::filesystem::path tokenFile() {
    std::filesystem::path base;
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        base = xdg;
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        base = std::filesystem::path(home) / ".config";
    } else if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        base = appdata;
    } else {
        return {};
    }
    return base / "cesium-bgfx" / "viewer-token.txt";
}

std::string loadSavedToken() {
    const std::filesystem::path path = tokenFile();
    std::string token;
    if (!path.empty()) {
        if (std::ifstream in(path); in) {
            std::getline(in, token);
        }
    }
    return token;
}

bool saveToken(const std::string& token) {
    const std::filesystem::path path = tokenFile();
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    {
        std::ofstream out(path, std::ios::trunc);
        if (!out) {
            return false;
        }
        out << token << '\n';
    }
    std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace, ec);
    return true;
}

void forgetToken() {
    const std::filesystem::path path = tokenFile();
    if (!path.empty()) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
}


// The rest of the panel state (everything but the token) is a small key=value file next to the token file.
std::filesystem::path settingsFile() {
    std::filesystem::path token = tokenFile();
    return token.empty() ? token : token.parent_path() / "viewer-panel.conf";
}

std::map<std::string, std::string> loadSettings() {
    std::map<std::string, std::string> values;
    const std::filesystem::path path = settingsFile();
    if (path.empty()) {
        return values;
    }
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq != std::string::npos) {
            values[line.substr(0, eq)] = line.substr(eq + 1);
        }
    }
    return values;
}

void storeSettings(const std::map<std::string, std::string>& values) {
    const std::filesystem::path path = settingsFile();
    if (path.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    for (const auto& [key, value] : values) {
        out << key << '=' << value << '\n';
    }
}

int toInt(const std::map<std::string, std::string>& m, const char* key, int fallback) {
    const auto it = m.find(key);
    return it == m.end() ? fallback : std::atoi(it->second.c_str());
}
double toDouble(const std::map<std::string, std::string>& m, const char* key, double fallback) {
    const auto it = m.find(key);
    return it == m.end() ? fallback : std::atof(it->second.c_str());
}

SDL_WindowID windowOf(const SDL_Event& e) {
    switch (e.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            return e.key.windowID;
        case SDL_EVENT_TEXT_INPUT:
            return e.text.windowID;
        case SDL_EVENT_TEXT_EDITING:
            return e.edit.windowID;
        case SDL_EVENT_MOUSE_MOTION:
            return e.motion.windowID;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            return e.button.windowID;
        case SDL_EVENT_MOUSE_WHEEL:
            return e.wheel.windowID;
        default:
            if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) {
                return e.window.windowID;
            }
            return 0;
    }
}

} // namespace

struct ViewerPanel::Impl {
    cesium_bgfx::GlobeViewer& viewer;
    SDL_WindowID mainWindowId;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    ImGuiContext* imgui = nullptr;
    bool visible = true;
    Uint64 lastDraw = 0;

    // Fields.
    char token[2048] = {};
    char asset[32] = {};
    bool showToken = false;
    bool remember = true; // the token is kept by default; untick to keep it out of the config folder
    bool hud = true;
    int quality = -1; // index into kQualities; -1 = as started
    int sceneMode = 0;
    float lon = -122.4194F;
    float lat = 37.7749F;
    float rangeKm = 5.0F;
    std::string status;
    std::string savedState;
    std::vector<SDL_Keycode> pendingKeyUps;

    explicit Impl(cesium_bgfx::GlobeViewer& v, SDL_WindowID mainId) : viewer(v), mainWindowId(mainId) {}

    void sendKey(SDL_Keycode key, bool down) {
        SDL_Event e{};
        e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.windowID = mainWindowId;
        e.key.key = key;
        e.key.down = down;
        e.key.repeat = false;
        SDL_PushEvent(&e);
    }
    void tapKey(SDL_Keycode key) {
        sendKey(key, true);
        pendingKeyUps.push_back(key); // released next frame, so the viewer sees a press
    }

    // Width of one of `columns` equal cells filling the window, independent of where on the line we are.
    static float cell(int columns) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float full = ImGui::GetWindowWidth() - 2.0F * style.WindowPadding.x;
        return (full - style.ItemSpacing.x * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    }
    // A button that sends `key` once.
    void keyButton(const char* label, SDL_Keycode key, int columns, bool first) {
        if (!first) {
            ImGui::SameLine();
        }
        if (ImGui::Button(label, ImVec2(cell(columns), 0))) {
            tapKey(key);
        }
    }
    // A button that holds `key` down while the mouse is pressed on it.
    void holdButton(const char* label, SDL_Keycode key, int columns, bool first) {
        if (!first) {
            ImGui::SameLine();
        }
        ImGui::Button(label, ImVec2(cell(columns), 0));
        if (ImGui::IsItemActivated()) {
            sendKey(key, true);
        }
        if (ImGui::IsItemDeactivated()) {
            sendKey(key, false);
        }
    }

    void saveState() {
        std::map<std::string, std::string> v;
        v["quality"] = std::to_string(quality);
        v["sceneMode"] = std::to_string(sceneMode);
        v["hud"] = hud ? "1" : "0";
        v["lon"] = std::to_string(lon);
        v["lat"] = std::to_string(lat);
        v["rangeKm"] = std::to_string(rangeKm);
        v["asset"] = asset;
        v["showToken"] = showToken ? "1" : "0";
        v["remember"] = remember ? "1" : "0";
        storeSettings(v);
    }

    void load() {
        std::string t = token;
        while (!t.empty() && (t.back() == ' ' || t.back() == '\n' || t.back() == '\r' || t.back() == '\t')) {
            t.pop_back();
        }
        size_t start = 0;
        while (start < t.size() && (t[start] == ' ' || t[start] == '\t')) {
            ++start;
        }
        t = t.substr(start);
        if (t.empty()) {
            status = "Paste a Cesium ion access token first.";
            return;
        }
        int64_t id = std::strtoll(asset, nullptr, 10);
        if (id <= 0) {
            id = kGoogleTilesAssetId;
        }
        cesium_bgfx::DataSourceSettings source = viewer.config().source;
        source.tilesetUrl.clear();
        source.ionAccessToken = t;
        source.ionAssetId = id;
        viewer.setSource(source);
        if (remember) {
            status = saveToken(t) ? "Loading... (token saved for next time)" : "Loading... (could not save the token)";
        } else {
            status = "Loading...";
        }
    }

    void draw() {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(vp->Size);
        ImGui::Begin("controls", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

        ImGui::TextUnformatted("Cesium bgfx");
        if (!status.empty()) {
            ImGui::TextColored(ImVec4(1.0F, 0.84F, 0.47F, 1.0F), "%s", status.c_str());
        }

        ImGui::SeparatorText("Cesium ion access token");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##token", "Paste your token here", token, sizeof(token),
                                 showToken ? 0 : ImGuiInputTextFlags_Password);
        const float w3 = cell(3);
        if (ImGui::Button("Paste", ImVec2(w3, 0))) {
            if (const char* clip = ImGui::GetClipboardText()) {
                std::string t(clip);
                while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) {
                    t.pop_back();
                }
                std::snprintf(token, sizeof(token), "%s", t.c_str());
                status = "Pasted. Click Load.";
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove token", ImVec2(w3, 0))) {
            token[0] = '\0';
            forgetToken();
            cesium_bgfx::DataSourceSettings source = viewer.config().source;
            source.ionAccessToken.clear();
            viewer.setSource(source);
            status = "Token removed.";
        }
        ImGui::SameLine();
        if (ImGui::Button("Load", ImVec2(w3, 0))) {
            load();
        }
        ImGui::Checkbox("Show token", &showToken);
        ImGui::SameLine();
        if (ImGui::Checkbox("Remember token", &remember) && !remember) {
            forgetToken();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Stores the token in a file only you can read (~/.config/cesium-bgfx).");
        }

        ImGui::TextWrapped("Cesium ion asset ID (empty = Google Photorealistic 3D Tiles)");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##asset", "2275207", asset, sizeof(asset), ImGuiInputTextFlags_CharsDecimal);

        ImGui::SeparatorText("Quality");
        static const char* const kNames[] = {"Auto", "Low", "Medium", "High", "Ultra"};
        static const cesium_bgfx::QualityPreset kPresets[] = {
            cesium_bgfx::QualityPreset::Auto, cesium_bgfx::QualityPreset::Low, cesium_bgfx::QualityPreset::Medium,
            cesium_bgfx::QualityPreset::High, cesium_bgfx::QualityPreset::Ultra};
        for (int i = 0; i < 5; ++i) {
            if (i > 0) {
                ImGui::SameLine();
            }
            const bool selected = quality == i;
            if (selected) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            }
            if (ImGui::Button(kNames[i], ImVec2(cell(5), 0))) {
                quality = i;
                viewer.setQualityPreset(kPresets[i]);
                status = std::string("Quality: ") + kNames[i];
            }
            if (selected) {
                ImGui::PopStyleColor();
            }
        }

        ImGui::SeparatorText("Display");
        if (ImGui::Checkbox("Show HUD (statistics and help text)", &hud)) {
            cesium_bgfx::DisplaySettings display = viewer.config().display;
            display.hud = hud;
            viewer.setDisplay(display);
        }

        ImGui::SeparatorText("Camera");
        keyButton("Home", SDLK_R, 4, true);
        holdButton("Zoom +", SDLK_E, 4, false);
        holdButton("Zoom -", SDLK_Q, 4, false);
        keyButton("Track", SDLK_T, 4, false);

        ImGui::SeparatorText("Scene");
        static const cesium_bgfx::SceneMode kModes[] = {cesium_bgfx::SceneMode::Scene3D, cesium_bgfx::SceneMode::Scene2D,
                                                         cesium_bgfx::SceneMode::ColumbusView};
        static const char* const kModeNames[] = {"3D", "2D", "Columbus"};
        for (int i = 0; i < 3; ++i) {
            if (i > 0) {
                ImGui::SameLine();
            }
            if (ImGui::Button(kModeNames[i], ImVec2(cell(3), 0))) {
                sceneMode = i;
                viewer.setSceneMode(kModes[i]);
            }
        }

        ImGui::SeparatorText("Go to");
        ImGui::SetNextItemWidth(cell(3));
        ImGui::InputFloat("##lon", &lon, 0.0F, 0.0F, "lon %.4f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(cell(3));
        ImGui::InputFloat("##lat", &lat, 0.0F, 0.0F, "lat %.4f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(cell(3));
        ImGui::InputFloat("##range", &rangeKm, 0.0F, 0.0F, "%.1f km");
        if (ImGui::Button("Go", ImVec2(-1, 0))) {
            cesium_bgfx::GlobeCamera::View view = viewer.cameraView();
            view.longitudeDeg = lon;
            view.latitudeDeg = std::clamp(static_cast<double>(lat), -89.0, 89.0);
            view.targetHeightMeters = 0.0;
            view.distanceMeters = std::max(50.0, static_cast<double>(rangeKm) * 1000.0);
            viewer.setCameraView(view);
        }

        ImGui::SeparatorText("Sun");
        holdButton("< Azimuth", SDLK_LEFTBRACKET, 4, true);
        holdButton("Azimuth >", SDLK_RIGHTBRACKET, 4, false);
        holdButton("Elev -", SDLK_MINUS, 4, false);
        holdButton("Elev +", SDLK_EQUALS, 4, false);

        ImGui::SeparatorText("Clock");
        keyButton("Play/Pause", SDLK_SPACE, 4, true);
        keyButton("Slower", SDLK_COMMA, 4, false);
        keyButton("Faster", SDLK_PERIOD, 4, false);
        keyButton("Reverse", SDLK_BACKSLASH, 4, false);

        ImGui::Spacing();
        ImGui::TextDisabled("F10 in the viewer window shows or hides this panel.");
        ImGui::End();

        // Remember the panel as it is now (only rewritten when something changed).
        const std::string now = std::to_string(quality) + "|" + std::to_string(sceneMode) + "|" + (hud ? "1" : "0") +
                                "|" + std::to_string(lon) + "|" + std::to_string(lat) + "|" + std::to_string(rangeKm) +
                                "|" + asset + "|" + (showToken ? "1" : "0") + (remember ? "r" : "-");
        if (now != savedState) {
            savedState = now;
            saveState();
        }
    }
};

void ViewerPanel::applySavedSettings(cesium_bgfx::GlobeViewerConfig& config) {
    const auto v = loadSettings();
    if (v.empty()) {
        return;
    }
    static const cesium_bgfx::QualityPreset kPresets[] = {
        cesium_bgfx::QualityPreset::Auto, cesium_bgfx::QualityPreset::Low, cesium_bgfx::QualityPreset::Medium,
        cesium_bgfx::QualityPreset::High, cesium_bgfx::QualityPreset::Ultra};
    static const cesium_bgfx::SceneMode kModes[] = {cesium_bgfx::SceneMode::Scene3D, cesium_bgfx::SceneMode::Scene2D,
                                                     cesium_bgfx::SceneMode::ColumbusView};
    const int quality = toInt(v, "quality", -1);
    if (quality >= 0 && quality < 5) {
        config.applyQualityPreset(kPresets[quality]);
    }
    const int mode = toInt(v, "sceneMode", 0);
    if (mode >= 0 && mode < 3) {
        config.scene.mode = kModes[mode];
    }
    config.display.hud = toInt(v, "hud", 1) != 0;

    // The saved token and asset load straight away, so the globe comes back without pressing Load.
    if (config.source.ionAccessToken.empty() && config.source.tilesetUrl.empty() && toInt(v, "remember", 1) != 0) {
        config.source.ionAccessToken = loadSavedToken();
        if (const int64_t id = toInt(v, "asset", 0); id > 0) {
            config.source.ionAssetId = id;
        }
    }
}

ViewerPanel::ViewerPanel(std::unique_ptr<Impl> impl) : _impl(std::move(impl)) {}

ViewerPanel::~ViewerPanel() {
    Impl& s = *_impl;
    if (s.imgui) {
        ImGui::SetCurrentContext(s.imgui);
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext(s.imgui);
    }
    if (s.renderer) {
        SDL_DestroyRenderer(s.renderer);
    }
    if (s.window) {
        SDL_DestroyWindow(s.window);
    }
}

std::unique_ptr<ViewerPanel> ViewerPanel::create(cesium_bgfx::GlobeViewer& viewer, SDL_WindowID mainWindowId,
                                                 const std::string& token, int64_t assetId) {
    auto impl = std::make_unique<Impl>(viewer, mainWindowId);
    Impl& s = *impl;
    s.window = SDL_CreateWindow("Cesium bgfx controls", 400, 800, SDL_WINDOW_RESIZABLE);
    if (!s.window) {
        std::fprintf(stderr, "Control panel: SDL_CreateWindow failed: %s\n", SDL_GetError());
        return nullptr;
    }
    // The software renderer: no GL / Vulkan context, so it cannot disturb the viewer's.
    s.renderer = SDL_CreateRenderer(s.window, "software");
    if (!s.renderer) {
        std::fprintf(stderr, "Control panel: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return nullptr;
    }
    IMGUI_CHECKVERSION();
    s.imgui = ImGui::CreateContext();
    ImGui::SetCurrentContext(s.imgui);
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForSDLRenderer(s.window, s.renderer);
    ImGui_ImplSDLRenderer3_Init(s.renderer);

    std::string initial = token;
    if (initial.empty()) {
        initial = loadSavedToken();
    }
    std::snprintf(s.token, sizeof(s.token), "%s", initial.c_str());
    if (assetId > 0 && assetId != kGoogleTilesAssetId) {
        std::snprintf(s.asset, sizeof(s.asset), "%lld", static_cast<long long>(assetId));
    }
    s.hud = viewer.config().display.hud;
    {
        const auto v = loadSettings();
        s.quality = toInt(v, "quality", -1);
        s.sceneMode = toInt(v, "sceneMode", 0);
        s.lon = static_cast<float>(toDouble(v, "lon", s.lon));
        s.lat = static_cast<float>(toDouble(v, "lat", s.lat));
        s.rangeKm = static_cast<float>(toDouble(v, "rangeKm", s.rangeKm));
        s.showToken = toInt(v, "showToken", 0) != 0;
        s.remember = toInt(v, "remember", 1) != 0;
        if (s.asset[0] == '\0') {
            if (const auto it = v.find("asset"); it != v.end()) {
                std::snprintf(s.asset, sizeof(s.asset), "%s", it->second.c_str());
            }
        }
    }
    s.status = initial.empty() ? "Paste your Cesium ion token and click Load." : "Token ready. Click Load to (re)load.";
    return std::unique_ptr<ViewerPanel>(new ViewerPanel(std::move(impl)));
}

bool ViewerPanel::handleEvent(const SDL_Event& event) {
    Impl& s = *_impl;
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == s.mainWindowId && event.key.key == SDLK_F10 &&
        !event.key.repeat) {
        s.visible = !s.visible;
        if (s.visible) {
            SDL_ShowWindow(s.window);
            SDL_RaiseWindow(s.window);
        } else {
            SDL_HideWindow(s.window);
        }
        return false;
    }
    if (windowOf(event) != SDL_GetWindowID(s.window)) {
        return false;
    }
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        s.visible = false;
        SDL_HideWindow(s.window);
        return true;
    }
    ImGui::SetCurrentContext(s.imgui);
    ImGui_ImplSDL3_ProcessEvent(&event);
    return true;
}

void ViewerPanel::frame() {
    Impl& s = *_impl;
    for (SDL_Keycode key : s.pendingKeyUps) {
        s.sendKey(key, false);
    }
    s.pendingKeyUps.clear();
    if (!s.visible) {
        return;
    }
    const Uint64 now = SDL_GetTicks();
    if (now - s.lastDraw < 33) { // about 30 Hz is plenty for a control window
        return;
    }
    s.lastDraw = now;

    ImGui::SetCurrentContext(s.imgui);
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    s.draw();
    ImGui::Render();
    SDL_SetRenderDrawColor(s.renderer, 24, 28, 36, 255);
    SDL_RenderClear(s.renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), s.renderer);
    SDL_RenderPresent(s.renderer);
}

bool ViewerPanel::saveImage(const std::string& bmpPath) {
    Impl& s = *_impl;
    // Two frames: the first lets ImGui size its window, the second is what is saved.
    for (int i = 0; i < 2; ++i) {
        ImGui::SetCurrentContext(s.imgui);
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        s.draw();
        ImGui::Render();
        SDL_SetRenderDrawColor(s.renderer, 24, 28, 36, 255);
        SDL_RenderClear(s.renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), s.renderer);
        if (i == 1) {
            SDL_Surface* surface = SDL_RenderReadPixels(s.renderer, nullptr);
            if (!surface) {
                return false;
            }
            const bool ok = SDL_SaveBMP(surface, bmpPath.c_str());
            SDL_DestroySurface(surface);
            return ok;
        }
        SDL_RenderPresent(s.renderer);
    }
    return false;
}
