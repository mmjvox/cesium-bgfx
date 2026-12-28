#include <cesium_bgfx/EntityPicker.h>
#include <cesium_bgfx/VectorMath.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace cesium_bgfx {

namespace {

// Möller-Trumbore. Returns the distance along the ray, or a negative value.
double rayTriangle(
    const glm::dvec3& o,
    const glm::dvec3& d,
    const glm::dvec3& a,
    const glm::dvec3& b,
    const glm::dvec3& c) {
    const glm::dvec3 e1 = b - a;
    const glm::dvec3 e2 = c - a;
    const glm::dvec3 p  = glm::cross(d, e2);
    const double det    = glm::dot(e1, p);
    if (std::abs(det) < 1e-18) {
        return -1.0;
    }
    const double inv    = 1.0 / det;
    const glm::dvec3 s  = o - a;
    const double u      = glm::dot(s, p) * inv;
    if (u < 0.0 || u > 1.0) {
        return -1.0;
    }
    const glm::dvec3 q = glm::cross(s, e1);
    const double v     = glm::dot(d, q) * inv;
    if (v < 0.0 || u + v > 1.0) {
        return -1.0;
    }
    return glm::dot(e2, q) * inv;
}

int rankOf(EntityPickShape::Kind kind) {
    switch (kind) {
    case EntityPickShape::Kind::Point:
        return 0;
    case EntityPickShape::Kind::Polyline:
    case EntityPickShape::Kind::Sphere:
        return 1;
    default:
        return 2;
    }
}

} // namespace

std::optional<EntityPickHit> EntityPicker::pick(
    const GlobeCamera& camera,
    double mouseX,
    double mouseY,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    const std::vector<EntityPickShape>& shapes,
    double tolerancePixels) {
    glm::dvec3 origin, dir;
    camera.screenToRay(mouseX, mouseY, viewportWidth, viewportHeight, origin, dir);
    const glm::dvec2 mouse(mouseX, mouseY);
    const glm::dvec3 eye     = camera.getPositionEcef();
    const glm::dvec3 forward = camera.getForwardEcef();

    std::optional<EntityPickHit> best;
    int bestRank = std::numeric_limits<int>::max();
    const auto consider = [&](const EntityPickShape& shape, double distance, const glm::dvec3& position) {
        const int rank = rankOf(shape.kind);
        if (!best || rank < bestRank || (rank == bestRank && distance < best->distanceMeters)) {
            best     = EntityPickHit{shape.id, shape.kind, distance, position};
            bestRank = rank;
        }
    };

    for (const EntityPickShape& shape : shapes) {
        if (!shape.active || shape.points.empty()) {
            continue;
        }
        switch (shape.kind) {
        case EntityPickShape::Kind::Point: {
            glm::dvec2 px;
            double depth = 0.0;
            if (!vectormath::projectToPixels(camera, shape.points[0], viewportWidth, viewportHeight, px, &depth)) {
                break;
            }
            const double s = shape.scale;
            const double x0 = px.x + shape.rect.x * s - tolerancePixels * 0.5;
            const double x1 = px.x + shape.rect.z * s + tolerancePixels * 0.5;
            const double y0 = px.y - shape.rect.w * s - tolerancePixels * 0.5; // top (screen y grows downward)
            const double y1 = px.y - shape.rect.y * s + tolerancePixels * 0.5;
            if (mouse.x >= x0 && mouse.x <= x1 && mouse.y >= y0 && mouse.y <= y1) {
                consider(shape, glm::length(shape.points[0] - eye), shape.points[0]);
            }
            break;
        }
        case EntityPickShape::Kind::Polyline: {
            const double reach = shape.widthPixels * 0.5 + tolerancePixels;
            for (size_t i = 0; i + 1 < shape.points.size(); ++i) {
                glm::dvec3 a = shape.points[i];
                glm::dvec3 b = shape.points[i + 1];
                // Clip to the part in front of the camera.
                const double za = glm::dot(a - eye, forward);
                const double zb = glm::dot(b - eye, forward);
                constexpr double kNear = 0.05;
                if (za < kNear && zb < kNear) {
                    continue;
                }
                if (za < kNear) {
                    a = a + (b - a) * ((kNear - za) / (zb - za));
                } else if (zb < kNear) {
                    b = a + (b - a) * ((kNear - za) / (zb - za));
                }
                glm::dvec2 pa, pb;
                if (!vectormath::projectToPixels(camera, a, viewportWidth, viewportHeight, pa) ||
                    !vectormath::projectToPixels(camera, b, viewportWidth, viewportHeight, pb)) {
                    continue;
                }
                if (vectormath::distanceToSegment(mouse, pa, pb) <= reach) {
                    // The point of the segment nearest to the cursor.
                    const glm::dvec2 ab = pb - pa;
                    const double len2   = glm::dot(ab, ab);
                    const double t      = len2 > 0.0 ? std::clamp(glm::dot(mouse - pa, ab) / len2, 0.0, 1.0) : 0.0;
                    const glm::dvec3 hit = a + (b - a) * t;
                    consider(shape, glm::length(hit - eye), hit);
                }
            }
            break;
        }
        case EntityPickShape::Kind::Triangles: {
            for (size_t i = 0; i + 2 < shape.indices.size(); i += 3) {
                const double t = rayTriangle(origin, dir, shape.points[shape.indices[i]],
                                             shape.points[shape.indices[i + 1]], shape.points[shape.indices[i + 2]]);
                if (t > 0.0) {
                    consider(shape, t, origin + dir * t);
                }
            }
            break;
        }
        case EntityPickShape::Kind::Sphere: {
            const glm::dvec3 oc = origin - shape.points[0];
            const double b      = glm::dot(oc, dir);
            const double c      = glm::dot(oc, oc) - shape.radius * shape.radius;
            const double disc   = b * b - c;
            if (disc >= 0.0) {
                const double t = -b - std::sqrt(disc);
                if (t > 0.0) {
                    consider(shape, t, origin + dir * t);
                }
            }
            break;
        }
        }
    }
    return best;
}

} // namespace cesium_bgfx
