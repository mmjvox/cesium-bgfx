#include <cesium_bgfx/HardwareProbe.h>

#include <bgfx/bgfx.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

namespace cesium_bgfx {

namespace {

constexpr int64_t kMiB = 1024LL * 1024;

// Mesa's software Vulkan driver reports 0x10005, which bgfx stores truncated.
constexpr uint16_t kMesaTruncatedId = 0x0005;

bool isSoftwareVendor(uint16_t vendor, uint16_t device) {
    return vendor == BGFX_PCI_ID_SOFTWARE_RASTERIZER || vendor == kMesaTruncatedId ||
           vendor == BGFX_PCI_ID_GOOGLE || // SwiftShader
           (vendor == BGFX_PCI_ID_MICROSOFT && device == 0x008c); // WARP
}

// Intel Arc (discrete) device ids start with 0x56 (Alchemist) or 0xE2 (Battlemage).
bool isIntelDiscrete(uint16_t device) {
    const uint16_t high = static_cast<uint16_t>(device >> 8);
    return high == 0x56 || high == 0xE2;
}

const char* vendorName(uint16_t vendor) {
    switch (vendor) {
        case BGFX_PCI_ID_NVIDIA: return "NVIDIA";
        case BGFX_PCI_ID_AMD: return "AMD";
        case BGFX_PCI_ID_INTEL: return "Intel";
        case BGFX_PCI_ID_APPLE: return "Apple";
        case BGFX_PCI_ID_ARM: return "ARM";
        case BGFX_PCI_ID_QUALCOMM: return "Qualcomm";
        case BGFX_PCI_ID_IMAGINATION: return "Imagination";
        default: return "unknown";
    }
}

} // namespace

SystemInfo HardwareProbe::querySystem() {
    SystemInfo info;
    info.cpuThreads = std::max(1u, std::thread::hardware_concurrency());

#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) {
        info.totalRamBytes = status.ullTotalPhys;
        info.availableRamBytes = status.ullAvailPhys;
    }
#elif defined(__APPLE__)
    uint64_t memsize = 0;
    size_t size = sizeof(memsize);
    if (sysctlbyname("hw.memsize", &memsize, &size, nullptr, 0) == 0) {
        info.totalRamBytes = memsize;
        info.availableRamBytes = memsize / 2; // no cheap "available" figure
    }
#else
    if (std::FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f)) {
            unsigned long long kb = 0;
            if (std::sscanf(line, "MemTotal: %llu kB", &kb) == 1) {
                info.totalRamBytes = kb * 1024ULL;
            } else if (std::sscanf(line, "MemAvailable: %llu kB", &kb) == 1) {
                info.availableRamBytes = kb * 1024ULL;
            }
        }
        std::fclose(f);
    }
#endif
    return info;
}

GpuInfo HardwareProbe::queryGpu() {
    GpuInfo info;
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!caps) {
        return info;
    }
    info.vendorId = caps->vendorId;
    info.deviceId = caps->deviceId;
    info.vendorName = vendorName(caps->vendorId);
    info.maxTextureSize = caps->limits.maxTextureSize;
    info.isSoftware = isSoftwareVendor(caps->vendorId, caps->deviceId);
    if (info.isSoftware) {
        info.vendorName = "software rasterizer";
    }
    return info;
}

HardwareRecommendation HardwareProbe::recommend(
    const SystemInfo& system,
    const GpuInfo& gpu,
    uint64_t framebufferPixels) {
    HardwareRecommendation rec;

    // --- GPU tier ---
    int tier; // 0 = Low, 1 = Medium, 2 = High
    if (gpu.isSoftware) {
        tier = 0;
    } else if (gpu.vendorId == BGFX_PCI_ID_INTEL && !isIntelDiscrete(gpu.deviceId)) {
        tier = 1; // integrated graphics
    } else if (
        gpu.vendorId == BGFX_PCI_ID_ARM || gpu.vendorId == BGFX_PCI_ID_QUALCOMM ||
        gpu.vendorId == BGFX_PCI_ID_IMAGINATION) {
        tier = 1; // mobile GPUs
    } else if (gpu.vendorId == 0) {
        tier = 1; // unknown: be moderate, the adaptive controller will adjust
    } else {
        tier = 2; // NVIDIA, AMD, Apple, Intel Arc
    }
    if (gpu.maxTextureSize != 0 && gpu.maxTextureSize < 4096) {
        tier = std::min(tier, 0);
    }

    // --- Display size: more pixels, less detail per pixel ---
    constexpr uint64_t k1440p = 2560ULL * 1440ULL;
    constexpr uint64_t k4K = 3840ULL * 2160ULL;
    if (framebufferPixels > k4K - 1) {
        tier -= 2;
    } else if (framebufferPixels > k1440p) {
        tier -= 1;
    }

    // --- Little RAM: drop a tier ---
    constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    if (system.totalRamBytes != 0 && system.totalRamBytes < 4 * kGiB) {
        tier -= 1;
    }
    tier = std::clamp(tier, 0, 2);
    rec.preset = tier == 0 ? QualityPreset::Low : tier == 1 ? QualityPreset::Medium : QualityPreset::High;

    // --- Network / decode concurrency from the CPU ---
    if (system.cpuThreads <= 4) {
        rec.maximumSimultaneousTileLoads = 12;
    } else if (system.cpuThreads <= 8) {
        rec.maximumSimultaneousTileLoads = 24;
    } else {
        rec.maximumSimultaneousTileLoads = 32;
    }

    // --- Tile cache: a quarter of the free RAM, within 256 MiB..2 GiB ---
    if (system.availableRamBytes != 0) {
        const int64_t quarter = static_cast<int64_t>(system.availableRamBytes / 4);
        rec.maximumCachedBytes = std::clamp<int64_t>(quarter, 256 * kMiB, 2048 * kMiB);
    } else {
        rec.maximumCachedBytes = 512 * kMiB;
    }
    return rec;
}

} // namespace cesium_bgfx
