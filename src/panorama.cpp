#include "brera/panorama.hpp"

#include <cmath>
#include <numbers>

namespace brera {

namespace {

struct P3 {
    float x, y, z;
};

// A point of face `f` at texture coordinates (u, v), on the cube [-1, 1]³ (x right, y up, z ahead):
// the horizon faces join left to right, the sky's bottom edge and the ground's top edge meet face 0.
P3 facePoint(int f, float u, float v) {
    const float a = 2 * u - 1, b = 1 - 2 * v;
    switch (f) {
    case 0: return {a, b, 1};
    case 1: return {1, b, -a};
    case 2: return {-a, b, -1};
    case 3: return {-1, b, a};
    case 4: return {a, 1, 2 * v - 1};
    default: return {a, -1, 1 - 2 * v};
    }
}

} // namespace

std::array<std::string, 6> panoramaFaces(const std::string& prefix) {
    std::array<std::string, 6> faces;
    for (int i = 0; i < 6; ++i) faces[static_cast<size_t>(i)] = prefix + std::to_string(i);
    return faces;
}

UIMesh panoramaMesh(const std::array<std::string, 6>& faces, float width, float height, const PanoramaView& view) {
    constexpr float kDeg = std::numbers::pi_v<float> / 180.0f;
    const float cy = std::cos(view.yawDeg * kDeg), sy = std::sin(view.yawDeg * kDeg);
    const float cp = std::cos(view.pitchDeg * kDeg), sp = std::sin(view.pitchDeg * kDeg);
    const float focal = (height * 0.5f) / std::tan(view.fovYDeg * 0.5f * kDeg);
    // World → camera: undo the yaw, then the pitch; then onto the screen.
    struct Projected {
        float x, y, depth;
    };
    const auto project = [&](P3 p) {
        const float x1 = p.x * cy - p.z * sy, z1 = p.x * sy + p.z * cy;
        const float y2 = p.y * cp - z1 * sp, z2 = p.y * sp + z1 * cp;
        if (z2 <= 0.02f) return Projected{0, 0, -1};
        return Projected{width * 0.5f + x1 / z2 * focal, height * 0.5f - y2 / z2 * focal, z2};
    };
    UIMesh mesh;
    const int n = std::max(1, view.grid);
    for (int f = 0; f < 6; ++f) {
        UIBatch batch;
        batch.texture = faces[static_cast<size_t>(f)];
        batch.bilinear = true;
        batch.first = static_cast<uint32_t>(mesh.vertices.size());
        for (int j = 0; j < n; ++j) {
            for (int i = 0; i < n; ++i) {
                const float u0 = static_cast<float>(i) / static_cast<float>(n),
                            u1 = static_cast<float>(i + 1) / static_cast<float>(n);
                const float v0 = static_cast<float>(j) / static_cast<float>(n),
                            v1 = static_cast<float>(j + 1) / static_cast<float>(n);
                const Projected a = project(facePoint(f, u0, v0)), b = project(facePoint(f, u1, v0));
                const Projected c = project(facePoint(f, u1, v1)), d = project(facePoint(f, u0, v1));
                if (a.depth < 0 || b.depth < 0 || c.depth < 0 || d.depth < 0) continue; // behind the eye
                const float minX = std::min({a.x, b.x, c.x, d.x}), maxX = std::max({a.x, b.x, c.x, d.x});
                const float minY = std::min({a.y, b.y, c.y, d.y}), maxY = std::max({a.y, b.y, c.y, d.y});
                if (maxX < 0 || maxY < 0 || minX > width || minY > height) continue; // off screen
                const auto vert = [](const Projected& p, float u, float v) {
                    return UIVertex{p.x, p.y, u, v, 1, 1, 1, 1};
                };
                for (const UIVertex& v : {vert(a, u0, v0), vert(b, u1, v0), vert(c, u1, v1), vert(a, u0, v0),
                                          vert(c, u1, v1), vert(d, u0, v1)})
                    mesh.vertices.push_back(v);
            }
        }
        batch.count = static_cast<uint32_t>(mesh.vertices.size()) - batch.first;
        if (batch.count > 0) mesh.batches.push_back(std::move(batch));
    }
    return mesh;
}

} // namespace brera
