// SPDX-License-Identifier: GPL-3.0-or-later
#include "state.h"

#include <algorithm>
#include <cstdlib>

#include "peek.h"

namespace r2dvec
{
namespace
{
// Every field a vector holds, in file order (the order of GPU2D.h).
template <typename Engine, typename Visit>
void EachField(Engine& e, Visit&& v)
{
    v(e.Num); v(e.Enabled);
    v(e.DispCnt); v(e.DispCntLatch); v(e.LayerEnable); v(e.OBJEnable); v(e.ForcedBlank);
    v(e.BGCnt); v(e.BGXPos); v(e.BGYPos);
    v(e.BGXRef); v(e.BGYRef); v(e.BGXRefInternal); v(e.BGYRefInternal);
    v(e.BGXRefReload); v(e.BGYRefReload);
    v(e.BGRotA); v(e.BGRotB); v(e.BGRotC); v(e.BGRotD);
    v(e.Win0Coords); v(e.Win1Coords); v(e.WinCnt); v(e.Win0Active); v(e.Win1Active);
    v(e.BGMosaicSize); v(e.OBJMosaicSize); v(e.BGMosaicY); v(e.BGMosaicYMax); v(e.OBJMosaicY);
    v(e.BGMosaicLatch); v(e.OBJMosaicLatch); v(e.BGMosaicLine); v(e.OBJMosaicLine);
    v(e.BlendCnt); v(e.BlendAlpha); v(e.EVA); v(e.EVB); v(e.EVY);
}
}

void PutState(Blob& out, const melonDS::GPU2D& engine)
{
    EachField(engine, [&](const auto& field) { out.Put(&field, sizeof(field)); });
}

void GetState(Reader& in, melonDS::GPU2D& engine)
{
    EachField(engine, [&](auto& field) { in.Copy(&field, sizeof(field)); });
}

void PutSprites(Blob& out, melonDS::SoftRenderer2D& renderer)
{
    auto& line = renderer.*Access(peek::ObjLine{});
    auto& window = renderer.*Access(peek::ObjWindow{});
    bool any = std::any_of(line, line + 256, [](u32 v) { return v != 0; })
            || std::any_of(window, window + 256, [](u8 v) { return v != 0; });
    out.Put<u8>(any);
    if (any)
    {
        out.Put(line, sizeof(line));
        out.Put(window, sizeof(window));
    }
    out.Put<u32>(renderer.*Access(peek::NumSprites{}));
}

void GetSprites(Reader& in, melonDS::SoftRenderer2D& renderer)
{
    auto& line = renderer.*Access(peek::ObjLine{});
    auto& window = renderer.*Access(peek::ObjWindow{});
    if (in.Get<u8>())
    {
        in.Copy(line, sizeof(line));
        in.Copy(window, sizeof(window));
    }
    else
    {
        std::fill(line, line + 256, 0);
        std::fill(window, window + 256, 0);
    }
    renderer.*Access(peek::NumSprites{}) = in.Get<u32>();
}

u8* Memory(melonDS::GPU& gpu, Region region, u32 offset)
{
    switch (region)
    {
    case BgA: return gpu.VRAMFlat_ABG + offset;
    case ObjA: return gpu.VRAMFlat_AOBJ + offset;
    case BgExtPalA: return gpu.VRAMFlat_ABGExtPal + offset;
    case ObjExtPalA: return gpu.VRAMFlat_AOBJExtPal + offset;
    case BgB: return gpu.VRAMFlat_BBG + offset;
    case ObjB: return gpu.VRAMFlat_BOBJ + offset;
    case BgExtPalB: return gpu.VRAMFlat_BBGExtPal + offset;
    case ObjExtPalB: return gpu.VRAMFlat_BOBJExtPal + offset;
    case Palette: return gpu.Palette + offset;
    case Oam: return gpu.OAM + offset;
    case Fifo: return reinterpret_cast<u8*>(gpu.DispFIFOBuffer) + offset;
    case Lcdc: return gpu.VRAM[offset >> 17] + (offset & 0x1FFFF);
    default:
        fprintf(stderr, "r2dvec: region %d is not core memory\n", region);
        exit(1);
    }
}

void Apply(melonDS::GPU& gpu, melonDS::GPU2D& engine, StepOp op, u16 addr, u32 value)
{
    switch (op)
    {
    case Write8: engine.Write8(addr, value); return;
    case Write16: engine.Write16(addr, value); return;
    case Write32: engine.Write32(addr, value); return;
    case Windows: gpu.VCount = value; engine.UpdateWindows(value); return;
    case PreDraw: gpu.VCount = value; engine.UpdateRegistersPreDraw(value == 262); return;
    case PostDraw: gpu.VCount = value; engine.UpdateRegistersPostDraw(value == 262); return;
    }
}

}
