// The menus' background: a cube-map panorama (six face textures, <prefix>0..5) seen from its centre,
// turning slowly. Built as UI geometry — each face a grid projected on the CPU — so the UI pass draws
// it like any other textured mesh, with no 3D pipeline of its own.
#pragma once
#include "brera/draw.hpp"

#include <array>
#include <string>

namespace brera {

struct PanoramaView {
    float yawDeg = 0;    // turning right
    float pitchDeg = 0;  // looking up
    float fovYDeg = 70;  // vertical field of view
    int grid = 16;       // quads per face side (the texture is mapped per small quad, so affine is fine)
};

// The face textures' names, in the order packs number them: four around the horizon, left to right (0 ahead, 1 right,
// 2 behind, 3 left), then up and down.
std::array<std::string, 6> panoramaFaces(const std::string& prefix);

// The panorama filling a `width` × `height` area (logical pixels).
UIMesh panoramaMesh(const std::array<std::string, 6>& faces, float width, float height, const PanoramaView& view);

} // namespace brera
