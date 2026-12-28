#pragma once

// Symbol export/import macro for cesium-bgfx. Defines CESIUM_BGFX_API.
// CESIUM_BGFX_STATIC_DEFINE is set automatically for static builds.
#if defined(CESIUM_BGFX_STATIC_DEFINE)
#define CESIUM_BGFX_API
#elif defined(_WIN32) || defined(__CYGWIN__)
#if defined(cesium_bgfx_EXPORTS)
#define CESIUM_BGFX_API __declspec(dllexport)
#else
#define CESIUM_BGFX_API __declspec(dllimport)
#endif
#else
#define CESIUM_BGFX_API __attribute__((visibility("default")))
#endif
