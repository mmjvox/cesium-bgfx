#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

#include <cstdint>
#include <string>

namespace cesium_bgfx {

struct SystemInfo {
    uint32_t cpuThreads = 1;
    uint64_t totalRamBytes = 0;     // 0 = unknown
    uint64_t availableRamBytes = 0; // 0 = unknown
};

struct GpuInfo {
    uint16_t vendorId = 0;
    uint16_t deviceId = 0;
    std::string vendorName = "unknown";
    uint32_t maxTextureSize = 0;
    // CPU rasterizer (llvmpipe, SwiftShader, WARP): very slow for this workload.
    bool isSoftware = false;
};

// What the heuristics recommend for a machine.
struct HardwareRecommendation {
    QualityPreset preset = QualityPreset::High; // never Auto or Ultra
    uint32_t maximumSimultaneousTileLoads = 32;
    int64_t maximumCachedBytes = 1024LL * 1024 * 1024;
};

class CESIUM_BGFX_API HardwareProbe {
public:
    // CPU and RAM. Works before any window or GPU exists.
    static SystemInfo querySystem();

    // GPU, from bgfx. Call after bgfx::init.
    static GpuInfo queryGpu();

    // Pure heuristic (no hardware access), so it can be unit tested.
    // `framebufferPixels` is the window's width x height in pixels.
    //
    // bgfx exposes no VRAM size or integrated/discrete flag, so the GPU tier
    // comes from the PCI vendor/device id. It is a starting point: the
    // adaptive controller corrects a wrong guess at run time.
    static HardwareRecommendation recommend(
        const SystemInfo& system,
        const GpuInfo& gpu,
        uint64_t framebufferPixels);
};

} // namespace cesium_bgfx
