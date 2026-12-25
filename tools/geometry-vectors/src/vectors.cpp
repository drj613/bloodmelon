// SPDX-License-Identifier: GPL-3.0-or-later
#include "vectors.h"

#include <algorithm>

using melonDS::GPU3D;
using melonDS::Polygon;
using melonDS::Vertex;

namespace g3dvec
{
namespace
{
// One walk over the state for both directions, so the order is written once.
struct Writer
{
    std::vector<u32>& out;
    template <typename T> void operator()(T& value) { out.push_back(static_cast<u32>(value)); }
    template <typename T, size_t N> void operator()(T (&array)[N])
    {
        for (T& value : array) (*this)(value);
    }
};

struct Reader
{
    const u32* in;
    template <typename T> void operator()(T& value) { value = static_cast<T>(*in++); }
    template <typename T, size_t N> void operator()(T (&array)[N])
    {
        for (T& value : array) (*this)(value);
    }
};

template <typename V> void Counters(GPU3D& g, V& v)
{
    v(g.CycleCount); v(g.VertexPipeline); v(g.NormalPipeline); v(g.PolygonPipeline);
    v(g.VertexSlotCounter); v(g.VertexSlotsFree); v(g.GXStat);
    v(g.NumVertices); v(g.NumPolygons); v(g.NumOpaquePolygons);
    v(g.CurRAMBank); v(g.FlushRequest);
}

template <typename V> void Matrices(GPU3D& g, V& v)
{
    v(g.MatrixMode);
    v(g.ProjMatrix); v(g.PosMatrix); v(g.VecMatrix); v(g.TexMatrix); v(g.ClipMatrix);
    v(g.ClipMatrixDirty);
}

template <typename V> void Stacks(GPU3D& g, V& v)
{
    v(g.ProjMatrixStack); v(g.PosMatrixStack); v(g.VecMatrixStack); v(g.TexMatrixStack);
    v(g.ProjMatrixStackPointer); v(g.PosMatrixStackPointer); v(g.TexMatrixStackPointer);
}

template <typename V> void Attributes(GPU3D& g, V& v)
{
    v(g.Viewport); v(g.CurVertex); v(g.VertexColor); v(g.TexCoords); v(g.RawTexCoords);
    v(g.Normal); v(g.LightDirection); v(g.SpecRecip); v(g.LightColor);
    v(g.MatDiffuse); v(g.MatAmbient); v(g.MatSpecular); v(g.MatEmission);
    v(g.UseShininessTable); v(g.ShininessTable);
    v(g.PolygonAttr); v(g.CurPolygonAttr); v(g.TexParam); v(g.TexPalette);
    v(g.PosTestResult); v(g.VecTestResult);
}

template <typename V> void VertexFields(Vertex& vtx, V& v)
{
    v(vtx.Position); v(vtx.Color); v(vtx.TexCoords); v(vtx.Clipped);
    v(vtx.FinalPosition); v(vtx.FinalColor); v(vtx.HiresPosition);
}

// Everything of a polygon after its vertex pointers.
template <typename V> void PolygonFields(Polygon& p, V& v)
{
    v(p.NumVertices); v(p.FinalZ); v(p.FinalW); v(p.WBuffer);
    v(p.Attr); v(p.TexParam); v(p.TexPalette);
    v(p.Degenerate); v(p.FacingView); v(p.Translucent); v(p.IsShadowMask); v(p.IsShadow);
    v(p.Type); v(p.VTop); v(p.VBottom); v(p.YTop); v(p.YBottom); v(p.XTop); v(p.XBottom);
    v(p.SortKey);
}

template <typename V> void Assembly(GPU3D& g, V& v)
{
    v(g.PolygonMode); v(g.VertexNum); v(g.VertexNumInPoly); v(g.NumConsecutivePolygons);
}

template <typename V> void Pending(GPU3D& g, V& v)
{
    v(g.ExecParams); v(g.ExecParamCount); v(g.NumPushPopCommands); v(g.NumTestCommands);
    v(g.DispCnt); v(g.ZeroDotWLimit); v(g.FlushAttributes);
}

constexpr u32 kNone16 = 0xFFFF;

// Position[3] and the hi-res position of a vertex made by clipping: when W is 0 the
// reference never writes the hi-res position, and it holds whatever the stack held.
void MaskUndefined(std::vector<u32>& words, size_t at)
{
    const bool clipped = words[at + 9];
    const bool zeroW = words[at + 3] == 0;
    if (clipped && zeroW) words[at + 15] = words[at + 16] = 0;
}

void SaveAssembly(GPU3D& g, std::vector<u32>& out)
{
    Writer w{out};
    for (Vertex& v : g.TempVertexBuffer) SaveVertex(v, out);
    Assembly(g, w);
    out.push_back(g.LastStripPolygon ? PolygonIndex(g, g.LastStripPolygon) : 0xFFFFFFFF);
    Pending(g, w);
}
}

u32 Hash(const u32* words, size_t count)
{
    u32 h = 2166136261u;
    for (size_t i = 0; i < count; i++) h = (h ^ words[i]) * 16777619u;
    return h;
}

u32 ReadField(GPU3D& g, Field field)
{
    switch (field)
    {
    case kCycleCount: return g.CycleCount;
    case kGXStat: return g.GXStat;
    case kDispCnt: return g.DispCnt;
    case kZeroDotWLimit: return g.ZeroDotWLimit;
    case kProjStackPointer: return g.ProjMatrixStackPointer;
    case kTexStackPointer: return g.TexMatrixStackPointer;
    case kNumPushPop: return g.NumPushPopCommands;
    case kNumTest: return g.NumTestCommands;
    case kRenderCount: return g.RenderNumPolygons;
    case kFields: break;
    }
    return 0;
}

void WriteField(GPU3D& g, Field field, u32 value)
{
    switch (field)
    {
    case kCycleCount: g.CycleCount = value; break;
    case kGXStat: g.GXStat = value; break;
    case kDispCnt: g.DispCnt = value; break;
    case kZeroDotWLimit: g.ZeroDotWLimit = value; break;
    case kProjStackPointer: g.ProjMatrixStackPointer = value; break;
    case kTexStackPointer: g.TexMatrixStackPointer = value; break;
    case kNumPushPop: g.NumPushPopCommands = value; break;
    case kNumTest: g.NumTestCommands = value; break;
    case kRenderCount: g.RenderNumPolygons = value; break;
    case kFields: break;
    }
}

u32 PolygonIndex(GPU3D& g, const Polygon* p)
{
    return static_cast<u32>(p - &g.PolygonRAM[0]);
}

void SaveVertex(const Vertex& v, std::vector<u32>& out)
{
    const size_t at = out.size();
    Writer w{out};
    VertexFields(const_cast<Vertex&>(v), w);
    MaskUndefined(out, at);
}

void SavePolygon(GPU3D& g, const Polygon& p, std::vector<u32>& out)
{
    for (const Vertex* v : p.Vertices)
        out.push_back(v ? static_cast<u32>(v - &g.VertexRAM[0]) : kNone16);
    Writer w{out};
    PolygonFields(const_cast<Polygon&>(p), w);
}

void SaveState(GPU3D& g, std::vector<u32>& out)
{
    Writer w{out};
    Counters(g, w);
    Matrices(g, w);
    Stacks(g, w);
    Attributes(g, w);
    SaveAssembly(g, out);
    for (const Vertex& v : g.VertexRAM) SaveVertex(v, out);
    for (const Polygon& p : g.PolygonRAM) SavePolygon(g, p, out);
    for (const Polygon* p : g.RenderPolygonRAM) out.push_back(p ? PolygonIndex(g, p) : kNone16);
    out.push_back(g.RenderNumPolygons);
}

void LoadState(GPU3D& g, const u32* words)
{
    Reader r{words};
    Counters(g, r);
    Matrices(g, r);
    Stacks(g, r);
    Attributes(g, r);
    for (Vertex& v : g.TempVertexBuffer) VertexFields(v, r);
    Assembly(g, r);
    const u32 last = *r.in++;
    g.LastStripPolygon = last == 0xFFFFFFFF ? nullptr : &g.PolygonRAM[last];
    Pending(g, r);
    for (Vertex& v : g.VertexRAM) VertexFields(v, r);
    for (Polygon& p : g.PolygonRAM)
    {
        for (Vertex*& v : p.Vertices)
        {
            const u32 index = *r.in++;
            v = index == kNone16 ? nullptr : &g.VertexRAM[index];
        }
        PolygonFields(p, r);
    }
    for (Polygon*& p : g.RenderPolygonRAM)
    {
        const u32 index = *r.in++;
        p = index == kNone16 ? nullptr : &g.PolygonRAM[index];
    }
    g.RenderNumPolygons = *r.in++;
    g.CurVertexRAM = &g.VertexRAM[g.CurRAMBank ? 6144 : 0];
    g.CurPolygonRAM = &g.PolygonRAM[g.CurRAMBank ? 2048 : 0];
    g.GeometryEnabled = true;
    g.RenderingEnabled = true;
}

void SaveExpected(GPU3D& g, u32 vertices, u32 polygons, std::vector<u32>& out)
{
    static std::vector<u32> group;
    Writer all{out};
    Counters(g, all);

    const auto hashed = [&](auto save)
    {
        group.clear();
        Writer w{group};
        save(w);
        out.push_back(Hash(group.data(), group.size()));
    };
    hashed([&](Writer& w) { Matrices(g, w); });
    hashed([&](Writer& w) { Stacks(g, w); });
    hashed([&](Writer& w) { Attributes(g, w); });
    hashed([&](Writer&) { SaveAssembly(g, group); });
    hashed([&](Writer&)
    {
        for (u32 i = vertices; i < g.NumVertices; i++) SaveVertex(g.CurVertexRAM[i], group);
        for (u32 i = polygons; i < g.NumPolygons; i++) SavePolygon(g, g.CurPolygonRAM[i], group);
    });
}

bool WriteWords(const std::string& path, const std::vector<u32>& words)
{
    std::FILE* f = std::fopen(path.c_str(), "wb");
    bool ok = f && std::fwrite(words.data(), 4, words.size(), f) == words.size();
    if (f) ok = std::fclose(f) == 0 && ok;
    if (!ok) std::fprintf(stderr, "cannot write %s\n", path.c_str());
    return ok;
}

bool ReadWords(const std::string& path, std::vector<u32>& words)
{
    std::FILE* f = std::fopen(path.c_str(), "rb");
    long bytes = -1;
    if (f && std::fseek(f, 0, SEEK_END) == 0) bytes = std::ftell(f);
    bool ok = bytes >= 8 && std::fseek(f, 0, SEEK_SET) == 0;
    if (ok)
    {
        words.resize(bytes / 4);
        ok = std::fread(words.data(), 4, words.size(), f) == words.size()
             && words[0] == kMagic[0] && words[1] == kMagic[1];
    }
    if (f) std::fclose(f);
    if (!ok) std::fprintf(stderr, "%s: cannot read, or not a vector file\n", path.c_str());
    return ok;
}
}
