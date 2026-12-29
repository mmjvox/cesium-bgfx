// The image metrics behind the visual regression tests (no GPU).
#include "ImageCompare.h"

#include <cstdio>
#include <filesystem>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
imgcmp::Image gradient(uint32_t w, uint32_t h, int offset = 0, bool noise = false) {
    imgcmp::Image i;
    i.width = w;
    i.height = h;
    i.rgba.resize(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* p = &i.rgba[(size_t(y) * w + x) * 4];
            const int v = static_cast<int>((x * 255 / w + (((x / 8 + y / 8) % 2) ? 40 : 0)) % 256);
            const int n = noise ? static_cast<int>((x * 7919u + y * 104729u) % 97) - 48 : 0;
            p[0] = static_cast<uint8_t>(std::clamp(v + offset + n, 0, 255));
            p[1] = static_cast<uint8_t>(std::clamp(y * 255 / h + offset + n, 0u, 255u));
            p[2] = 128;
            p[3] = 255;
        }
    }
    return i;
}
} // namespace

int main() {
    const imgcmp::Image a = gradient(128, 96);
    check(imgcmp::ssim(a, a) > 0.9999, "identical images have SSIM 1");
    check(std::isinf(imgcmp::psnr(a, a)), "identical images have infinite PSNR");

    const imgcmp::Image slight = gradient(128, 96, 2);
    check(imgcmp::ssim(a, slight) > 0.97, "a 2-level brightness shift keeps SSIM high");
    check(imgcmp::psnr(a, slight) > 40.0, "a 2-level shift has high PSNR");

    const imgcmp::Image noisy = gradient(128, 96, 0, true);
    check(imgcmp::ssim(a, noisy) < 0.9, "noise lowers SSIM");
    check(imgcmp::psnr(a, noisy) < 30.0, "noise lowers PSNR");

    imgcmp::Image shifted = gradient(128, 96);
    std::rotate(shifted.rgba.begin(), shifted.rgba.begin() + 4 * 5, shifted.rgba.end());
    check(imgcmp::ssim(a, shifted) < imgcmp::ssim(a, slight), "a shifted image is worse than a brightness shift");

    check(imgcmp::ssim(a, gradient(64, 48)) < 0.0, "different sizes do not compare");

    const std::string path = (std::filesystem::temp_directory_path() / "cesium_bgfx_image_compare.png").string();
    check(imgcmp::savePng(path, a), "PNG written");
    const imgcmp::Image back = imgcmp::loadPng(path);
    check(back.valid() && back.width == 128 && back.height == 96, "PNG read back");
    check(back.valid() && imgcmp::psnr(a, back) > 80.0, "PNG round trip is lossless");
    std::filesystem::remove(path);

    const imgcmp::Image d = imgcmp::diff(a, noisy);
    check(d.valid() && d.rgba[3] == 255, "diff image");

    std::printf(failures ? "image_compare: FAILED\n" : "image_compare: ok\n");
    return failures ? 1 : 0;
}
