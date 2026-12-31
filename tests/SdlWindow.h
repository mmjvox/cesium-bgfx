// SDL3 implementation of cesium_bgfx::Window, used by the tests and the demo
// viewer. The library itself does not depend on SDL (or any windowing library).
#pragma once

#include <cesium_bgfx/InputController.h>
#include <cesium_bgfx/Window.h>

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>

class SdlWindow final : public cesium_bgfx::Window {
public:
    // Creates the window described by `display`. Returns null on failure.
    static std::shared_ptr<SdlWindow> create(const cesium_bgfx::DisplaySettings& display) {
        // Touches go to the input controller as fingers, not as mouse events.
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
            return nullptr;
        }
        // bgfx creates its own graphics context, so no OpenGL / Vulkan flag.
        SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
        if (display.resizable) {
            flags |= SDL_WINDOW_RESIZABLE;
        }
        const int width  = display.width != 0 ? static_cast<int>(display.width) : 1920;
        const int height = display.height != 0 ? static_cast<int>(display.height) : 1080;
        SDL_Window* window = SDL_CreateWindow(display.title.c_str(), width, height, flags);
        if (!window) {
            std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return nullptr;
        }
        auto result = std::shared_ptr<SdlWindow>(new SdlWindow(window, display));
        if (display.fullscreen) {
            result->enterFullscreen(display);
        }
        return result;
    }

    // Called for every SDL event before the window handles it; returning true consumes the event.
    // Lets an application own a second window (the viewer's control panel) on the same event queue.
    using EventHook = std::function<bool(const SDL_Event&)>;
    void setEventHook(EventHook hook) { _eventHook = std::move(hook); }
    SDL_WindowID windowId() const { return SDL_GetWindowID(_window); }

    ~SdlWindow() override {
        SDL_DestroyWindow(_window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }

    cesium_bgfx::NativeWindowHandle nativeHandle() const override {
        cesium_bgfx::NativeWindowHandle handle;
        const SDL_PropertiesID props = SDL_GetWindowProperties(_window);
#if defined(SDL_PLATFORM_WIN32)
        handle.window = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(SDL_PLATFORM_MACOS)
        handle.window = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
#elif defined(SDL_PLATFORM_ANDROID)
        handle.window = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
#else
        const char* driver = SDL_GetCurrentVideoDriver();
        if (driver && SDL_strcmp(driver, "wayland") == 0) {
            handle.kind    = cesium_bgfx::NativeWindowHandle::Kind::Wayland;
            handle.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
            handle.window  = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        } else {
            handle.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
            handle.window  = reinterpret_cast<void*>(
                static_cast<uintptr_t>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0)));
        }
#endif
        return handle;
    }

    cesium_bgfx::WindowSize size() const override {
        int w = 0, h = 0, pw = 0, ph = 0;
        SDL_GetWindowSize(_window, &w, &h);
        SDL_GetWindowSizeInPixels(_window, &pw, &ph);
        return {static_cast<uint32_t>(w), static_cast<uint32_t>(h), static_cast<uint32_t>(pw),
                static_cast<uint32_t>(ph)};
    }

    double refreshRate() const override {
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(_window));
        return mode ? static_cast<double>(mode->refresh_rate) : 0.0;
    }

    bool pumpEvents(cesium_bgfx::InputController& input) override {
        if (!_cursorKnown) {
            float x = 0.0F, y = 0.0F;
            SDL_GetMouseState(&x, &y);
            input.onCursorPos(x, y);
            _cursorKnown = true;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (_eventHook && _eventHook(event)) {
                continue;
            }
            switch (event.type) {
                case SDL_EVENT_QUIT:
                    _open = false;
                    break;
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    if (event.window.windowID == SDL_GetWindowID(_window)) {
                        _open = false;
                    }
                    break;
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    input.onFocusLost();
                    break;
                case SDL_EVENT_KEY_DOWN:
                case SDL_EVENT_KEY_UP:
                    if (!event.key.repeat) {
                        input.onKey(mapKey(event.key.key), event.key.down);
                    }
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                    if (event.motion.which != SDL_TOUCH_MOUSEID) {
                        input.onCursorPos(event.motion.x, event.motion.y);
                    }
                    break;
                case SDL_EVENT_FINGER_DOWN:
                case SDL_EVENT_FINGER_MOTION:
                case SDL_EVENT_FINGER_UP:
                case SDL_EVENT_FINGER_CANCELED: {
                    // Finger positions are normalized to the window.
                    const cesium_bgfx::WindowSize extent = size();
                    const double fx = static_cast<double>(event.tfinger.x) * extent.width;
                    const double fy = static_cast<double>(event.tfinger.y) * extent.height;
                    const auto id   = static_cast<int64_t>(event.tfinger.fingerID);
                    if (event.type == SDL_EVENT_FINGER_DOWN) {
                        input.onFingerDown(id, fx, fy);
                    } else if (event.type == SDL_EVENT_FINGER_MOTION) {
                        input.onFingerMove(id, fx, fy);
                    } else {
                        input.onFingerUp(id);
                    }
                    break;
                }
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP: {
                    if (event.button.which == SDL_TOUCH_MOUSEID) {
                        break;
                    }
                    input.onCursorPos(event.button.x, event.button.y);
                    cesium_bgfx::MouseButton button;
                    if (event.button.button == SDL_BUTTON_LEFT) {
                        button = cesium_bgfx::MouseButton::Left;
                    } else if (event.button.button == SDL_BUTTON_RIGHT) {
                        button = cesium_bgfx::MouseButton::Right;
                    } else if (event.button.button == SDL_BUTTON_MIDDLE) {
                        button = cesium_bgfx::MouseButton::Middle;
                    } else {
                        break;
                    }
                    input.onMouseButton(button, event.button.down, modifiers());
                    break;
                }
                case SDL_EVENT_MOUSE_WHEEL:
                    input.onScroll(static_cast<double>(event.wheel.y));
                    break;
                default:
                    break;
            }
        }
        return _open;
    }

    void applyDisplay(const cesium_bgfx::DisplaySettings& previous,
                      const cesium_bgfx::DisplaySettings& next) override {
        if (next.title != previous.title) {
            SDL_SetWindowTitle(_window, next.title.c_str());
        }
        if (next.resizable != previous.resizable) {
            SDL_SetWindowResizable(_window, next.resizable);
        }
        const bool sizeChanged = next.width != previous.width || next.height != previous.height;
        const bool modeChanged = next.fullscreen != previous.fullscreen ||
                                 (next.fullscreen && (next.monitorIndex != previous.monitorIndex || sizeChanged)) ||
                                 (!next.fullscreen && sizeChanged);
        if (!modeChanged) {
            return;
        }
        if (next.fullscreen) {
            enterFullscreen(next);
        } else {
            SDL_SetWindowFullscreen(_window, false);
            SDL_SyncWindow(_window);
            SDL_SetWindowSize(_window, next.width != 0 ? static_cast<int>(next.width) : 1920,
                              next.height != 0 ? static_cast<int>(next.height) : 1080);
            SDL_SyncWindow(_window);
        }
    }

private:
    SdlWindow(SDL_Window* window, const cesium_bgfx::DisplaySettings&) : _window(window) {}

    static uint8_t modifiers() {
        const SDL_Keymod state = SDL_GetModState();
        uint8_t mods           = cesium_bgfx::Mod::None;
        if (state & SDL_KMOD_SHIFT) {
            mods |= cesium_bgfx::Mod::Shift;
        }
        if (state & SDL_KMOD_CTRL) {
            mods |= cesium_bgfx::Mod::Ctrl;
        }
        if (state & SDL_KMOD_ALT) {
            mods |= cesium_bgfx::Mod::Alt;
        }
        return mods;
    }

    // Width / height 0 = the monitor's current video mode.
    void enterFullscreen(const cesium_bgfx::DisplaySettings& display) {
        int count                = 0;
        SDL_DisplayID* displays  = SDL_GetDisplays(&count);
        SDL_DisplayID target     = SDL_GetPrimaryDisplay();
        if (display.monitorIndex >= 0) {
            if (displays && display.monitorIndex < count) {
                target = displays[display.monitorIndex];
            } else {
                std::fprintf(stderr, "Monitor %d not found; using the primary monitor.\n", display.monitorIndex);
            }
        }
        SDL_free(displays);

        SDL_SetWindowFullscreen(_window, false);
        SDL_SyncWindow(_window);
        SDL_SetWindowPosition(_window, SDL_WINDOWPOS_CENTERED_DISPLAY(target), SDL_WINDOWPOS_CENTERED_DISPLAY(target));
        if (display.width == 0 || display.height == 0) {
            SDL_SetWindowFullscreenMode(_window, nullptr); // borderless at the desktop resolution
        } else {
            SDL_DisplayMode mode;
            if (SDL_GetClosestFullscreenDisplayMode(target, static_cast<int>(display.width),
                                                    static_cast<int>(display.height), 0.0F, true, &mode)) {
                SDL_SetWindowFullscreenMode(_window, &mode);
            }
        }
        SDL_SetWindowFullscreen(_window, true);
        SDL_SyncWindow(_window);
    }

    static cesium_bgfx::Key mapKey(SDL_Keycode code) {
        using cesium_bgfx::Key;
        if (code >= SDLK_A && code <= SDLK_Z) {
            return static_cast<Key>(static_cast<int>(Key::A) + static_cast<int>(code - SDLK_A));
        }
        if (code >= SDLK_0 && code <= SDLK_9) {
            return static_cast<Key>(static_cast<int>(Key::Num0) + static_cast<int>(code - SDLK_0));
        }
        if (code >= SDLK_F1 && code <= SDLK_F12) {
            return static_cast<Key>(static_cast<int>(Key::F1) + static_cast<int>(code - SDLK_F1));
        }
        switch (code) {
            case SDLK_SPACE: return Key::Space;
            case SDLK_APOSTROPHE: return Key::Apostrophe;
            case SDLK_COMMA: return Key::Comma;
            case SDLK_MINUS: return Key::Minus;
            case SDLK_PERIOD: return Key::Period;
            case SDLK_SLASH: return Key::Slash;
            case SDLK_SEMICOLON: return Key::Semicolon;
            case SDLK_EQUALS: return Key::Equal;
            case SDLK_LEFTBRACKET: return Key::LeftBracket;
            case SDLK_BACKSLASH: return Key::Backslash;
            case SDLK_RIGHTBRACKET: return Key::RightBracket;
            case SDLK_GRAVE: return Key::GraveAccent;
            case SDLK_ESCAPE: return Key::Escape;
            case SDLK_RETURN: return Key::Enter;
            case SDLK_TAB: return Key::Tab;
            case SDLK_BACKSPACE: return Key::Backspace;
            case SDLK_INSERT: return Key::Insert;
            case SDLK_DELETE: return Key::Delete;
            case SDLK_RIGHT: return Key::Right;
            case SDLK_LEFT: return Key::Left;
            case SDLK_DOWN: return Key::Down;
            case SDLK_UP: return Key::Up;
            case SDLK_PAGEUP: return Key::PageUp;
            case SDLK_PAGEDOWN: return Key::PageDown;
            case SDLK_HOME: return Key::Home;
            case SDLK_END: return Key::End;
            case SDLK_LSHIFT: return Key::LeftShift;
            case SDLK_LCTRL: return Key::LeftControl;
            case SDLK_LALT: return Key::LeftAlt;
            case SDLK_RSHIFT: return Key::RightShift;
            case SDLK_RCTRL: return Key::RightControl;
            case SDLK_RALT: return Key::RightAlt;
            default: return Key::Unknown;
        }
    }

    SDL_Window* _window = nullptr;
    bool _open          = true;
    bool _cursorKnown   = false;
    EventHook _eventHook;
};
