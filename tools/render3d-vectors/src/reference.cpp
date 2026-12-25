// SPDX-License-Identifier: GPL-3.0-or-later
#include "reference.h"

#include <cstring>

#include "GPU.h"
#include "GPU3D_Soft.h"
#include "GPU_Soft.h"
#include "NDS.h"

using melonDS::SoftRenderer3D;

namespace r3dvec
{
namespace
{
// The buffers are private. Naming a private member in an explicit template
// instantiation is allowed, and hands out its member pointer.
template <typename Tag, typename Tag::type Member> struct Expose
{
    friend typename Tag::type Get(Tag) { return Member; }
};
constexpr int kStride = 258;
constexpr int kLayer = kStride * 194;
using Buffer = u32 (SoftRenderer3D::*)[kLayer * 2];
struct ColorTag { using type = Buffer; friend type Get(ColorTag); };
struct DepthTag { using type = Buffer; friend type Get(DepthTag); };
struct AttrTag { using type = Buffer; friend type Get(AttrTag); };
template struct Expose<ColorTag, &SoftRenderer3D::ColorBuffer>;
template struct Expose<DepthTag, &SoftRenderer3D::DepthBuffer>;
template struct Expose<AttrTag, &SoftRenderer3D::AttrBuffer>;
}

Reference::Reference()
    : Console(std::make_unique<melonDS::NDS>()),
      Vertices(std::make_unique<melonDS::Vertex[]>(6144)),
      Polygons(std::make_unique<melonDS::Polygon[]>(2048))
{
    Reset();
    // The first frame takes all texture VRAM as changed and copies it over the flat
    // arrays, so that happens now, before a scene is in them.
    Load(Scene {});
    Render();
    Reset();
}

Reference::~Reference() = default;

void Reference::Reset()
{
    auto& parent = static_cast<melonDS::SoftRenderer&>(Console->GPU.GetRenderer());
    Renderer = std::make_unique<SoftRenderer3D>(Console->GPU.GPU3D, parent);
    static_cast<melonDS::Renderer3D&>(*Renderer).Reset();
}

void Reference::Load(const Scene& s)
{
    melonDS::GPU3D& gpu3d = Console->GPU.GPU3D;
    gpu3d.RenderDispCnt = s.dispCnt;
    gpu3d.RenderAlphaRef = s.alphaRef;
    std::memcpy(gpu3d.RenderToonTable, s.toon, sizeof s.toon);
    std::memcpy(gpu3d.RenderEdgeTable, s.edge, sizeof s.edge);
    gpu3d.RenderFogColor = s.fogColor;
    gpu3d.RenderFogOffset = s.fogOffset;
    gpu3d.RenderFogShift = s.fogShift;
    std::memcpy(gpu3d.RenderFogDensityTable, s.fogDensity, sizeof s.fogDensity);
    gpu3d.RenderClearAttr1 = s.clearAttr1;
    gpu3d.RenderClearAttr2 = s.clearAttr2;
    gpu3d.RenderXPos = s.xPos & 0x1FF;
    gpu3d.RenderFrameIdentical = false;

    for (size_t i = 0; i < s.vertices.size(); i++)
    {
        const Vertex& from = s.vertices[i];
        melonDS::Vertex& to = Vertices[i];
        to.FinalPosition[0] = from.x;
        to.FinalPosition[1] = from.y;
        to.FinalColor[0] = from.r;
        to.FinalColor[1] = from.g;
        to.FinalColor[2] = from.b;
        to.TexCoords[0] = from.s;
        to.TexCoords[1] = from.t;
    }
    for (size_t i = 0; i < s.polygons.size(); i++)
    {
        const Polygon& from = s.polygons[i];
        melonDS::Polygon& to = Polygons[i];
        to = melonDS::Polygon {};
        to.NumVertices = from.numVertices;
        for (u32 v = 0; v < from.numVertices; v++)
        {
            to.Vertices[v] = &Vertices[from.vertices[v]];
            to.FinalZ[v] = from.z[v];
            to.FinalW[v] = from.w[v];
        }
        to.Attr = from.attr;
        to.TexParam = from.texParam;
        to.TexPalette = from.texPalette;
        to.WBuffer = from.flags & kWBuffer;
        to.Degenerate = from.flags & kDegenerate;
        to.FacingView = from.flags & kFacingView;
        to.IsShadowMask = from.flags & kShadowMask;
        to.IsShadow = from.flags & kShadow;
        to.VTop = from.vTop;
        to.VBottom = from.vBottom;
        to.YTop = from.yTop;
        to.YBottom = from.yBottom;
        gpu3d.RenderPolygonRAM[i] = &to;
    }
    gpu3d.RenderNumPolygons = s.polygons.size();

    if (s.flags & kFrameHasTextures)
    {
        std::memcpy(Console->GPU.VRAMFlat_Texture, s.texels.data(), kTextureBytes);
        std::memcpy(Console->GPU.VRAMFlat_TexPal, s.palettes.data(), kTexPalBytes);
    }
}

void Reference::Render()
{
    static_cast<melonDS::Renderer3D&>(*Renderer).RenderFrame();
}

void Reference::Read(Picture& p)
{
    SoftRenderer3D& r = *Renderer;
    const u32* color = r.*Get(ColorTag {});
    const u32* depth = r.*Get(DepthTag {});
    const u32* attr = r.*Get(AttrTag {});
    for (int layer = 0; layer < 2; layer++)
    {
        p.color[layer].resize(kScreenPixels);
        p.depth[layer].resize(kScreenPixels);
        p.attr[layer].resize(kScreenPixels);
        for (int y = 0; y < 192; y++)
        {
            const int from = layer * kLayer + (y + 1) * kStride + 1;
            std::memcpy(&p.color[layer][y * 256], &color[from], 1024);
            std::memcpy(&p.depth[layer][y * 256], &depth[from], 1024);
            std::memcpy(&p.attr[layer][y * 256], &attr[from], 1024);
        }
    }
    p.lines.resize(kScreenPixels);
    for (int y = 0; y < 192; y++)
        std::memcpy(&p.lines[y * 256], static_cast<melonDS::Renderer3D&>(r).GetLine(y), 1024);
}
}
