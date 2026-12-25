// SPDX-License-Identifier: GPL-3.0-or-later
#include "constructed.h"

#include <algorithm>
#include <cmath>

#include "reference.h"

namespace r3dvec
{
namespace
{
constexpr u32 kDispTexture = 0x1, kDispHighlight = 0x2, kDispAlphaTest = 0x4, kDispBlend = 0x8,
              kDispAntialias = 0x10, kDispEdgeMark = 0x20, kDispFogAlphaOnly = 0x40,
              kDispFog = 0x80, kDispClearBitmap = 0x4000;
constexpr u32 kModeModulate = 0, kModeToon = 2, kModeShadow = 3;
constexpr u32 kAttrDepthWrite = 1u << 11, kAttrDepthEqual = 1u << 14, kAttrFog = 1u << 15;

struct Random
{
    u64 state;
    u32 Next()
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return u32(state >> 16);
    }
    u32 Below(u32 n) { return Next() % n; }
    s32 Between(s32 lo, s32 hi) { return lo + s32(Below(u32(hi - lo) + 1)); }
    bool Chance(u32 percent) { return Below(100) < percent; }
};

struct Point { s32 x, y; };
using Outline = std::vector<Point>;

// Points on an ellipse at rising angles: clockwise on screen, which the renderer
// walks as a polygon that does not face the view.
Outline Convex(Random& rng, Point center, s32 rx, s32 ry, int corners)
{
    std::vector<u32> angles;
    for (int i = 0; i < corners; i++) angles.push_back(rng.Below(3600));
    std::sort(angles.begin(), angles.end());
    Outline out;
    for (u32 a : angles)
    {
        const double rad = a * 3.14159265358979 / 1800;
        out.push_back({std::clamp(center.x + s32(std::lround(rx * std::cos(rad))), 0, 511),
                       std::clamp(center.y + s32(std::lround(ry * std::sin(rad))), 0, 192)});
    }
    return out;
}

Outline Rectangle(s32 x0, s32 y0, s32 x1, s32 y1)
{
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

Point OnScreen(Random& rng) { return {rng.Between(0, 256), rng.Between(0, 192)}; }

Outline AnyOutline(Random& rng)
{
    const Point c = OnScreen(rng);
    switch (rng.Below(12))
    {
    case 0: { // axis-aligned: vertical and horizontal edges
        const s32 x = c.x, y = std::min(c.y, 191);
        return Rectangle(x, y, std::min(x + rng.Between(0, 60), 256),
                         std::min(y + rng.Between(0, 40), 192));
    }
    case 1: { // sliver with X-major edges
        const s32 dx = rng.Between(-200, 200), dy = rng.Between(0, 12);
        const s32 x1 = std::clamp(c.x + dx, 0, 256), y1 = std::min(c.y + dy, 192);
        return {c, {x1, y1}, {std::clamp(x1 + rng.Between(-30, 30), 0, 256),
                              std::min(y1 + rng.Between(0, 6), 192)}};
    }
    case 2: { // any order, often concave or crossing
        Outline out;
        for (int n = rng.Between(3, 10); n; n--)
            out.push_back({std::clamp(c.x + rng.Between(-50, 50), 0, 256),
                           std::clamp(c.y + rng.Between(-50, 50), 0, 192)});
        return out;
    }
    case 3: { // zero height
        Outline out;
        const s32 y = std::min(c.y, 191);
        for (int n = rng.Between(3, 5); n; n--)
            out.push_back({std::clamp(c.x + rng.Between(-40, 40), 0, 256), y});
        return out;
    }
    case 4: // a few pixels, or none
        return Convex(rng, c, rng.Between(0, 2), rng.Between(0, 2), rng.Between(3, 4));
    case 5: // two vertices: a line
        return {c, {std::clamp(c.x + rng.Between(-60, 60), 0, 256),
                    std::clamp(c.y + rng.Between(-60, 60), 0, 192)}};
    default:
        return Convex(rng, c, rng.Between(2, 90), rng.Between(2, 70), rng.Between(3, 8));
    }
}

struct Look
{
    u32 attr = 31 << 16;
    u32 texParam = 0, texPalette = 0;
    bool wBuffer = false;
    bool facingView = false;
    s32 depth = 0x800000; // Z around this value, or W when W-buffering
    u32 depthSpread = 0;
};

u32 Attr(u32 mode, u32 alpha, u32 polygonId)
{
    return (mode << 4) | (alpha << 16) | (polygonId << 24) | 0xC0;
}

u32 AnyColor(Random& rng)
{
    const u32 c = rng.Chance(10) ? 0 : rng.Below(32);
    return c ? c * 16 + 15 : 0;
}

void Add(Scene& scene, Random& rng, const Outline& outline, const Look& look)
{
    // polygon and vertex RAM are full: the hardware drops the polygon
    if (scene.polygons.size() >= 2048 || scene.vertices.size() + outline.size() > 6144) return;

    Polygon g;
    g.numVertices = outline.size();
    g.attr = look.attr;
    g.texParam = look.texParam;
    g.texPalette = look.texPalette;

    const u32 format = (look.texParam >> 26) & 7;
    const s32 reach = std::min<s32>((8 << ((look.texParam >> 20) & 7)) * 32, 32767);
    const u32 flat[3] = {AnyColor(rng), AnyColor(rng), AnyColor(rng)};
    const bool gouraud = rng.Chance(75);

    // W before normalisation: equal values take the renderer's linear path
    const u32 wKind = rng.Below(6);
    const u32 wFlat = (wKind == 0) ? u32(rng.Between(1, 511)) << 7 : u32(rng.Between(1, 0xFFFF));
    u32 rawW[10] {};
    u32 wBits = 0;
    for (u32 i = 0; i < g.numVertices; i++)
    {
        u32 w;
        if (look.wBuffer)
            w = u32(std::max(1, look.depth + s32(rng.Below(look.depthSpread + 1))));
        else if (wKind < 2)
            w = wFlat;
        else if (wKind == 2)
            w = 1 + rng.Below(16);
        else
            w = 1 + rng.Below(0xFFFFFF >> rng.Below(12));
        if (rng.Below(2000) == 0) w = 0;
        rawW[i] = w & 0xFFFFFF;
        u32 bits = 0;
        while ((rawW[i] >> bits) && bits < 32) bits += 4;
        wBits = std::max(wBits, bits);
    }

    g.yTop = 192;
    s32 xBottom = 0;
    for (u32 i = 0; i < g.numVertices; i++)
    {
        Vertex v;
        v.x = outline[i].x;
        v.y = outline[i].y;
        v.r = gouraud ? AnyColor(rng) : flat[0];
        v.g = gouraud ? AnyColor(rng) : flat[1];
        v.b = gouraud ? AnyColor(rng) : flat[2];
        v.s = format && rng.Chance(95) ? s16(rng.Between(-reach, reach)) : s16(rng.Next());
        v.t = format && rng.Chance(95) ? s16(rng.Between(-reach, reach)) : s16(rng.Next());
        g.vertices[i] = scene.vertices.size();
        scene.vertices.push_back(v);

        if (v.y < g.yTop) { g.yTop = v.y; g.vTop = i; }
        if (v.y > g.yBottom || (v.y == g.yBottom && v.x > xBottom))
        {
            g.yBottom = v.y;
            xBottom = v.x;
            g.vBottom = i;
        }

        const u32 w = rawW[i];
        const u32 normalised = wBits < 16 ? w << (16 - wBits) : w >> (wBits - 16);
        g.w[i] = normalised;
        s32 z = wBits < 16 ? normalised >> (16 - wBits) : normalised << (wBits - 16);
        if (!look.wBuffer) z = look.depth + s32(rng.Below(look.depthSpread + 1));
        g.z[i] = std::clamp(z, 0, 0xFFFFFF);
        if (!w) g.flags |= kDegenerate;
    }
    if (g.yBottom > 192) g.flags |= kDegenerate;

    if (look.wBuffer) g.flags |= kWBuffer;
    if (look.facingView) g.flags |= kFacingView;
    if ((g.attr & 0x3F000030) == 0x30) g.flags |= kShadowMask;
    else if ((g.attr & 0x30) == 0x30) g.flags |= kShadow;
    scene.polygons.push_back(g);
}

bool Translucent(const Polygon& g)
{
    const u32 format = (g.texParam >> 26) & 7, alpha = (g.attr >> 16) & 0x1F;
    return format == 1 || format == 6 || (alpha > 0 && alpha < 31);
}

// The order of the render list: opaque first, then by bottom and top line.
void SortLikeVBlank(Scene& scene, bool translucentToo)
{
    auto opaqueEnd = std::stable_partition(scene.polygons.begin(), scene.polygons.end(),
                                           [](const Polygon& g) { return !Translucent(g); });
    std::stable_sort(scene.polygons.begin(), translucentToo ? scene.polygons.end() : opaqueEnd,
                     [](const Polygon& a, const Polygon& b)
                     {
                         auto key = [](const Polygon& g)
                         {
                             return (u32(Translucent(g)) << 16) | u32(g.yBottom << 8) | u32(g.yTop);
                         };
                         return key(a) < key(b);
                     });
}

u32 AnyTexture(Random& rng)
{
    const u32 size = rng.Chance(80) ? rng.Below(4) : rng.Below(8);
    const u32 height = rng.Chance(80) ? rng.Below(4) : rng.Below(8);
    return rng.Below(0x10000) | (rng.Below(16) << 16) | (size << 20) | (height << 23)
           | (u32(rng.Between(1, 7)) << 26) | (rng.Below(2) << 29);
}

u32 AnyAlpha(Random& rng)
{
    const u32 kind = rng.Below(100);
    if (kind < 60) return 31;
    if (kind < 88) return rng.Between(1, 30);
    return 0;
}

Look AnyLook(Random& rng, bool wBuffer)
{
    Look look;
    const u32 id = rng.Chance(50) ? rng.Below(4) : rng.Below(64);
    look.attr = Attr(rng.Below(4), AnyAlpha(rng), id);
    if (rng.Chance(10)) look.attr |= kAttrDepthEqual;
    if (rng.Chance(50)) look.attr |= kAttrDepthWrite;
    if (rng.Chance(60)) look.attr |= kAttrFog;
    if (rng.Chance(60))
    {
        look.texParam = AnyTexture(rng);
        look.texPalette = rng.Below(0x2000);
    }
    look.wBuffer = wBuffer;
    look.facingView = rng.Chance(12);
    look.depth = rng.Between(0, wBuffer ? 0xFFFF : 0xFFFFFF);
    look.depthSpread = rng.Chance(30) ? 0 : (wBuffer ? rng.Below(0x8000) : rng.Below(0x200000));
    return look;
}

void AnyRegisters(Random& rng, Scene& s)
{
    s.dispCnt = 0;
    const struct { u32 bit, percent; } bits[] = {
        {kDispTexture, 85}, {kDispHighlight, 50}, {kDispAlphaTest, 30}, {kDispBlend, 70},
        {kDispAntialias, 40}, {kDispEdgeMark, 40}, {kDispFogAlphaOnly, 20}, {kDispFog, 40},
        {kDispClearBitmap, 5},
    };
    for (const auto& b : bits)
        if (rng.Chance(b.percent)) s.dispCnt |= b.bit;
    s.fogShift = rng.Chance(80) ? rng.Below(11) : rng.Below(16);
    s.dispCnt |= s.fogShift << 8;
    s.alphaRef = (s.dispCnt & kDispAlphaTest) ? rng.Below(32) : 0;
    for (u16& c : s.toon) c = rng.Next() & 0x7FFF;
    for (u16& c : s.edge) c = rng.Next() & 0x7FFF;
    s.fogColor = rng.Next() & 0x001F7FFF;
    s.fogOffset = (rng.Chance(70) ? rng.Below(0x4000) : rng.Below(0x8000)) * 0x200;
    u32 density = rng.Below(64);
    for (int i = 1; i <= 32; i++)
    {
        density = rng.Chance(85) ? std::min<u32>(127, density + rng.Below(8)) : rng.Below(128);
        s.fogDensity[i] = density;
    }
    s.fogDensity[0] = s.fogDensity[1];
    s.fogDensity[33] = s.fogDensity[32];
    s.clearAttr1 = rng.Next() & 0x3F1FFFFF;
    const u32 clearDepth = rng.Chance(60) ? 0x7FFF : rng.Below(0x8000);
    s.clearAttr2 = clearDepth | (rng.Next() & 0xFFFF0000);
    s.xPos = rng.Chance(85) ? 0 : rng.Below(512);
}

void Mixed(Random& rng, Scene& s, int count)
{
    const bool wBuffer = rng.Chance(40);
    for (int i = 0; i < count; i++) Add(s, rng, AnyOutline(rng), AnyLook(rng, wBuffer));
    SortLikeVBlank(s, rng.Chance(60));
}

// Masks and the shadows drawn through them, over an opaque ground.
void Shadows(Random& rng, Scene& s)
{
    const bool wBuffer = rng.Chance(40);
    s.dispCnt |= kDispBlend;
    if (rng.Chance(50)) s.alphaRef = 0;
    auto ground = [&](u32 alpha)
    {
        Look look = AnyLook(rng, wBuffer);
        look.attr = Attr(kModeModulate, alpha, rng.Below(6)) | (rng.Below(2) * kAttrFog);
        look.depth = wBuffer ? rng.Between(0x2000, 0xC000) : rng.Between(0x400000, 0xC00000);
        Add(s, rng, Convex(rng, OnScreen(rng), rng.Between(20, 120), rng.Between(20, 90), 4), look);
    };
    for (int i = rng.Between(4, 12); i; i--) ground(31);
    for (int group = rng.Between(1, 6); group; group--)
    {
        const Point at = OnScreen(rng);
        auto volume = [&](u32 id, u32 alpha)
        {
            Look look = AnyLook(rng, wBuffer);
            look.attr = Attr(kModeShadow, alpha, id) | (look.attr & (kAttrDepthWrite | kAttrFog));
            look.depth = wBuffer ? rng.Between(0x1000, 0xE000) : rng.Between(0x200000, 0xE00000);
            const Outline shape = rng.Chance(80)
                ? Convex(rng, at, rng.Between(5, 60), rng.Between(5, 50), rng.Between(3, 6))
                : AnyOutline(rng);
            Add(s, rng, shape, look);
        };
        if (rng.Chance(85))
            for (int i = rng.Between(1, 3); i; i--) volume(0, AnyAlpha(rng));
        for (int i = rng.Between(1, 3); i; i--) volume(rng.Between(1, 7), rng.Between(1, 31));
        if (rng.Chance(30)) ground(rng.Between(1, 30));
    }
}

// Each polygon again at the same or nearly the same depth.
void EqualDepth(Random& rng, Scene& s)
{
    const bool wBuffer = rng.Chance(50);
    const s32 edge = wBuffer ? 0xFF : 0x200;
    for (int i = rng.Between(5, 20); i; i--)
    {
        const Outline shape = Convex(rng, OnScreen(rng), rng.Between(5, 70), rng.Between(5, 60), 4);
        Look look = AnyLook(rng, wBuffer);
        look.attr = Attr(kModeModulate, rng.Chance(75) ? 31 : rng.Between(1, 30), rng.Below(8));
        look.texParam = 0;
        look.depth = wBuffer ? rng.Between(0x8000, 0xE000) : rng.Between(0x1000, 0xF00000);
        look.depthSpread = 0;
        const bool base = rng.Chance(50);
        look.facingView = base;
        Add(s, rng, shape, look);
        for (int again = rng.Between(1, 3); again; again--)
        {
            Look over = look;
            over.attr = Attr(kModeModulate, rng.Chance(70) ? 31 : rng.Between(1, 30), rng.Below(8));
            if (rng.Chance(65)) over.attr |= kAttrDepthEqual;
            over.facingView = rng.Chance(50);
            const s32 offsets[] = {0, edge, -edge, edge + 1, -edge - 1, edge - 1, 1, -1};
            over.depth += offsets[rng.Below(8)];
            Add(s, rng, shape, over);
        }
    }
}

// Many small polygons with every final pass switched on.
void Outlines(Random& rng, Scene& s)
{
    const bool wBuffer = rng.Chance(30);
    s.dispCnt |= kDispEdgeMark;
    if (rng.Chance(75)) s.dispCnt |= kDispAntialias;
    if (rng.Chance(60)) s.dispCnt |= kDispFog;
    for (int i = rng.Between(10, 80); i; i--)
    {
        Look look = AnyLook(rng, wBuffer);
        look.attr &= ~kAttrDepthEqual;
        if (rng.Chance(70)) look.attr = (look.attr & ~(0x1Fu << 16)) | (31 << 16);
        if (rng.Chance(30)) look.facingView = !look.facingView;
        const auto corners = Convex(rng, OnScreen(rng), rng.Between(2, 45), rng.Between(2, 35),
                                    rng.Between(3, 6));
        Add(s, rng, corners, look);
    }
    SortLikeVBlank(s, true);
}

// Vertices anywhere in the 9-bit by 8-bit range, in any order.
void Extremes(Random& rng, Scene& s)
{
    const bool wBuffer = rng.Chance(50);
    for (int i = rng.Between(1, 30); i; i--)
    {
        Outline shape;
        const s32 maxY = rng.Chance(80) ? 192 : 255;
        for (int n = rng.Between(2, 10); n; n--)
            shape.push_back({rng.Chance(20) ? (rng.Chance(50) ? 0 : 511) : rng.Between(0, 511),
                             rng.Chance(20) ? (rng.Chance(50) ? 0 : maxY) : rng.Between(0, maxY)});
        Look look = AnyLook(rng, wBuffer);
        if (rng.Chance(20)) look.depth = wBuffer ? 0xFFFFFF : (rng.Chance(50) ? 0 : 0xFFFFFF);
        Add(s, rng, shape, look);
    }
}

// Every texture format with each way of wrapping, large on screen.
void Textures(Random& rng, Scene& s)
{
    s.dispCnt |= kDispTexture;
    const bool wBuffer = rng.Chance(30);
    for (int row = 0; row < 4; row++)
    {
        for (int column = 0; column < 4; column++)
        {
            Look look = AnyLook(rng, wBuffer);
            const u32 format = 1 + ((row * 4 + column + rng.Below(7)) % 7);
            look.texParam = (AnyTexture(rng) & ~(7u << 26)) | (format << 26);
            look.texPalette = rng.Below(0x2000);
            look.attr = Attr(rng.Chance(30) ? kModeToon : rng.Below(2),
                             rng.Chance(70) ? 31 : rng.Between(1, 30), rng.Below(64));
            const s32 x = column * 64, y = row * 48;
            Add(s, rng, Rectangle(x, y, x + rng.Between(30, 64), y + rng.Between(20, 48)), look);
        }
    }
}

// Three frames in a row: one that ends in a mask polygon, one that is not wanted and has
// none, and one that starts with a mask and then shows the stencil through a shadow. Only
// a skipped frame that draws something ends the first frame's run of masks, so that the
// last one clears the stencil. `kind` selects what the skipped frame holds.
void StencilCarry(Random& rng, Scene& s, int step, int kind)
{
    s.alphaRef = 0;
    auto rectangle = [&](u32 attr, s32 right, s32 depth)
    {
        Look look;
        look.attr = attr;
        look.depth = depth;
        Add(s, rng, Rectangle(0, 0, right, 192), look);
    };
    const u32 mask = Attr(kModeShadow, rng.Between(1, 31), 0);
    switch (step)
    {
    case 0:
        rectangle(mask, 256, 0xFFFFFF); // behind the clear plane, so every bit is set
        break;
    case 1:
        s.flags |= kFrameSkipped;
        if (kind == 0) break;
        rectangle(Attr(kModeModulate, 31, 1), rng.Between(1, 256), 0x800000);
        if (kind == 1) s.polygons.back().flags |= kDegenerate;
        if (kind == 2)
        {
            for (Vertex& v : s.vertices) v.y = 192;
            s.polygons.back().yTop = 192;
        }
        break;
    default:
        rectangle(mask, rng.Between(1, 200), 0xFFFFFF);
        rectangle(Attr(kModeModulate, 31, 1), 256, 0x800000);
        rectangle(Attr(kModeShadow, rng.Between(1, 30), 5), 256, 0x400000);
        break;
    }
}

// Four frames in a row that carry the lower layer of a skipped frame to the screen. The
// second is not wanted. It puts a near ground under the edges of a shape. The third draws
// the shape without antialiasing, which leaves that ground, and sets the stencil by it.
// The last blends the shape's edges with a shadow that reads the stencil.
void LowerLayerCarry(Random& rng, Scene& s, int step)
{
    s.alphaRef = 0;
    s.clearAttr1 = 0x3F1F7FFF;
    s.clearAttr2 = 0x7FFF;
    s.dispCnt &= ~(kDispAlphaTest | kDispClearBitmap | kDispFog | kDispEdgeMark);
    s.dispCnt |= kDispAntialias | kDispBlend;
    const Outline slanted = {{60, 0}, {200, 0}, {230, 192}, {40, 192}};
    auto add = [&](const Outline& outline, u32 attr, s32 depth)
    {
        Look look;
        look.attr = attr;
        look.depth = depth;
        Add(s, rng, outline, look);
    };
    const Outline screen = Rectangle(0, 0, 256, 192);
    switch (step)
    {
    case 0:
        add(slanted, Attr(kModeModulate, 31, 1), 0x80000);
        break;
    case 1:
        s.flags |= kFrameSkipped;
        add(screen, Attr(kModeModulate, 31, 2), 0x100000);
        add(slanted, Attr(kModeModulate, 31, 1), 0x80000);
        break;
    case 2:
        s.dispCnt &= ~kDispAntialias;
        add(slanted, Attr(kModeModulate, 31, 1), 0x80000);
        add(screen, Attr(kModeShadow, 31, 0), 0x800000);
        break;
    default:
        s.flags |= kFrameInexact;
        add(slanted, Attr(kModeModulate, 31, 1), 0x800000);
        add(screen, Attr(kModeShadow, 15, 5), 0x400000);
        break;
    }
}

// As many triangles as polygon RAM holds, none of which the renderer leaves out. They fill
// vertex RAM exactly. The last one lies in front of the others.
void Crowd(Random& rng, Scene& s)
{
    const bool wBuffer = rng.Chance(40);
    while (s.polygons.size() < 2047)
    {
        Add(s, rng, Convex(rng, OnScreen(rng), rng.Between(1, 40), rng.Between(1, 30), 3),
            AnyLook(rng, wBuffer));
        const Polygon& g = s.polygons.back();
        if ((g.flags & kDegenerate) || g.yTop >= 192)
        {
            s.polygons.pop_back();
            s.vertices.resize(s.vertices.size() - 3);
        }
    }
    Look last;
    last.attr = Attr(kModeModulate, 31, 1);
    last.wBuffer = wBuffer;
    last.depth = 1;
    Add(s, rng, {{100, 50}, {150, 50}, {100, 100}}, last);
}

constexpr int kKinds = 8;

Scene Compose(Random& rng, int frame)
{
    Scene s;
    AnyRegisters(rng, s);
    if (frame % 32 >= 29)
    {
        StencilCarry(rng, s, frame % 32 - 29, frame / 32 % 4);
        return s;
    }
    if (frame % 32 >= 25)
    {
        LowerLayerCarry(rng, s, frame % 32 - 25);
        return s;
    }
    if (frame == kKinds)
    {
        Crowd(rng, s);
        return s;
    }
    switch (frame % kKinds)
    {
    case 0: Mixed(rng, s, rng.Between(0, 100)); break;
    case 1: Shadows(rng, s); break;
    case 2: EqualDepth(rng, s); break;
    case 3: Outlines(rng, s); break;
    case 4: Extremes(rng, s); break;
    case 5: Textures(rng, s); break;
    case 6:
        s.dispCnt |= kDispClearBitmap;
        Mixed(rng, s, rng.Between(0, 8));
        break;
    case 7: // the stencil carries over frames whose picture is not wanted
        if (rng.Chance(60)) s.flags |= kFrameSkipped;
        Shadows(rng, s);
        break;
    }
    return s;
}

void FillTextures(Random& rng, Scene& s)
{
    s.flags |= kFrameHasTextures;
    s.texels.resize(kTextureBytes);
    s.palettes.resize(kTexPalBytes);
    for (std::vector<u8>* memory : {&s.texels, &s.palettes})
    {
        for (size_t at = 0; at < memory->size(); at += 4)
        {
            const u32 word = rng.Next();
            for (int i = 0; i < 4; i++) (*memory)[at + i] = u8(word >> (8 * i));
        }
    }
}
}

bool WriteConstructed(const std::string& prefix, int frames, u64 seed)
{
    Random rng {seed * 0x9E3779B97F4A7C15ull + 1};
    Reference reference;
    VectorWriter writer(prefix);
    Picture picture;
    for (int frame = 0; frame < frames; frame++)
    {
        Scene s = Compose(rng, frame);
        if (writer.StartsFile())
        {
            reference.Reset();
            FillTextures(rng, s);
        }
        else if (rng.Below(20) == 0)
        {
            FillTextures(rng, s);
        }
        reference.Load(s);
        reference.Render();
        reference.Read(picture);
        if (!writer.Write(s, picture)) return false;
    }
    return writer.Close();
}
}
