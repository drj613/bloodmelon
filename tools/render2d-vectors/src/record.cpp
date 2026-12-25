// SPDX-License-Identifier: GPL-3.0-or-later
#include "record.h"

#include <cstdlib>
#include <cstring>

#include "peek.h"
#include "state.h"

namespace r2dvec
{
using melonDS::SoftRenderer2D;

class Recorder::Tap final : public melonDS::Renderer2D
{
public:
    Tap(melonDS::GPU2D& engine, Recorder& recorder, std::unique_ptr<melonDS::Renderer2D> inner)
        : Renderer2D(engine), Rec(recorder), Inner(std::move(inner)) {}

    bool Init() override { return Inner->Init(); }
    void Reset() override { Inner->Reset(); }
    void VBlank() override { Inner->VBlank(); }
    void VBlankEnd() override { Inner->VBlankEnd(); }

    void DrawScanline(u32 line) override
    {
        if (!Rec.Recording) return Inner->DrawScanline(line);

        auto& sw = static_cast<SoftRenderer2D&>(*Inner);
        Blob in;
        PutState(in, GPU2D);
        PutSprites(in, sw);
        Inner->DrawScanline(line);
        const bool b = GPU2D.Num != 0;
        if (b) Rec.HideDirtyBits();

        Blob rec;
        for (Region r : { b ? BgB : BgA, b ? BgExtPalB : BgExtPalA, b ? ObjExtPalB : ObjExtPalA, Palette })
            Rec.Out.Diff(r, Memory(GPU, r, 0), rec);
        if (!b)
        {
            const u32* line3d = static_cast<melonDS::SoftRenderer&>(Rec).*Access(peek::Output3D{});
            Rec.Out.Diff(Line3d, reinterpret_cast<const u8*>(line3d), rec);
        }
        rec.Put<u8>('L');
        rec.Put<u16>(line);
        rec.Append(in);
        PutState(rec, GPU2D);
        auto& output = static_cast<melonDS::SoftRenderer&>(Rec).*Access(peek::Output2D{});
        rec.Put(output[GPU2D.Num], sizeof(output[0]));
        PutSprites(rec, sw);
        Rec.Out.Emit(rec);
    }

    void DrawSprites(u32 line) override
    {
        if (!Rec.Recording) return Inner->DrawSprites(line);

        auto& sw = static_cast<SoftRenderer2D&>(*Inner);
        Blob in;
        PutState(in, GPU2D);
        PutSprites(in, sw);
        Inner->DrawSprites(line);

        const bool b = GPU2D.Num != 0;
        Blob rec;
        for (Region r : { b ? ObjB : ObjA, Oam })
            Rec.Out.Diff(r, Memory(GPU, r, 0), rec);
        rec.Put<u8>('S');
        rec.Put<u16>(line);
        rec.Append(in);
        PutSprites(rec, sw);
        Rec.Out.Emit(rec);
    }

private:
    Recorder& Rec;
    std::unique_ptr<melonDS::Renderer2D> Inner;
};

namespace
{
class FixedLines final : public melonDS::Renderer3D
{
public:
    FixedLines(melonDS::GPU3D& gpu3d, u32* line) : Renderer3D(gpu3d), Line(line) {}
    void Reset() override {}
    void RenderFrame() override {}
    u32* GetLine(int) override { return Line; }

private:
    u32* Line;
};
}

Recorder::Recorder(melonDS::NDS& nds, Writer& out)
    : SoftRenderer(nds), Nds(nds), Out(out), LcdcCopy(kRegionSize[Lcdc])
{
    Rend2D_A = std::make_unique<Tap>(nds.GPU.GPU2D_A, *this, std::move(Rend2D_A));
    Rend2D_B = std::make_unique<Tap>(nds.GPU.GPU2D_B, *this, std::move(Rend2D_B));
}

void Recorder::UseFixedLines()
{
    Rend3D = std::make_unique<FixedLines>(Nds.GPU.GPU3D, Source3d.data());
}

void Recorder::CopyLcdc()
{
    for (u32 bank = 0; bank < 4; bank++)
        memcpy(&LcdcCopy[bank << 17], Nds.GPU.VRAM[bank], 1 << 17);
}

void Recorder::HideDirtyBits()
{
    for (int i = 0; i < 9; i++)
    {
        Hidden[i] = Nds.GPU.VRAMDirty[i];
        Nds.GPU.VRAMDirty[i].Clear();
    }
    DirtyHidden = true;
}

u32 Recorder::TakeCaptureBlock()
{
    u32 block = 0xFFFFFFFF;
    if (!DirtyHidden) return block;
    for (u32 bank = 0; bank < 9; bank++)
    {
        for (u32 bit = 0; bit < 256; bit++)
        {
            if (!Nds.GPU.VRAMDirty[bank][bit]) continue;
            if (block != 0xFFFFFFFF)
            {
                fprintf(stderr, "r2dvec: one line marked two VRAM blocks dirty\n");
                exit(1);
            }
            block = bank * 256 + bit;
        }
        Nds.GPU.VRAMDirty[bank] |= Hidden[bank];
    }
    DirtyHidden = false;
    return block;
}

// The O record: u16 vcount, u16 master brightness A and B, u32 capture control,
// u8 capture enable, u8 screens enabled, u16 LCDC bank mask, u32 DISPCNT A and B,
// u32[256] engine lines A and B; expected u32[256] screen rows A and B and the
// VRAM block capture marked dirty. E records then give the LCDC memory the
// capture wrote.
void Recorder::DrawScanline(u32 line)
{
    melonDS::GPU& gpu = Nds.GPU;
    const u32 vcount = gpu.VCount;
    if (!Recording) return SoftRenderer::DrawScanline(line);

    Blob memory;
    CopyLcdc();
    Out.Diff(Lcdc, LcdcCopy.data(), memory);
    Out.Diff(Fifo, Memory(gpu, Fifo, 0), memory);

    SoftRenderer::DrawScanline(line);
    const u32 block = TakeCaptureBlock();

    const u32* line3d = static_cast<SoftRenderer&>(*this).*Access(peek::Output3D{});
    Out.Diff(Line3d, reinterpret_cast<const u8*>(line3d), memory);
    Out.Emit(memory);

    void* top;
    void* bottom;
    SwapBuffers();
    GetFramebuffers(&top, &bottom);
    SwapBuffers();
    const u32* screenA = static_cast<const u32*>(gpu.ScreenSwap ? top : bottom) + 256 * line;
    const u32* screenB = static_cast<const u32*>(gpu.ScreenSwap ? bottom : top) + 256 * line;

    Blob rec;
    rec.Put<u8>('O');
    rec.Put<u16>(vcount);
    rec.Put<u16>(gpu.MasterBrightnessA);
    rec.Put<u16>(gpu.MasterBrightnessB);
    rec.Put<u32>(gpu.CaptureCnt);
    rec.Put<u8>(gpu.CaptureEnable);
    rec.Put<u8>(gpu.ScreensEnabled);
    rec.Put<u16>(gpu.VRAMMap_LCDC);
    rec.Put<u32>(gpu.GPU2D_A.DispCnt);
    rec.Put<u32>(gpu.GPU2D_B.DispCnt);
    auto& output = static_cast<SoftRenderer&>(*this).*Access(peek::Output2D{});
    rec.Put(output, sizeof(output));
    rec.Put(screenA, 256 * 4);
    rec.Put(screenB, 256 * 4);
    rec.Put<u32>(block);

    CopyLcdc();
    Out.Diff(Lcdc, LcdcCopy.data(), rec, 'E');
    Out.Emit(rec);
}

void Recorder::Step(melonDS::GPU2D& engine, StepOp op, u32 addr, u32 value)
{
    Blob rec;
    rec.Put<u8>('W');
    rec.Put<u8>(op);
    rec.Put<u32>(addr);
    rec.Put<u32>(value);
    PutState(rec, engine);
    Apply(Nds.GPU, engine, op, addr, value);
    PutState(rec, engine);
    if (Recording) Out.Emit(rec);
}

void Recorder::Read(melonDS::GPU2D& engine, u8 width, u32 addr)
{
    const u32 value = width == 1 ? engine.Read8(addr)
                    : width == 2 ? engine.Read16(addr)
                    : engine.Read32(addr);
    Blob rec;
    rec.Put<u8>('R');
    rec.Put<u8>(width);
    rec.Put<u32>(addr);
    rec.Put<u32>(value);
    PutState(rec, engine);
    if (Recording) Out.Emit(rec);
}

void Recorder::Fresh(melonDS::GPU2D& engine)
{
    Blob rec;
    rec.Put<u8>('Z');
    PutState(rec, engine);
    if (Recording) Out.Emit(rec);
}

void Recorder::HashLcdc()
{
    CopyLcdc();
    Blob rec;
    Out.Diff(Lcdc, LcdcCopy.data(), rec);
    rec.Put<u8>('H');
    rec.Put<u64>(Fnv1a(LcdcCopy.data(), LcdcCopy.size()));
    if (Recording) Out.Emit(rec);
}

}
