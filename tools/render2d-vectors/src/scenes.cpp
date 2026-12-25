// SPDX-License-Identifier: GPL-3.0-or-later
#include "scenes.h"

#include <cstring>

#include "state.h"

namespace r2dvec
{
namespace
{
using melonDS::GPU;
using melonDS::GPU2D;

// Where the nine banks are mapped.
enum class Layout
{
    Tiles,      // 128K BG and OBJ per engine, extended palettes
    Bitmaps,    // banks A-D as 512K of engine A BG
    Capture,    // banks A-D in LCDC space
};

constexpr u8 kVramCnt[3][9] =
{
    // A     B     C     D     E     F     G     H     I
    { 0x81, 0x82, 0x84, 0x84, 0x84, 0x85, 0x81, 0x82, 0x83 },
    { 0x81, 0x89, 0x91, 0x99, 0x82, 0x84, 0x8C, 0x81, 0x82 },
    { 0x80, 0x80, 0x80, 0x80, 0x81, 0x82, 0x85, 0x81, 0x82 },
};

constexpr u32 kBankSize[9] = { 128*1024, 128*1024, 128*1024, 128*1024, 64*1024, 16*1024, 16*1024, 32*1024, 16*1024 };

class Driver
{
public:
    Driver(melonDS::NDS& nds, Recorder& rec, u64 seed) : Gpu(nds.GPU), Rec(rec), State(seed * 2654435761u + 1) {}

    GPU& Gpu;
    Recorder& Rec;

    u32 Rand()
    {
        State ^= State << 13;
        State ^= State >> 7;
        State ^= State << 17;
        return State >> 16;
    }
    u32 Below(u32 n) { return Rand() % n; }
    bool Chance(u32 percent) { return Below(100) < percent; }
    u32 Pick(std::initializer_list<u32> values) { return values.begin()[Below(values.size())]; }

    GPU2D& Engine(int n) { return n ? Gpu.GPU2D_B : Gpu.GPU2D_A; }
    void Reg8(int engine, u32 addr, u32 v) { Rec.Step(Engine(engine), Write8, addr, v & 0xFF); }
    void Reg16(int engine, u32 addr, u32 v) { Rec.Step(Engine(engine), Write16, addr, v & 0xFFFF); }
    void Reg32(int engine, u32 addr, u32 v) { Rec.Step(Engine(engine), Write32, addr, v); }

    void Reset(Layout layout)
    {
        Gpu.Reset();
        Gpu.SetPowerCnt(0x820F);
        Gpu.ScreensEnabled = true;
        Gpu.MasterBrightnessA = 0;
        Gpu.MasterBrightnessB = 0;
        Gpu.CaptureCnt = 0;
        Gpu.CaptureEnable = false;
        memset(Gpu.DispFIFOBuffer, 0, sizeof(Gpu.DispFIFOBuffer));
        Rec.Source3d.fill(0);
        for (u32 bank = 0; bank < 9; bank++)
            Map(bank, kVramCnt[static_cast<int>(layout)][bank]);
    }

    void Map(u32 bank, u8 cnt)
    {
        switch (bank)
        {
        case 0: case 1: Gpu.MapVRAM_AB(bank, cnt); break;
        case 2: case 3: Gpu.MapVRAM_CD(bank, cnt); break;
        case 4: Gpu.MapVRAM_E(bank, cnt); break;
        case 5: case 6: Gpu.MapVRAM_FG(bank, cnt); break;
        case 7: Gpu.MapVRAM_H(bank, cnt); break;
        default: Gpu.MapVRAM_I(bank, cnt); break;
        }
    }

    // Random bytes in a bank, `zero` percent of them zero so lower layers show.
    void Scramble(u32 bank, u32 offset, u32 length, u32 zero)
    {
        for (u32 i = 0; i < length; i++)
        {
            u32 at = (offset + i) % kBankSize[bank];
            Gpu.VRAM[bank][at] = Chance(zero) ? 0 : Rand();
            Gpu.VRAMDirty[bank].SetRange(at / melonDS::VRAMDirtyGranularity, 1);
        }
    }
    void FillVram(u32 zero)
    {
        for (u32 bank = 0; bank < 9; bank++)
            Scramble(bank, 0, kBankSize[bank], zero);
    }
    void FillPalette()
    {
        for (u8& b : Gpu.Palette) b = Rand();
    }

    // `enabled` percent of the sprites are on; `affine` and `bitmap` percent of
    // those use rotation parameters or direct color.
    void Sprite(u32 index, u32 enabled, u32 affine, u32 bitmap, u32 window)
    {
        u16* oam = reinterpret_cast<u16*>(Gpu.OAM + (index < 128 ? 0 : 0x400)) + (index % 128) * 4;
        u32 type = !Chance(enabled) ? 2 : Chance(affine) ? (Chance(50) ? 1 : 3) : 0;
        u32 mode = Chance(window) ? 2 : Chance(bitmap) ? 3 : Chance(25) ? 1 : 0;
        oam[0] = Below(256) | (type << 8) | (mode << 10) | (Chance(20) << 12) | (Chance(40) << 13) | (Below(4) << 14);
        oam[1] = Below(512) | (Below(32) << 9) | (Below(4) << 14);
        oam[2] = Rand();
    }
    // Rotation parameter groups: mostly near the identity, sometimes anything.
    void SpriteMatrices()
    {
        for (u32 i = 0; i < 64; i++)
        {
            u16* p = reinterpret_cast<u16*>(Gpu.OAM + (i < 32 ? 0 : 0x400)) + (i % 32) * 16 + 3;
            const bool wild = Chance(15);
            p[0] = wild ? Rand() : 0x100 - 0x80 + Below(0x100);
            p[4] = wild ? Rand() : Below(0x80) - 0x40;
            p[8] = wild ? Rand() : Below(0x80) - 0x40;
            p[12] = wild ? Rand() : 0x100 - 0x80 + Below(0x100);
        }
    }
    void Sprites(u32 enabled, u32 affine, u32 bitmap, u32 window)
    {
        for (u32 i = 0; i < 256; i++)
            Sprite(i, enabled, affine, bitmap, window);
        SpriteMatrices();
    }

    void Random3dLine()
    {
        const bool solid = Chance(20);
        for (u32& p : Rec.Source3d)
        {
            u32 alpha = solid ? 31 : Chance(35) ? 0 : Chance(40) ? 31 : Below(32);
            p = (Rand() & 0x3F3F3F) | (alpha << 24);
        }
    }

    // DISPCNT with the normal display mode, every layer on and random OBJ
    // mapping, 3D, base and extended palette bits.
    u32 DispCnt(u32 mode) { return mode | (Rand() & 0xFFF00078) | 0x00011F00; }

    void Backgrounds(int e, bool mosaic)
    {
        for (u32 bg = 0; bg < 4; bg++)
            Reg16(e, 0x08 + bg * 2, Rand() & (mosaic ? 0xFFFF : 0xFFBF));
    }
    void Scroll(int e)
    {
        for (u16 addr = 0x10; addr < 0x20; addr += 2)
            Reg16(e, addr, Rand());
    }
    // Affine parameters and reference points of BG2 and BG3.
    void Affine(int e)
    {
        for (u16 base : { 0x20, 0x30 })
        {
            const bool wild = Chance(15);
            // one texel a pixel along a row, which is how 2D layers scroll
            const bool straight = Chance(25);
            Reg16(e, base + 0, straight ? 0x100 : wild ? Rand() : 0x100 - 0xC0 + Below(0x180));
            Reg16(e, base + 2, wild ? Rand() : Below(0x100) - 0x80);
            Reg16(e, base + 4, straight ? 0 : wild ? Rand() : Below(0x100) - 0x80);
            Reg16(e, base + 6, wild ? Rand() : 0x100 - 0xC0 + Below(0x180));
            RefPoints(e, base);
        }
    }
    void RefPoints(int e, u16 base)
    {
        for (u16 addr : { static_cast<u16>(base + 8), static_cast<u16>(base + 12) })
        {
            const u32 v = Chance(15) ? Rand() ^ (Rand() << 16) : Below(0x60000) - 0x10000;
            if (Chance(60)) Reg32(e, addr, v);
            else { Reg16(e, addr, v); Reg16(e, addr + 2, v >> 16); }
        }
    }
    u32 Edge() { return Chance(70) ? Below(256) : Pick({ 0, 1, 127, 128, 191, 192, 254, 255 }); }
    void WindowEdges(int e)
    {
        for (u16 addr = 0x40; addr < 0x48; addr += 2)
        {
            const u32 lo = Edge();
            Reg16(e, addr, lo << 8 | (Chance(10) ? lo : Edge()));
        }
    }
    void WindowControl(int e)
    {
        Reg16(e, 0x48, Rand() & 0x3F3F);
        Reg16(e, 0x4A, Rand() & 0x3F3F);
    }
    void Mosaic(int e)
    {
        const u32 v = Chance(25) ? Rand() & 0x0F0F : Rand();
        if (Chance(50)) Reg16(e, 0x4C, v);
        else { Reg8(e, 0x4C, v); Reg8(e, 0x4D, v >> 8); }
    }
    void Blend(int e)
    {
        Reg16(e, 0x50, Rand());
        Reg16(e, 0x52, Chance(80) ? Below(20) | Below(20) << 8 : Rand());
        Reg16(e, 0x54, Chance(80) ? Below(20) : Rand());
    }

    // One scanline: what the core does at its start and at its HBlank.
    template <typename Change>
    void Line(u32 vcount, Change&& change)
    {
        for (int e = 0; e < 2; e++)
            Rec.Step(Engine(e), Windows, 0, vcount);
        if (vcount == 0 && (Gpu.CaptureCnt & (1u << 31)))
            Gpu.CaptureEnable = true;
        if (vcount == 192 && Gpu.CaptureEnable)
        {
            Gpu.CaptureCnt &= ~(1u << 31);
            Gpu.CaptureEnable = false;
        }
        change(vcount);
        for (int e = 0; e < 2; e++)
            Rec.Step(Engine(e), PreDraw, 0, vcount);
        if (vcount < 192)
        {
            Gpu.VCount = vcount;
            Gpu.GetRenderer().DrawScanline(vcount);
            if (vcount < 191) Gpu.GetRenderer().DrawSprites(vcount + 1);
        }
        else if (vcount == 262)
            Gpu.GetRenderer().DrawSprites(0);
        for (int e = 0; e < 2; e++)
            Rec.Step(Engine(e), PostDraw, 0, vcount);
    }

    template <typename Start, typename Change>
    void Frames(u32 count, Start&& start, Change&& change)
    {
        Line(262, [](u32) {});
        for (u32 f = 0; f < count; f++)
        {
            Rec.Frame();
            start(f);
            for (u32 v = 0; v < 263; v++)
                Line(v, change);
        }
    }

private:
    u64 State;
};

// An address of an engine's IO block as the bus passes it on. Few are odd for their
// width, past the last register, or so high that the second halfword wraps.
u32 RegisterAddress(Driver& d, int e, u32 width)
{
    if (d.Chance(1)) return d.Pick({ 0xFFFFFFFC, 0xFFFFFFFE, 0x04000FFE, 0x04001FFE });
    const u32 base = d.Chance(5) ? d.Rand() << 16 : 0x04000000 + 0x1000 * e;
    const u32 offset = d.Chance(8) ? d.Below(0x1000) : d.Below(0x58);
    return base | (d.Chance(8) ? offset : offset & ~(width - 1));
}

// Every engine register address, at every width, plus reads.
void Registers(Driver& d)
{
    d.Gpu.Reset();
    for (int e = 0; e < 2; e++)
    {
        // the one register a reset leaves alone; a new console starts with 0
        d.Engine(e).BlendAlpha = 0;
        d.Rec.Fresh(d.Engine(e));
    }
    d.Reset(Layout::Tiles);
    for (u32 i = 0; i < 40000; i++)
    {
        if (i % 500 == 0)
            d.Gpu.SetPowerCnt(d.Chance(70) ? 0x820F : d.Pick({ 0x8001, 0x000D, 0x020D }));
        const int e = d.Below(2);
        const u32 width = d.Pick({ 1, 2, 4 });
        const u32 addr = RegisterAddress(d, e, width);
        if (d.Chance(25))
            d.Rec.Read(d.Engine(e), width, addr);
        else if (width == 1)
            d.Reg8(e, addr, d.Rand());
        else if (width == 2)
            d.Reg16(e, addr, d.Rand());
        else
            d.Reg32(e, addr, d.Rand() ^ (d.Rand() << 16));
        if (d.Chance(3))
            d.Rec.Step(d.Engine(e), d.Chance(50) ? Windows : d.Chance(50) ? PreDraw : PostDraw,
                       0, d.Chance(15) ? 262 : d.Below(263));
        if (d.Chance(1))
        {
            // a reference point that has added up over many lines to the end of its range
            GPU2D& engine = d.Engine(e);
            const u32 bg = d.Below(2);
            engine.LayerEnable |= 4 << bg;
            engine.BGXRef[bg] = 0x7FFFFFFF - d.Below(0x4000);
            engine.BGYRef[bg] = -0x7FFFFFFF - 1 + d.Below(0x4000);
            for (u32 line = 0; line < 8; line++)
                d.Rec.Step(engine, PostDraw, 0, line);
        }
    }
}

// Text layers: all sizes, 4 and 8 bits, both palette kinds, scroll changes.
void Text(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(30);
    d.FillPalette();
    d.Frames(2, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(0) & ~(e ? 0 : 8));
            d.Backgrounds(e, false);
            d.Scroll(e);
        }
    }, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(30)) d.Scroll(e);
            if (d.Chance(6)) d.Backgrounds(e, false);
            if (d.Chance(3)) d.Reg32(e, 0x00, d.DispCnt(0) & ~8);
        }
        if (d.Chance(10)) d.Scramble(d.Below(9), d.Rand(), 256, 30);
    });
}

// Affine layers of modes 1 and 2: sizes, wrap, parameters and reference points
// changing inside the frame.
void AffineLayers(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(25);
    d.FillPalette();
    d.Frames(2, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(d.Pick({ 1, 2, 2 })) & ~8);
            d.Backgrounds(e, false);
            d.Affine(e);
        }
    }, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(8)) d.Affine(e);
            if (d.Chance(4)) d.RefPoints(e, d.Chance(50) ? 0x20 : 0x30);
            if (d.Chance(3)) d.Backgrounds(e, false);
            if (d.Chance(2)) d.Reg32(e, 0x00, d.DispCnt(d.Pick({ 1, 2 })) & ~8);
        }
    });
}

// Extended affine layers: 16-bit maps with extended palettes, 8-bit and direct
// color bitmaps.
void ExtendedLayers(Driver& d, Layout layout)
{
    d.Reset(layout);
    d.FillVram(20);
    d.FillPalette();
    d.Frames(2, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(d.Pick({ 3, 4, 5, 5 })) & ~8);
            d.Backgrounds(e, false);
            d.Affine(e);
        }
    }, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(6)) d.Affine(e);
            if (d.Chance(5)) d.Backgrounds(e, false);
            if (d.Chance(2)) d.Reg32(e, 0x00, d.DispCnt(d.Pick({ 3, 4, 5 })) & ~8);
        }
    });
}

// Mode 6: the large bitmap, under the 3D layer.
void Large(Driver& d)
{
    d.Reset(Layout::Bitmaps);
    d.FillVram(15);
    d.FillPalette();
    d.Frames(2, [&](u32) {
        d.Reg32(0, 0x00, d.DispCnt(6));
        d.Backgrounds(0, false);
        d.Affine(0);
    }, [&](u32) {
        d.Random3dLine();
        if (d.Chance(8)) d.Affine(0);
        if (d.Chance(6)) d.Backgrounds(0, false);
    });
}

// Every BG mode on both engines, everything moving.
void Modes(Driver& d, Layout layout)
{
    d.Reset(layout);
    d.FillVram(35);
    d.FillPalette();
    d.Sprites(60, 30, 15, 15);
    d.Frames(3, [&](u32) {}, [&](u32 v) {
        for (int e = 0; e < 2; e++)
        {
            if (v % 12 == 0)
            {
                d.Reg32(e, 0x00, d.DispCnt((v / 12 + d.Below(2)) % 8) | (d.Below(8) << 13));
                d.Backgrounds(e, true);
                d.Affine(e);
                d.Scroll(e);
                d.WindowEdges(e);
                d.WindowControl(e);
                d.Mosaic(e);
                d.Blend(e);
            }
        }
        d.Random3dLine();
    });
}

// Engine B with the DISPCNT bits set that only engine A has. No register write leaves
// them set, but a savestate can hold them.
void EngineBForeignBits(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(30);
    d.FillPalette();
    d.Sprites(30, 20, 20, 10);
    d.Frames(1, [&](u32) {}, [&](u32 v) {
        d.Random3dLine();
        if (v % 12) return;
        d.Engine(1).DispCnt = d.DispCnt(v / 12 % 8) | 8 | d.Rand() << 16;
        d.Backgrounds(1, false);
        d.Affine(1);
    });
}

// BG and OBJ mosaic in both directions, sizes written inside the frame.
void Mosaics(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(20);
    d.FillPalette();
    d.Sprites(40, 30, 20, 15);
    for (u32 i = 0; i < 256; i++)
    {
        u16* oam = reinterpret_cast<u16*>(d.Gpu.OAM) + i * 4;
        if (d.Chance(70)) oam[0] |= 1 << 12;
    }
    d.Frames(3, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(d.Pick({ 0, 1, 3, 5, 5 })));
            d.Backgrounds(e, true);
            d.Affine(e);
            d.Mosaic(e);
        }
    }, [&](u32) {
        d.Random3dLine();
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(8)) d.Mosaic(e);
            if (d.Chance(4)) d.Scroll(e);
            if (d.Chance(3)) d.Backgrounds(e, true);
            if (d.Chance(3)) d.RefPoints(e, 0x20);
            if (d.Chance(1)) d.Reg32(e, 0x00, d.DispCnt(d.Pick({ 0, 5 })) & ~(d.Chance(50) ? 0x1000 : 0));
        }
    });
}

// Window 0, window 1 and the OBJ window in every combination, edges that are
// equal or reversed, and changes inside the frame.
void WindowsScene(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(25);
    d.FillPalette();
    d.Sprites(40, 30, 0, 50);
    d.Frames(4, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(0) | (d.Below(8) << 13));
            d.Backgrounds(e, false);
            d.WindowEdges(e);
            d.WindowControl(e);
            d.Blend(e);
        }
    }, [&](u32) {
        d.Random3dLine();
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(10)) d.WindowEdges(e);
            if (d.Chance(10)) d.WindowControl(e);
            if (d.Chance(5)) d.Reg32(e, 0x00, d.DispCnt(0) | (d.Below(8) << 13));
            if (d.Chance(3)) d.Blend(e);
        }
    });
}

// Sprites of every shape over text layers. `affine` and `bitmap` are percents.
void SpriteScene(Driver& d, u32 affine, u32 bitmap, u32 enabled)
{
    d.Reset(Layout::Tiles);
    d.FillVram(35);
    d.FillPalette();
    d.Sprites(enabled, affine, bitmap, 6);
    d.Frames(4, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(0) | (d.Chance(30) ? 0x8000 : 0));
            d.Backgrounds(e, false);
            d.Scroll(e);
            d.WindowControl(e);
            d.Blend(e);
        }
        for (u32 i = 0; i < 64; i++)
            d.Sprite(d.Below(256), enabled, affine, bitmap, 6);
        d.SpriteMatrices();
    }, [&](u32) {
        d.Random3dLine();
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(8)) d.Reg32(e, 0x00, d.DispCnt(0) | (d.Chance(30) ? 0x8000 : 0));
            if (d.Chance(5)) d.Blend(e);
        }
        if (d.Chance(20))
            d.Sprite(d.Below(256), enabled, affine, bitmap, 6);
    });
}

// 128 sprites of engine A and of engine B on the same lines: nothing is
// dropped, and the first in OAM wins at equal priority.
void SpriteCrowd(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(55);
    d.FillPalette();
    d.Sprites(100, 25, 15, 5);
    for (u32 i = 0; i < 256; i++)
    {
        u16* oam = reinterpret_cast<u16*>(d.Gpu.OAM) + i * 4;
        oam[0] = (oam[0] & 0xFF00) | (60 + d.Below(40));
        oam[1] = (oam[1] & 0xFE00) | ((i * 2 + d.Below(8)) & 0x1FF);
    }
    d.Frames(1, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(0) & ~8);
            d.Backgrounds(e, false);
        }
    }, [&](u32) {});
}

// Every blend and brightness effect between every pair of layers, with 3D and
// semi-transparent and bitmap sprites on top.
void Blending(Driver& d)
{
    d.Reset(Layout::Tiles);
    d.FillVram(40);
    d.FillPalette();
    d.Sprites(50, 20, 40, 5);
    d.Frames(4, [&](u32) {
        for (int e = 0; e < 2; e++)
        {
            d.Reg32(e, 0x00, d.DispCnt(0) | (e ? 0 : 8));
            d.Backgrounds(e, false);
        }
    }, [&](u32) {
        d.Random3dLine();
        for (int e = 0; e < 2; e++)
        {
            d.Blend(e);
            if (d.Chance(10))
            {
                d.Reg32(e, 0x00, d.DispCnt(0) | (e ? 0 : 8) | (d.Below(8) << 13));
                d.WindowEdges(e);
                d.WindowControl(e);
            }
        }
    });
}

// The output stage: display modes, forced blank, the two-line delay on layer
// enables, engines and screens switched off, master brightness, screen swap.
void Output(Driver& d)
{
    d.Reset(Layout::Capture);
    d.FillVram(10);
    d.FillPalette();
    d.Sprites(30, 20, 20, 10);
    d.Frames(4, [&](u32) {}, [&](u32) {
        d.Random3dLine();
        for (int e = 0; e < 2; e++)
        {
            if (d.Chance(15))
            {
                u32 v = d.DispCnt(0) & ~0x00031F00;
                v |= (d.Below(32) << 8) | (d.Below(4) << 16) | (d.Below(4) << 18);
                if (d.Chance(15)) v |= 0x80;
                d.Reg32(e, 0x00, v);
                d.Backgrounds(e, false);
            }
        }
        if (d.Chance(20)) d.Gpu.MasterBrightnessA = d.Chance(80) ? d.Below(32) | (d.Below(4) << 14) : d.Rand();
        if (d.Chance(20)) d.Gpu.MasterBrightnessB = d.Chance(80) ? d.Below(32) | (d.Below(4) << 14) : d.Rand();
        if (d.Chance(3)) d.Gpu.ScreensEnabled = d.Chance(75);
        if (d.Chance(4))
            d.Gpu.SetPowerCnt(d.Chance(60) ? 0x820F : d.Pick({ 0x020F, 0x800F, 0x820D, 0x000F }));
        if (d.Chance(25))
            for (u16& p : d.Gpu.DispFIFOBuffer) p = d.Rand();
    });
    // Software can move VCOUNT past the picture while a visible line is drawn.
    for (u32 line = 0; line < 4; line++)
    {
        d.Gpu.ScreensEnabled = line & 1;
        d.Gpu.VCount = line < 2 ? 192 : 262;
        d.Gpu.GetRenderer().DrawScanline(line);
    }
}

// Display capture: every size, both sources, the blend of them, offsets that
// wrap inside a bank, unmapped banks, and control changes inside the frame.
void Captures(Driver& d)
{
    d.Reset(Layout::Capture);
    d.FillVram(15);
    d.FillPalette();
    d.Sprites(30, 20, 20, 10);
    auto control = [&]() {
        const u32 eva = d.Chance(10) ? 0 : d.Below(32), evb = d.Below(32);
        return eva | (evb << 8) | (d.Below(4) << 16) | (d.Below(4) << 18) | (d.Below(4) << 20)
             | (d.Below(2) << 24) | (d.Below(2) << 25) | (d.Below(4) << 26) | (d.Below(4) << 29) | (1u << 31);
    };
    d.Frames(24, [&](u32) {
        d.Gpu.CaptureCnt = control();
        d.Reg32(0, 0x00, (d.DispCnt(0) & ~0x000F0000) | (d.Pick({ 1, 1, 2, 3 }) << 16) | (d.Below(4) << 18));
        d.Backgrounds(0, false);
        d.Reg32(1, 0x00, d.DispCnt(0));
        d.Backgrounds(1, false);
    }, [&](u32 v) {
        if (v >= 192) return;
        d.Random3dLine();
        for (u16& p : d.Gpu.DispFIFOBuffer) p = d.Rand();
        if (d.Chance(3)) d.Gpu.CaptureCnt = control();
        if (d.Chance(2)) d.Reg32(0, 0x00, (d.DispCnt(0) & ~0x000F0000) | (d.Below(4) << 16) | (d.Below(4) << 18));
        if (d.Chance(1)) d.Map(d.Below(4), d.Chance(70) ? 0x80 : 0);
    });
}

struct Scene
{
    const char* Name;
    void (*Run)(Driver&);
};

const Scene kScenes[] =
{
    { "registers", Registers },
    { "text", Text },
    { "affine", AffineLayers },
    { "extended", [](Driver& d) { ExtendedLayers(d, Layout::Tiles); } },
    { "extended-large-bitmaps", [](Driver& d) { ExtendedLayers(d, Layout::Bitmaps); } },
    { "large", Large },
    { "modes", [](Driver& d) { Modes(d, Layout::Tiles); } },
    { "modes-bitmaps", [](Driver& d) { Modes(d, Layout::Bitmaps); } },
    { "engine-b-foreign-bits", EngineBForeignBits },
    { "mosaic", Mosaics },
    { "windows", WindowsScene },
    { "sprites", [](Driver& d) { SpriteScene(d, 0, 0, 70); } },
    { "sprites-affine", [](Driver& d) { SpriteScene(d, 80, 0, 50); } },
    { "sprites-bitmap", [](Driver& d) { SpriteScene(d, 30, 75, 60); } },
    { "sprites-crowd", SpriteCrowd },
    { "blending", Blending },
    { "output", Output },
    { "capture", Captures },
};

}

bool RecordScenes(melonDS::NDS& nds, Recorder& recorder, Writer& out, const std::string& only)
{
    recorder.Recording = true;
    bool found = false;
    u64 seed = 0;
    for (const Scene& scene : kScenes)
    {
        seed++;
        if (!only.empty() && only != scene.Name) continue;
        found = true;
        out.Scene(scene.Name);
        Driver driver(nds, recorder, seed);
        scene.Run(driver);
        recorder.HashLcdc();
    }
    return found;
}

}
