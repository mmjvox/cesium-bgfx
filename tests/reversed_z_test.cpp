// Reversed-Z projection and depth conventions. No window or GPU needed.
#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <glm/glm.hpp>

#include <cmath>
#include <cstdio>
#include <string>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

constexpr double kNear = 1.0;
constexpr double kFar = 325000.0;
constexpr double kFov = 1.0;

// Window-space depth in [0, 1] of a point `distance` metres in front of the eye,
// as the GPU stores it in a 32-bit float depth buffer.
float storedDepth(bool homogeneousDepth, bool reversedZ, double distance) {
    const glm::dmat4 proj = GlobeCamera::makePerspective(kFov, 1.5, kNear, kFar, homogeneousDepth, reversedZ);
    const glm::dvec4 clip = proj * glm::dvec4(0.0, 0.0, -distance, 1.0);
    // Idealised rasteriser (exact divide); what is measured is the precision of
    // the 32-bit float depth buffer the value is stored in.
    const double ndc = clip.z / clip.w;
    return static_cast<float>(homogeneousDepth ? ndc * 0.5 + 0.5 : ndc);
}

// Smallest separation (m) at `distance` at which the stored depth differs.
double depthResolution(bool homogeneousDepth, bool reversedZ, double distance) {
    const float base = storedDepth(homogeneousDepth, reversedZ, distance);
    for (double delta = 0.001; delta < 1e6; delta *= 1.05) {
        if (storedDepth(homogeneousDepth, reversedZ, distance + delta) != base) {
            return delta;
        }
    }
    return 1e6;
}

} // namespace

int main() {
    for (const bool homogeneous : {false, true}) {
        const std::string mode = homogeneous ? "[-1,1]" : "[0,1]";
        const double lo = homogeneous ? -1.0 : 0.0;

        const auto ndcDepth = [&](bool reversed, double distance) {
            const glm::dvec4 clip = GlobeCamera::makePerspective(kFov, 1.5, kNear, kFar, homogeneous, reversed) *
                                    glm::dvec4(0.0, 0.0, -distance, 1.0);
            return clip.z / clip.w;
        };

        check(std::abs(ndcDepth(false, kNear) - lo) < 1e-9, "standard near -> low end " + mode);
        check(std::abs(ndcDepth(false, kFar) - 1.0) < 1e-9, "standard far -> 1 " + mode);
        check(std::abs(ndcDepth(true, kNear) - 1.0) < 1e-9, "reversed near -> 1 " + mode);
        check(std::abs(ndcDepth(true, kFar) - lo) < 1e-9, "reversed far -> low end " + mode);

        double previous = 2.0;
        bool monotonic = true;
        for (double d = kNear; d <= kFar; d *= 1.7) {
            const double z = ndcDepth(true, d);
            monotonic = monotonic && z < previous;
            previous = z;
        }
        check(monotonic, "reversed depth falls with distance " + mode);

        // The x/y scale must not depend on the depth convention.
        const glm::dmat4 a = GlobeCamera::makePerspective(kFov, 1.5, kNear, kFar, homogeneous, false);
        const glm::dmat4 b = GlobeCamera::makePerspective(kFov, 1.5, kNear, kFar, homogeneous, true);
        check(a[0][0] == b[0][0] && a[1][1] == b[1][1] && a[2][3] == b[2][3], "xy scale and w unchanged " + mode);
    }

    // Float depth precision at 100 km: reversed-Z with a [0,1] range must resolve
    // far finer detail than the conventional mapping (this is what removes the
    // distant shimmer).
    const double standard = depthResolution(false, false, 100000.0);
    const double reversed = depthResolution(false, true, 100000.0);
    std::printf("depth resolution at 100 km: standard %.3f m, reversed %.4f m\n", standard, reversed);
    check(reversed * 100.0 < standard, "reversed-Z resolves >100x finer at 100 km");
    check(depthResolution(false, true, 1000.0) < 0.1, "reversed-Z resolves under 10 cm at 1 km");
    check(depthResolution(false, true, 300000.0) < 20.0, "reversed-Z resolves under 20 m near the far plane");

    // Camera integration.
    GlobeCamera camera;
    camera.setTarget(10.0, 20.0, 0.0, 1000.0, 0.0, -45.0);
    const glm::mat4 plain = camera.getProjectionMatrix(800, 600, false);
    const glm::mat4 rev = camera.getProjectionMatrix(800, 600, false, true);
    check(plain[2][2] < 0.0f && rev[2][2] > 0.0f, "camera passes reversedZ through");
    check(camera.getProjectionMatrix(800, 600, false, false) == plain, "reversedZ defaults to off");

    // Depth conventions.
    check(BgfxContext::depthTestStateFor(false) == BGFX_STATE_DEPTH_TEST_LESS, "standard test is LESS");
    check(BgfxContext::depthTestStateFor(false, true) == BGFX_STATE_DEPTH_TEST_LEQUAL, "standard inclusive is LEQUAL");
    check(BgfxContext::depthTestStateFor(true, true) == BGFX_STATE_DEPTH_TEST_GEQUAL, "reversed inclusive is GEQUAL");
    check(BgfxContext::depthTestStateFor(true) == BGFX_STATE_DEPTH_TEST_GREATER, "reversed test is GREATER");
    check(BgfxContext::clearDepthFor(true) == 0.0f && BgfxContext::clearDepthFor(false) == 1.0f,
          "clear depth is 0 when reversed, 1 otherwise");
    const BgfxContext context; // Not initialised: falls back to the standard convention.
    check(!context.isReversedZ() && context.depthTestState() == BGFX_STATE_DEPTH_TEST_LESS,
          "uninitialised context uses standard depth");

    if (failures == 0) {
        std::printf("reversed-z tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
