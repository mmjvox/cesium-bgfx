// Image comparison for the visual regression tests: PNG loading (via
// cesium-native's image decoder), mean SSIM on luminance, PSNR, a diff image.
#pragma once

#include <CesiumImage/ImageAsset.h>
#include <CesiumImage/ImageDecoder.h>
#include <CesiumImage/Ktx2TranscodeTargets.h>

#include <bimg/bimg.h>
#include <bx/file.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace imgcmp {

struct Image {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba; // width * height * 4

    bool valid() const { return width > 0 && height > 0 && rgba.size() == size_t(width) * height * 4; }
};

inline Image loadPng(const std::string& path) {
    Image out;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return out;
    }
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CesiumImage::ImageReaderResult r = CesiumImage::ImageDecoder::readImage(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()),
        CesiumImage::Ktx2TranscodeTargets{});
    if (!r.pImage || r.pImage->width <= 0 || r.pImage->height <= 0) {
        return out;
    }
    const auto& img = *r.pImage;
    const size_t channels = static_cast<size_t>(img.channels);
    out.width = static_cast<uint32_t>(img.width);
    out.height = static_cast<uint32_t>(img.height);
    out.rgba.assign(size_t(out.width) * out.height * 4, 255);
    for (size_t i = 0; i < size_t(out.width) * out.height; ++i) {
        const auto px = [&](size_t c) { return static_cast<uint8_t>(img.pixelData[i * channels + c]); };
        for (size_t c = 0; c < 3; ++c) {
            out.rgba[i * 4 + c] = px(channels >= 3 ? c : 0);
        }
        out.rgba[i * 4 + 3] = channels == 4 ? px(3) : (channels == 2 ? px(1) : 255);
    }
    return out;
}

inline bool savePng(const std::string& path, const Image& image) {
    bx::FileWriter writer;
    bx::Error err;
    if (!bx::open(&writer, bx::FilePath(path.c_str()), false, &err)) {
        return false;
    }
    bimg::imageWritePng(&writer, image.width, image.height, image.width * 4, image.rgba.data(),
                        bimg::TextureFormat::RGBA8, false, &err);
    bx::close(&writer);
    return err.isOk();
}

inline std::vector<double> luminance(const Image& i) {
    std::vector<double> y(size_t(i.width) * i.height);
    for (size_t k = 0; k < y.size(); ++k) {
        y[k] = 0.299 * i.rgba[k * 4] + 0.587 * i.rgba[k * 4 + 1] + 0.114 * i.rgba[k * 4 + 2];
    }
    return y;
}

// Mean structural similarity of the luminance over 8x8 windows (stride 4), in [-1, 1]; 1 = identical.
inline double ssim(const Image& a, const Image& b) {
    if (!a.valid() || !b.valid() || a.width != b.width || a.height != b.height) {
        return -1.0;
    }
    const std::vector<double> ya = luminance(a), yb = luminance(b);
    constexpr double c1 = (0.01 * 255) * (0.01 * 255), c2 = (0.03 * 255) * (0.03 * 255);
    constexpr uint32_t win = 8, stride = 4;
    double sum = 0.0;
    size_t count = 0;
    for (uint32_t y0 = 0; y0 + win <= a.height; y0 += stride) {
        for (uint32_t x0 = 0; x0 + win <= a.width; x0 += stride) {
            double ma = 0, mb = 0;
            for (uint32_t y = 0; y < win; ++y) {
                for (uint32_t x = 0; x < win; ++x) {
                    const size_t k = size_t(y0 + y) * a.width + x0 + x;
                    ma += ya[k];
                    mb += yb[k];
                }
            }
            ma /= win * win;
            mb /= win * win;
            double va = 0, vb = 0, cov = 0;
            for (uint32_t y = 0; y < win; ++y) {
                for (uint32_t x = 0; x < win; ++x) {
                    const size_t k = size_t(y0 + y) * a.width + x0 + x;
                    va += (ya[k] - ma) * (ya[k] - ma);
                    vb += (yb[k] - mb) * (yb[k] - mb);
                    cov += (ya[k] - ma) * (yb[k] - mb);
                }
            }
            va /= win * win - 1;
            vb /= win * win - 1;
            cov /= win * win - 1;
            sum += ((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2));
            ++count;
        }
    }
    return count ? sum / double(count) : 1.0;
}

// Peak signal-to-noise ratio over RGB in dB; infinity for identical images, -1 for mismatching sizes.
inline double psnr(const Image& a, const Image& b) {
    if (!a.valid() || !b.valid() || a.width != b.width || a.height != b.height) {
        return -1.0;
    }
    double se = 0.0;
    for (size_t i = 0; i < size_t(a.width) * a.height; ++i) {
        for (size_t c = 0; c < 3; ++c) {
            const double d = double(a.rgba[i * 4 + c]) - double(b.rgba[i * 4 + c]);
            se += d * d;
        }
    }
    const double mse = se / (double(a.width) * a.height * 3.0);
    return mse <= 0.0 ? INFINITY : 10.0 * std::log10(255.0 * 255.0 / mse);
}

// Absolute difference, amplified x4, for inspection when a comparison fails.
inline Image diff(const Image& a, const Image& b) {
    Image d;
    if (!a.valid() || !b.valid() || a.width != b.width || a.height != b.height) {
        return d;
    }
    d.width = a.width;
    d.height = a.height;
    d.rgba.resize(a.rgba.size());
    for (size_t i = 0; i < a.rgba.size(); ++i) {
        d.rgba[i] = (i % 4 == 3) ? 255 : static_cast<uint8_t>(std::min(255, 4 * std::abs(int(a.rgba[i]) - int(b.rgba[i]))));
    }
    return d;
}

} // namespace imgcmp
