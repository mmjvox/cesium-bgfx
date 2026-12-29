// Synthetic, fully local test content for the visual regression tests: a 3D
// Tiles tileset (terrain-like mesh with a texture, plus a few boxes) near San
// Francisco, and an imagery tile pyramid. Nothing needs the network, and the
// content is a pure function of the code, so rendered frames are repeatable.
#pragma once

#include <bimg/bimg.h>
#include <bx/allocator.h>
#include <bx/file.h>

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace visual {

constexpr double kLon = -122.395, kLat = 37.790; // centre of the synthetic tileset
constexpr double kHalfSize = 1500.0;             // metres, east and north of the centre

inline double terrainHeight(double x, double y) {
    // Smooth hills, up to ~140 m; x east, y north (metres from the centre).
    return 70.0 * std::exp(-((x + 350) * (x + 350) + (y - 150) * (y - 150)) / (2 * 380.0 * 380.0)) +
           60.0 * std::exp(-((x - 500) * (x - 500) + (y + 400) * (y + 400)) / (2 * 300.0 * 300.0)) +
           8.0 * std::sin(x * 0.004) * std::cos(y * 0.0035) + 10.0;
}

inline std::string u32(uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); }

inline std::string encodePng(uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    bx::DefaultAllocator allocator;
    bx::MemoryBlock block(&allocator);
    bx::MemoryWriter writer(&block);
    bx::Error err;
    bimg::imageWritePng(&writer, w, h, w * 4, rgba.data(), bimg::TextureFormat::RGBA8, false, &err);
    return std::string(static_cast<const char*>(block.more(0)), static_cast<size_t>(block.getSize()));
}

// A checkerboard with a gradient: easy to see when draped, orientation-revealing.
inline std::vector<uint8_t> checker(uint32_t n, uint8_t r, uint8_t g, uint8_t b, uint32_t cells) {
    std::vector<uint8_t> px(size_t(n) * n * 4);
    for (uint32_t y = 0; y < n; ++y) {
        for (uint32_t x = 0; x < n; ++x) {
            const bool on = ((x * cells / n) + (y * cells / n)) % 2 == 0;
            const float t = 0.55f + 0.45f * float(y) / float(n);
            uint8_t* p = &px[(size_t(y) * n + x) * 4];
            p[0] = uint8_t((on ? r : r / 2) * t);
            p[1] = uint8_t((on ? g : g / 2) * t);
            p[2] = uint8_t((on ? b : b / 2) * t);
            p[3] = 255;
        }
    }
    return px;
}

struct MeshPart {
    std::vector<float> positions; // glTF Y-up: x east, y up, z = -north
    std::vector<float> normals;
    std::vector<float> uvs;
    std::vector<uint16_t> indices;
};

inline MeshPart terrainMesh(int n) {
    MeshPart m;
    const double step = 2.0 * kHalfSize / n;
    for (int j = 0; j <= n; ++j) {
        for (int i = 0; i <= n; ++i) {
            const double x = -kHalfSize + i * step, y = -kHalfSize + j * step; // y north
            const double h = terrainHeight(x, y);
            const double hx = terrainHeight(x + 1, y) - terrainHeight(x - 1, y);
            const double hy = terrainHeight(x, y + 1) - terrainHeight(x, y - 1);
            const glm::vec3 nEnu = glm::normalize(glm::vec3(float(-hx / 2), float(-hy / 2), 1.0f));
            m.positions.insert(m.positions.end(), {float(x), float(h), float(-y)});
            m.normals.insert(m.normals.end(), {nEnu.x, nEnu.z, -nEnu.y});
            m.uvs.insert(m.uvs.end(), {float(i) / n, float(j) / n});
        }
    }
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const uint16_t a = uint16_t(j * (n + 1) + i), b = uint16_t(a + 1), c = uint16_t(a + n + 1), d = uint16_t(c + 1);
            // Counter-clockwise seen from above (+Y in glTF).
            m.indices.insert(m.indices.end(), {a, b, c, b, d, c});
        }
    }
    return m;
}

inline MeshPart box(double cx, double cy, double sx, double sy, double sz) {
    // Centre of the base (cx east, cy north), sizes in metres.
    MeshPart m;
    const double base = terrainHeight(cx, cy) - 1.0;
    const glm::vec3 C(float(cx), float(base + sz / 2), float(-cy));
    const glm::vec3 H(float(sx / 2), float(sz / 2), float(sy / 2));
    struct Face { glm::vec3 n, u, v; };
    const Face faces[6] = {{{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}, {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
                           {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
                           {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}, {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}}};
    for (const Face& f : faces) {
        const uint16_t first = uint16_t(m.positions.size() / 3);
        const glm::vec3 centre = C + f.n * glm::dot(glm::abs(f.n), H);
        const glm::vec3 eu = f.u * glm::dot(glm::abs(f.u), H);
        const glm::vec3 ev = f.v * glm::dot(glm::abs(f.v), H);
        const glm::vec3 corners[4] = {centre - eu - ev, centre + eu - ev, centre + eu + ev, centre - eu + ev};
        for (int k = 0; k < 4; ++k) {
            m.positions.insert(m.positions.end(), {corners[k].x, corners[k].y, corners[k].z});
            m.normals.insert(m.normals.end(), {f.n.x, f.n.y, f.n.z});
            m.uvs.insert(m.uvs.end(), {k == 1 || k == 2 ? 1.0f : 0.0f, k >= 2 ? 1.0f : 0.0f});
        }
        const bool flip = glm::dot(glm::cross(corners[1] - corners[0], corners[2] - corners[0]), f.n) < 0;
        if (flip) {
            m.indices.insert(m.indices.end(), {first, uint16_t(first + 2), uint16_t(first + 1), first, uint16_t(first + 3), uint16_t(first + 2)});
        } else {
            m.indices.insert(m.indices.end(), {first, uint16_t(first + 1), uint16_t(first + 2), first, uint16_t(first + 2), uint16_t(first + 3)});
        }
    }
    return m;
}

// One glb with several meshes, each with its own material. `textured` meshes use the PNG.
struct Material {
    float baseColor[4];
    float metallic, roughness;
    bool textured;
    bool unlit;
};

inline std::string buildGlb(const std::vector<MeshPart>& parts, const std::vector<Material>& materials, const std::string& png) {
    std::string bin;
    std::string accessors, views, meshes, nodes, mats;
    const auto add = [&](const void* data, size_t bytes, int target) {
        while (bin.size() % 4) bin += '\0';
        const size_t off = bin.size();
        bin.append(static_cast<const char*>(data), bytes);
        if (!views.empty()) views += ",";
        views += "{\"buffer\":0,\"byteOffset\":" + std::to_string(off) + ",\"byteLength\":" + std::to_string(bytes) +
                 (target ? ",\"target\":" + std::to_string(target) : "") + "}";
        return int(std::count(views.begin(), views.end(), '{')) - 1;
    };
    int accessorCount = 0;
    const auto accessor = [&](int view, int comp, size_t count, const char* type, const std::string& extra) {
        if (!accessors.empty()) accessors += ",";
        accessors += "{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" + std::to_string(comp) +
                     ",\"count\":" + std::to_string(count) + ",\"type\":\"" + type + "\"" + extra + "}";
        return accessorCount++;
    };
    for (size_t p = 0; p < parts.size(); ++p) {
        const MeshPart& m = parts[p];
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (size_t i = 0; i < m.positions.size(); i += 3) {
            const glm::vec3 v(m.positions[i], m.positions[i + 1], m.positions[i + 2]);
            lo = glm::min(lo, v);
            hi = glm::max(hi, v);
        }
        char mm[200];
        std::snprintf(mm, sizeof(mm), ",\"min\":[%.4f,%.4f,%.4f],\"max\":[%.4f,%.4f,%.4f]", lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
        const int aPos = accessor(add(m.positions.data(), m.positions.size() * 4, 34962), 5126, m.positions.size() / 3, "VEC3", mm);
        const int aNrm = accessor(add(m.normals.data(), m.normals.size() * 4, 34962), 5126, m.normals.size() / 3, "VEC3", "");
        const int aUv = accessor(add(m.uvs.data(), m.uvs.size() * 4, 34962), 5126, m.uvs.size() / 2, "VEC2", "");
        const int aIdx = accessor(add(m.indices.data(), m.indices.size() * 2, 34963), 5123, m.indices.size(), "SCALAR", "");
        if (!meshes.empty()) meshes += ",";
        meshes += "{\"primitives\":[{\"attributes\":{\"POSITION\":" + std::to_string(aPos) + ",\"NORMAL\":" + std::to_string(aNrm) +
                  ",\"TEXCOORD_0\":" + std::to_string(aUv) + "},\"indices\":" + std::to_string(aIdx) + ",\"material\":" + std::to_string(p) + "}]}";
        if (!nodes.empty()) nodes += ",";
        nodes += "{\"mesh\":" + std::to_string(p) + "}";
    }
    const int imageView = add(png.data(), png.size(), 0);
    std::string nodeList;
    for (size_t p = 0; p < parts.size(); ++p) nodeList += (p ? "," : "") + std::to_string(p);
    for (size_t p = 0; p < materials.size(); ++p) {
        const Material& m = materials[p];
        char buf[400];
        std::snprintf(buf, sizeof(buf), "{\"pbrMetallicRoughness\":{\"baseColorFactor\":[%.3f,%.3f,%.3f,%.3f],\"metallicFactor\":%.2f,\"roughnessFactor\":%.2f%s}%s}",
                      m.baseColor[0], m.baseColor[1], m.baseColor[2], m.baseColor[3], m.metallic, m.roughness,
                      m.textured ? ",\"baseColorTexture\":{\"index\":0}" : "",
                      m.unlit ? ",\"extensions\":{\"KHR_materials_unlit\":{}}" : "");
        mats += (p ? "," : "") + std::string(buf);
    }
    std::string json = "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_materials_unlit\"],\"scene\":0,\"scenes\":[{\"nodes\":[" + nodeList + "]}],\"nodes\":[" + nodes +
                       "],\"meshes\":[" + meshes + "],\"materials\":[" + mats + "],\"textures\":[{\"source\":0,\"sampler\":0}],\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":33071,\"wrapT\":33071}],\"images\":[{\"bufferView\":" +
                       std::to_string(imageView) + ",\"mimeType\":\"image/png\"}],\"buffers\":[{\"byteLength\":" + std::to_string(bin.size() + (4 - bin.size() % 4) % 4) +
                       "}],\"bufferViews\":[" + views + "],\"accessors\":[" + accessors + "]}";
    while (json.size() % 4) json += ' ';
    while (bin.size() % 4) bin += '\0';
    std::string out = "glTF" + u32(2) + u32(uint32_t(12 + 8 + json.size() + 8 + bin.size()));
    out += u32(uint32_t(json.size())) + "JSON" + json + u32(uint32_t(bin.size())) + std::string("BIN\0", 4) + bin;
    return out;
}

inline glm::dmat4 enuToEcef(double lonDeg, double latDeg, double h) {
    const double a = 6378137.0, e2 = 0.00669437999014;
    const double lon = lonDeg * 3.14159265358979323846 / 180.0, lat = latDeg * 3.14159265358979323846 / 180.0;
    const double s = std::sin(lat), c = std::cos(lat), n = a / std::sqrt(1 - e2 * s * s);
    const glm::dvec3 p((n + h) * c * std::cos(lon), (n + h) * c * std::sin(lon), (n * (1 - e2) + h) * s);
    const glm::dvec3 east(-std::sin(lon), std::cos(lon), 0), north(-s * std::cos(lon), -s * std::sin(lon), c),
        up(c * std::cos(lon), c * std::sin(lon), s);
    return glm::dmat4(glm::dvec4(east, 0), glm::dvec4(north, 0), glm::dvec4(up, 0), glm::dvec4(p, 1));
}

struct SceneOptions {
    bool litBoxes = true;     // boxes are PBR (shadow casters); the terrain is lit too
    bool unlitTerrain = false; // photogrammetry-like (KHR_materials_unlit) terrain
};

// Writes <dir>/tileset.json and <dir>/tile.glb; returns the file:// URL of the tileset.
inline std::string writeTileset(const std::string& dir, const SceneOptions& options = {}) {
    std::filesystem::create_directories(dir);
    std::vector<MeshPart> parts = {terrainMesh(96), box(-120, 40, 70, 50, 55), box(160, -60, 40, 40, 90), box(60, 220, 30, 90, 30)};
    const std::vector<Material> mats = {
        {{1, 1, 1, 1}, 0.0f, 0.9f, true, options.unlitTerrain},
        {{0.80f, 0.35f, 0.25f, 1}, 0.1f, 0.55f, false, false},
        {{0.30f, 0.45f, 0.80f, 1}, 0.6f, 0.35f, false, false},
        {{0.85f, 0.80f, 0.65f, 1}, 0.0f, 0.8f, false, false},
    };
    const std::string png = encodePng(256, 256, checker(256, 150, 190, 110, 16));
    std::ofstream(dir + "/tile.glb", std::ios::binary) << buildGlb(parts, mats, png);
    const glm::dmat4 m = enuToEcef(kLon, kLat, 0.0);
    char buf[2000];
    std::string transform;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            char t[40];
            std::snprintf(t, sizeof(t), "%s%.9g", transform.empty() ? "" : ",", m[c][r]);
            transform += t;
        }
    std::snprintf(buf, sizeof(buf),
                  "{\"asset\":{\"version\":\"1.1\"},\"geometricError\":500,\"root\":{\"boundingVolume\":{\"box\":[0,0,100,%.1f,0,0,0,%.1f,0,0,0,200]},"
                  "\"geometricError\":0,\"refine\":\"REPLACE\",\"transform\":[%s],\"content\":{\"uri\":\"tile.glb\"}}}",
                  kHalfSize, kHalfSize, transform.c_str());
    std::ofstream(dir + "/tileset.json") << buf;
    return "file://" + std::filesystem::absolute(dir + "/tileset.json").string();
}

// An XYZ imagery pyramid of procedural tiles for levels 0..maxLevel, only where they meet the
// area around the tileset (about 4 km); returns the URL template. Stripes run through the
// global pixel grid, so they continue across tiles and show how the imagery is draped.
inline std::string writeImagery(const std::string& dir, uint32_t maxLevel = 15) {
    const double pi = 3.14159265358979323846;
    const auto tileX = [&](double lon, uint32_t z) { return static_cast<int>(std::floor((lon + 180.0) / 360.0 * (1u << z))); };
    const auto tileY = [&](double lat, uint32_t z) {
        const double r = lat * pi / 180.0;
        return static_cast<int>(std::floor((1.0 - std::asinh(std::tan(r)) / pi) / 2.0 * (1u << z)));
    };
    const double dLon = 0.025, dLat = 0.02;
    for (uint32_t z = 0; z <= maxLevel; ++z) {
        const int x0 = tileX(kLon - dLon, z), x1 = tileX(kLon + dLon, z);
        const int y0 = tileY(kLat + dLat, z), y1 = tileY(kLat - dLat, z);
        for (int x = x0; x <= x1; ++x) {
            std::filesystem::create_directories(dir + "/" + std::to_string(z) + "/" + std::to_string(x));
            for (int y = y0; y <= y1; ++y) {
                std::vector<uint8_t> px(128 * 128 * 4);
                for (uint32_t j = 0; j < 128; ++j) {
                    for (uint32_t i = 0; i < 128; ++i) {
                        const uint64_t gx = uint64_t(x) * 128 + i, gy = uint64_t(y) * 128 + j;
                        const bool edge = i < 1 || j < 1;
                        const bool stripe = ((gx + gy) / 24) % 2 == 0;
                        uint8_t* p = &px[(size_t(j) * 128 + i) * 4];
                        p[0] = edge ? 25 : uint8_t(stripe ? 235 : 90 + 20 * (x % 4));
                        p[1] = edge ? 25 : uint8_t(stripe ? 150 : 70 + 25 * (y % 4));
                        p[2] = edge ? 25 : uint8_t(stripe ? 60 : 210);
                        p[3] = 255;
                    }
                }
                std::ofstream(dir + "/" + std::to_string(z) + "/" + std::to_string(x) + "/" + std::to_string(y) + ".png", std::ios::binary)
                    << encodePng(128, 128, px);
            }
        }
    }
    return "file://" + std::filesystem::absolute(dir).string() + "/{z}/{x}/{reverseY}.png"; // {reverseY}: 0 = northernmost, as in XYZ ("slippy map") schemes
}

} // namespace visual
