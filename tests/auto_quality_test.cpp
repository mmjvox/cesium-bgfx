// Tests for hardware recommendation and the adaptive quality controller. No
// window or GPU needed.
#include <cesium_bgfx/AdaptiveQuality.h>
#include <cesium_bgfx/HardwareProbe.h>

#include <cstdio>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
constexpr uint64_t k1080p = 1920ULL * 1080ULL;
constexpr uint64_t k4K = 3840ULL * 2160ULL;

SystemInfo system(uint32_t threads, uint64_t totalGiB, uint64_t freeGiB) {
    SystemInfo s;
    s.cpuThreads = threads;
    s.totalRamBytes = totalGiB * kGiB;
    s.availableRamBytes = freeGiB * kGiB;
    return s;
}

GpuInfo gpu(uint16_t vendor, uint16_t device = 0x1234, bool software = false) {
    GpuInfo g;
    g.vendorId = vendor;
    g.deviceId = device;
    g.maxTextureSize = 16384;
    g.isSoftware = software;
    return g;
}

// Runs `seconds` of frames at a fixed frame time and returns the final SSE.
double run(AdaptiveQualityController& c, double frameSeconds, double seconds) {
    double sse = c.screenSpaceError();
    for (double t = 0.0; t < seconds; t += frameSeconds) {
        sse = c.update(frameSeconds);
    }
    return sse;
}

void testRecommend() {
    const auto big = system(16, 32, 20);
    check(HardwareProbe::recommend(big, gpu(0x10DE), k1080p).preset == QualityPreset::High, "NVIDIA 1080p -> High");
    check(HardwareProbe::recommend(big, gpu(0x10DE), k4K).preset == QualityPreset::Low, "NVIDIA 4K -> Low");
    check(HardwareProbe::recommend(big, gpu(0x8086, 0x9A49), k1080p).preset == QualityPreset::Medium,
          "Intel iGPU -> Medium");
    check(HardwareProbe::recommend(big, gpu(0x8086, 0x56A0), k1080p).preset == QualityPreset::High,
          "Intel Arc -> High");
    check(HardwareProbe::recommend(big, gpu(0x0005, 0, true), k1080p).preset == QualityPreset::Low,
          "software rasterizer -> Low");
    check(HardwareProbe::recommend(system(8, 2, 1), gpu(0x10DE), k1080p).preset == QualityPreset::Medium,
          "low RAM drops a tier");

    const auto small = HardwareProbe::recommend(system(4, 8, 1), gpu(0x10DE), k1080p);
    check(small.maximumSimultaneousTileLoads == 12, "4 threads -> 12 loads");
    check(small.maximumCachedBytes == 256LL * 1024 * 1024, "cache floor 256 MiB");
    const auto huge = HardwareProbe::recommend(system(32, 128, 100), gpu(0x10DE), k1080p);
    check(huge.maximumSimultaneousTileLoads == 32, "32 threads -> 32 loads");
    check(huge.maximumCachedBytes == 2048LL * 1024 * 1024, "cache cap 2 GiB");
}

void testAdaptive() {
    AdaptiveQualitySettings settings;
    settings.maxScreenSpaceError = 32.0;

    // Slow frames coarsen up to the limit.
    AdaptiveQualityController slow(settings, 8.0, 60.0);
    check(run(slow, 0.040, 3.0) > 8.0, "slow frames raise SSE");
    check(run(slow, 0.040, 30.0) == 32.0, "SSE stops at the maximum");

    // Spare time (vsync off) sharpens back to the base value.
    check(run(slow, 0.004, 30.0) == 8.0, "fast frames return to base SSE");

    // On target: unchanged at base, and nothing to probe.
    AdaptiveQualityController steady(settings, 8.0, 60.0);
    check(run(steady, 1.0 / 60.0, 60.0) == 8.0, "on-target frames keep SSE");

    // Vsync hides headroom: probes sharper after a stable period.
    AdaptiveQualityController probe(settings, 8.0, 60.0);
    run(probe, 0.040, 3.0);
    const double raised = probe.screenSpaceError();
    check(run(probe, 1.0 / 60.0, 12.0) < raised, "stable vsync frames probe sharper");

    // A hitch is ignored.
    AdaptiveQualityController hitch(settings, 8.0, 60.0);
    hitch.update(1.0);
    check(hitch.screenSpaceError() == 8.0, "a long hitch frame is ignored");
}

} // namespace

int main() {
    testRecommend();
    testAdaptive();
    if (failures == 0) {
        std::printf("auto-quality: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
