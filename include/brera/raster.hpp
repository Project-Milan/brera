// Rasterizes a tessellated UI mesh into an RGBA image on the CPU: the same draw the GPU backends do
// (textured, vertex-coloured triangles, source-over alpha blending, scissor clips, nearest or
// bilinear sampling per batch), for headless screenshots and tests.
#pragma once
#include "brera/base.hpp"
#include "brera/draw.hpp"
#include "porta/image.hpp"

#include <functional>
#include <string>

namespace brera {

// Looks a batch's texture up by name; null draws it untextured (white).
using RasterTextureFn = std::function<const Image*(const std::string& name)>;

// Draws `mesh` (logical pixels, top-left origin) onto `target` — `scale` logical-to-image pixels.
void rasterize(const UIMesh& mesh, const RasterTextureFn& textures, Image& target, float scale = 1.0f);

// A blank image filled with one colour.
Image blankImage(int width, int height, const Vec4& color);

} // namespace brera
