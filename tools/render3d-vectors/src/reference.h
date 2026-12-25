// SPDX-License-Identifier: GPL-3.0-or-later
// The reference software 3D renderer, fed one Scene at a time.
#pragma once

#include <memory>

#include "scene.h"

namespace melonDS
{
class NDS;
class SoftRenderer3D;
struct Polygon;
struct Vertex;
}

namespace r3dvec
{
class Reference
{
public:
    Reference();
    ~Reference();
    // Forgets the lower pixel layer and the shadow stencil.
    void Reset();
    void Load(const Scene& scene);
    void Render();
    void Read(Picture& picture);

private:
    std::unique_ptr<melonDS::NDS> Console;
    std::unique_ptr<melonDS::SoftRenderer3D> Renderer;
    std::unique_ptr<melonDS::Vertex[]> Vertices;
    std::unique_ptr<melonDS::Polygon[]> Polygons;
};
}
