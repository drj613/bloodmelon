// SPDX-License-Identifier: GPL-3.0-or-later
// One frame as the 3D rasteriser reads it, and the vector file that holds it.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "types.h"

namespace r3dvec
{
using melonDS::s16;
using melonDS::s32;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

constexpr u32 kTextureBytes = 512 * 1024;
constexpr u32 kTexPalBytes = 128 * 1024;
constexpr int kScreenPixels = 256 * 192;
constexpr int kFramesPerFile = 64;

enum FrameFlags : u32
{
    kFrameHasTextures = 1, // texture and palette memory follow; else unchanged
    kFrameSkipped = 2,     // the picture is not wanted
    kFrameInexact = 4,     // differs if the skipped frames before it were not drawn
};

enum PolygonFlags : u32
{
    kWBuffer = 1,
    kDegenerate = 2,
    kFacingView = 4,
    kShadowMask = 8,
    kShadow = 16,
};

struct Vertex
{
    s32 x = 0, y = 0;
    s32 r = 0, g = 0, b = 0;
    s16 s = 0, t = 0;
};

struct Polygon
{
    u32 numVertices = 0;
    u16 vertices[10] {};
    s32 z[10] {};
    s32 w[10] {};
    u32 attr = 0, texParam = 0, texPalette = 0;
    u32 flags = 0;
    u32 vTop = 0, vBottom = 0;
    s32 yTop = 0, yBottom = 0;
};

struct Scene
{
    u32 flags = 0;
    u32 dispCnt = 0, alphaRef = 0;
    u32 fogColor = 0, fogOffset = 0, fogShift = 0;
    u32 clearAttr1 = 0x3F000000, clearAttr2 = 0x7FFF;
    u32 xPos = 0;
    u16 toon[32] {};
    u16 edge[8] {};
    u8 fogDensity[34] {};
    std::vector<Vertex> vertices;
    std::vector<Polygon> polygons; // in drawing order
    std::vector<u8> texels, palettes;
};

// What the reference produced for one frame: both layers of the three buffers and the
// scrolled lines.
struct Picture
{
    std::vector<u32> color[2], depth[2], attr[2];
    std::vector<u32> lines;
};

// Writes files `<prefix>.<n>.r3d` of at most kFramesPerFile frames.
class VectorWriter
{
public:
    explicit VectorWriter(std::string prefix) : Prefix(std::move(prefix)) {}
    ~VectorWriter() { Close(); }
    // True when the next frame starts a file, so the renderer must start fresh.
    bool StartsFile() const { return File == nullptr; }
    bool Write(const Scene& scene, const Picture& picture);
    bool Close();

private:
    std::string Prefix;
    std::FILE* File = nullptr;
    int Index = 0;
    u32 Frames = 0;
};

bool ReadVectors(const std::string& path, std::vector<Scene>& scenes);
}
