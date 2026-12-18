#include "brera/raster.hpp"

#include <algorithm>
#include <cmath>

namespace brera {

namespace {

struct Texel {
    float r, g, b, a;
};

Texel fetch(const Image& img, int x, int y) {
    x = std::clamp(x, 0, img.width - 1);
    y = std::clamp(y, 0, img.height - 1);
    const uint8_t* p =
        &img.rgba[(static_cast<size_t>(y) * static_cast<size_t>(img.width) + static_cast<size_t>(x)) * 4];
    return Texel{p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, p[3] / 255.0f};
}

Texel sample(const Image* img, float u, float v, bool bilinear) {
    if (!img) return Texel{1, 1, 1, 1};
    const float x = u * static_cast<float>(img->width), y = v * static_cast<float>(img->height);
    if (!bilinear) return fetch(*img, static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)));
    const float fx = x - 0.5f, fy = y - 0.5f;
    const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
    const Texel a = fetch(*img, x0, y0), b = fetch(*img, x0 + 1, y0), c = fetch(*img, x0, y0 + 1),
                d = fetch(*img, x0 + 1, y0 + 1);
    // Premultiplied, so transparent texels don't darken their neighbours' edges.
    const auto mix = [&](float Texel::* ch) {
        const float top = (a.*ch * a.a) * (1 - tx) + (b.*ch * b.a) * tx;
        const float bottom = (c.*ch * c.a) * (1 - tx) + (d.*ch * d.a) * tx;
        return top * (1 - ty) + bottom * ty;
    };
    const float alpha = (a.a * (1 - tx) + b.a * tx) * (1 - ty) + (c.a * (1 - tx) + d.a * tx) * ty;
    if (alpha <= 0) return Texel{0, 0, 0, 0};
    return Texel{mix(&Texel::r) / alpha, mix(&Texel::g) / alpha, mix(&Texel::b) / alpha, alpha};
}

void blend(Image& target, int x, int y, float r, float g, float b, float a) {
    if (a <= 0) return;
    uint8_t* p =
        &target.rgba[(static_cast<size_t>(y) * static_cast<size_t>(target.width) + static_cast<size_t>(x)) * 4];
    const float da = p[3] / 255.0f;
    const float outA = a + da * (1 - a);
    if (outA <= 0) return;
    const auto ch = [&](float src, uint8_t dst) {
        const float d = dst / 255.0f;
        return (src * a + d * da * (1 - a)) / outA;
    };
    p[0] = static_cast<uint8_t>(std::clamp(ch(r, p[0]), 0.0f, 1.0f) * 255 + 0.5f);
    p[1] = static_cast<uint8_t>(std::clamp(ch(g, p[1]), 0.0f, 1.0f) * 255 + 0.5f);
    p[2] = static_cast<uint8_t>(std::clamp(ch(b, p[2]), 0.0f, 1.0f) * 255 + 0.5f);
    p[3] = static_cast<uint8_t>(std::clamp(outA, 0.0f, 1.0f) * 255 + 0.5f);
}

// One triangle: the pixels whose centres it covers, with the top-left fill rule so a pixel centre
// on an edge two triangles share is drawn by exactly one of them.
void triangle(UIVertex v0, UIVertex v1, UIVertex v2, const Image* tex, bool bilinear, int cx0, int cy0, int cx1,
              int cy1, float scale, Image& target) {
    for (UIVertex* v : {&v0, &v1, &v2}) {
        v->x *= scale;
        v->y *= scale;
    }
    // Edge function: positive on the inside of a clockwise (y-down) triangle.
    const auto edge = [](const UIVertex& a, const UIVertex& b, float px, float py) {
        return (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
    };
    float area = edge(v0, v1, v2.x, v2.y);
    if (std::fabs(area) < 1e-6f) return;
    if (area < 0) {
        std::swap(v1, v2);
        area = -area;
    }
    // A top edge is horizontal with the inside below it; a left edge goes up.
    const auto topLeft = [](const UIVertex& a, const UIVertex& b) {
        const float dy = b.y - a.y, dx = b.x - a.x;
        return (dy == 0 && dx > 0) || dy < 0;
    };
    const bool tl0 = topLeft(v1, v2), tl1 = topLeft(v2, v0), tl2 = topLeft(v0, v1);
    const int minX = std::max(cx0, static_cast<int>(std::floor(std::min({v0.x, v1.x, v2.x}))));
    const int maxX = std::min(cx1 - 1, static_cast<int>(std::ceil(std::max({v0.x, v1.x, v2.x}))));
    const int minY = std::max(cy0, static_cast<int>(std::floor(std::min({v0.y, v1.y, v2.y}))));
    const int maxY = std::min(cy1 - 1, static_cast<int>(std::ceil(std::max({v0.y, v1.y, v2.y}))));
    for (int py = minY; py <= maxY; ++py) {
        for (int px = minX; px <= maxX; ++px) {
            const float sx = static_cast<float>(px) + 0.5f, sy = static_cast<float>(py) + 0.5f;
            const float e0 = edge(v1, v2, sx, sy), e1 = edge(v2, v0, sx, sy), e2 = edge(v0, v1, sx, sy);
            if (e0 < 0 || e1 < 0 || e2 < 0) continue;
            if ((e0 == 0 && !tl0) || (e1 == 0 && !tl1) || (e2 == 0 && !tl2)) continue;
            const float w0 = e0 / area, w1 = e1 / area, w2 = e2 / area;
            const float u = v0.u * w0 + v1.u * w1 + v2.u * w2;
            const float v = v0.v * w0 + v1.v * w1 + v2.v * w2;
            const Texel t = sample(tex, u, v, bilinear);
            const float r = (v0.r * w0 + v1.r * w1 + v2.r * w2) * t.r;
            const float g = (v0.g * w0 + v1.g * w1 + v2.g * w2) * t.g;
            const float b = (v0.b * w0 + v1.b * w1 + v2.b * w2) * t.b;
            const float a = (v0.a * w0 + v1.a * w1 + v2.a * w2) * t.a;
            blend(target, px, py, r, g, b, a);
        }
    }
}

} // namespace

void rasterize(const UIMesh& mesh, const RasterTextureFn& textures, Image& target, float scale) {
    if (!target.valid()) return;
    for (const UIBatch& batch : mesh.batches) {
        const Image* tex = batch.texture.empty() || !textures ? nullptr : textures(batch.texture);
        int cx0 = 0, cy0 = 0, cx1 = target.width, cy1 = target.height;
        if (batch.clip.solved) {
            cx0 = std::max(cx0, static_cast<int>(std::floor(batch.clip.x * scale)));
            cy0 = std::max(cy0, static_cast<int>(std::floor(batch.clip.y * scale)));
            cx1 = std::min(cx1, static_cast<int>(std::ceil((batch.clip.x + batch.clip.w) * scale)));
            cy1 = std::min(cy1, static_cast<int>(std::ceil((batch.clip.y + batch.clip.h) * scale)));
        }
        if (cx0 >= cx1 || cy0 >= cy1) continue;
        for (uint32_t i = batch.first; i + 2 < batch.first + batch.count; i += 3)
            triangle(mesh.vertices[i], mesh.vertices[i + 1], mesh.vertices[i + 2], tex, batch.bilinear, cx0, cy0, cx1,
                     cy1, scale, target);
    }
}

Image blankImage(int width, int height, const Vec4& color) {
    Image img;
    img.width = width;
    img.height = height;
    img.rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    const uint8_t c[4] = {static_cast<uint8_t>(color.x * 255 + 0.5f), static_cast<uint8_t>(color.y * 255 + 0.5f),
                          static_cast<uint8_t>(color.z * 255 + 0.5f), static_cast<uint8_t>(color.w * 255 + 0.5f)};
    for (size_t i = 0; i < img.rgba.size(); i += 4) std::copy(c, c + 4, img.rgba.begin() + static_cast<long>(i));
    return img;
}

} // namespace brera
