// SPDX-License-Identifier: GPL-3.0-or-later
// `pictures`: register writes that take the video hardware through paths a
// recorded game leaves out. Each case writes a boundary stream with the picture
// records. Needs a REFCORE_HOOKS=ON build.
#include "case.h"

#include <cstdio>
#include <initializer_list>
#include <iterator>

#include "commands.h"

using namespace melonDS;

namespace refcore
{

#ifndef REFCORE_HOOKS

int CmdPictures(const Options&)
{
    fprintf(stderr, "refcore: pictures needs a REFCORE_HOOKS=ON build\n");
    return 2;
}

#else

namespace
{

// Geometry commands (GBATEK). Command `c` has its port at 0x04000400 + 4c.
enum : u32
{
    MtxMode = 0x10, MtxIdentity = 0x15, VtxColor = 0x20, TexCoord = 0x22, Vtx16 = 0x23,
    PolygonAttr = 0x29, TexImageParam = 0x2A, BeginVtxs = 0x40, EndVtxs = 0x41,
    SwapBuffers = 0x50, Viewport = 0x60,
};

constexpr u32 PowCnt = 0x04000304, VCountReg = 0x04000006, DispCntA = 0x04000000, DispCntB = 0x04001000;
constexpr u32 Disp3DCnt = 0x04000060, CaptureCnt = 0x04000064, DisplayFifo = 0x04000068;
constexpr u32 ClearColor = 0x04000350, ClearDepth = 0x04000354, FogColor = 0x04000358;
constexpr u32 VramCnt(int bank) { return 0x04000240 + bank + (bank >= 7); }   // 0x247 is WRAMCNT
enum { BankA, BankB, BankC, BankD, BankE, BankF, BankG, BankH, BankI };
constexpr u32 Lcdc[] = {0x06800000, 0x06820000, 0x06840000, 0x06860000, 0x06880000,
                        0x06890000, 0x06894000, 0x06898000, 0x068A0000};
constexpr u32 EnabledTo(u32 mst) { return 0x80 | mst; }

// POWCNT1: LCD, engine A, rasteriser, geometry, engine B, engine A on top.
constexpr u32 AllOn = 0x820F, PowerA = 1 << 1, PowerRaster = 1 << 2, PowerGeometry = 1 << 3,
              PowerB = 1 << 9, PowerSwap = 1 << 15;
// DISPCNT: graphics display, BG0 from the 3D engine, objects, one-dimensional
// object tiles.
constexpr u32 Display = 1 << 16, Bg0Is3D = 1 << 3, ShowBg0 = 1 << 8, ShowObj = 1 << 12, ObjTiles1D = 1 << 4,
              ObjExtPalOn = 1u << 31;
constexpr u32 Scene3D = Display | Bg0Is3D | ShowBg0, VramDisplay = 2 << 16 | Bg0Is3D | ShowBg0;
constexpr u32 Textures = 1 << 0, Antialias = 1 << 4;
// POLYGON_ATTR: both faces, with the alpha and the polygon ID.
constexpr u32 Attr(u32 alpha, u32 id, u32 mode = 0) { return 0xC0 | mode << 4 | alpha << 16 | id << 24; }
constexpr u32 Opaque = Attr(31, 1), ShadowMask = Attr(15, 0, 3), Shadow = Attr(15, 2, 3);

constexpr u32 LineCycles = 2130;
constexpr u32 MainRam = 0x02100000;

void W32(CaseNDS& n, u32 addr, u32 v) { n.Write(0, addr, v); }
void W16(CaseNDS& n, u32 addr, u32 v) { n.Write(0, addr, v, 16); }
void W8(CaseNDS& n, u32 addr, u32 v) { n.Write(0, addr, v, 8); }
void Gx(CaseNDS& n, u32 cmd, u32 param = 0) { W32(n, 0x04000400 + 4 * cmd, param); }

void Lines(CaseNDS& n, int count) { n.Run(u64(count) * LineCycles); }

// Runs the rest of the frame: a VCOUNT write moves its end.
void FinishFrame(CaseNDS& n)
{
    while (!n.GPU.TotalScanlines) Lines(n, 1);
}

void Frames(CaseNDS& n, int count = 1)
{
    for (int i = 0; i < count; i++)
    {
        n.GPU.StartFrame();
        FinishFrame(n);
    }
}

// Every part on, identity matrices, the whole screen as viewport, the far plane
// as clear depth, and a backdrop colour for each engine.
void SetUp(CaseNDS& n, u32 dispA = Scene3D, u32 dispB = Display)
{
    W16(n, PowCnt, AllOn);
    W32(n, DispCntA, dispA);
    W32(n, DispCntB, dispB);
    W16(n, 0x05000000, 0x7C00);
    W16(n, 0x05000400, 0x03E0);
    W32(n, ClearColor, 31 << 16);
    W16(n, ClearDepth, 0x7FFF);
    for (u32 mode : {0, 2})
    {
        Gx(n, MtxMode, mode);
        Gx(n, MtxIdentity);
    }
    Gx(n, Viewport, 0xBFFF0000);
}

// A quadrilateral with corners in clip coordinates of 4.12, at depth z.
void Quad(CaseNDS& n, u32 attr, s32 x0, s32 y0, s32 x1, s32 y1, s32 z, u32 color, s32 skew = 0)
{
    Gx(n, PolygonAttr, attr);
    Gx(n, BeginVtxs, 1);
    Gx(n, VtxColor, color);
    const s32 corner[4][2] = {{x0, y0}, {x1, y0 + skew}, {x1, y1}, {x0, y1 - skew}};
    for (int i = 0; i < 4; i++)
    {
        Gx(n, TexCoord, (i == 1 || i == 2 ? 8 << 4 : 0) | (i >= 2 ? 8 << 4 : 0) << 16);
        Gx(n, Vtx16, u16(corner[i][0]) | u32(u16(corner[i][1])) << 16);
        Gx(n, Vtx16, u16(z));
    }
    Gx(n, EndVtxs);
}

// SWAP_BUFFERS with translucent polygons left in the order given.
void Swap(CaseNDS& n) { Gx(n, SwapBuffers, 1); }

// A tilted wall, a mask behind it and a shadow in front, over both. A mask fails
// the depth test, and so marks the stencil, only where something is in front of it.
void Background(CaseNDS& n) { Quad(n, Opaque, -0xC00, -0xC00, 0xC00, 0xC00, 0x400, 0x5294, 0x300); }
void Mask(CaseNDS& n, s32 x = -0x800) { Quad(n, ShadowMask, x, -0x800, x + 0x900, 0x800, 0x800, 0); }
void ShadowQuad(CaseNDS& n, s32 x = -0xA00, s32 z = 0) { Quad(n, Shadow, x, -0xA00, x + 0x1200, 0xA00, z, 0x001F); }

// The stencil and `PrevIsShadowMask` live on from line to line and from frame
// to frame. Frames as rendered: mask and shadow with antialiasing, then without;
// without it a wall and a mask down to its lower edge, so that the frame ends
// on the mask; antialiased, a shadow that starts above every mask of its frame.
// Then, with a near clear depth that a mask fails on its own: masks alone, whose
// lines do not clear the stencil, and a shadow alone, which reads what is left.
void Shadows(CaseNDS& n)
{
    SetUp(n);
    auto frame = [&](u32 control, auto polygons) {
        W16(n, Disp3DCnt, control);
        polygons();
        Swap(n);
        Frames(n);
    };
    auto lowMask = [&] { Quad(n, ShadowMask, -0x200, -0xD00, 0x700, 0x800, 0x800, 0); };
    for (u32 control : {Antialias, 0u})
        frame(control, [&] { Background(n); Mask(n); ShadowQuad(n); });
    frame(0, [&] { Quad(n, Opaque, -0xC00, -0xD00, 0xC00, 0xC00, 0x400, 0x5294); lowMask(); });
    frame(Antialias, [&] { Background(n); ShadowQuad(n, -0x900); Mask(n); ShadowQuad(n, -0x300); });
    W16(n, ClearDepth, 0x800);
    frame(Antialias, [&] { Mask(n, -0x100); });
    frame(0, lowMask);
    frame(Antialias, [&] { ShadowQuad(n, -0xA00, -0xF80); });
    Frames(n);
}

// VCOUNT written during a frame, after `line` lines of it. It applies at the
// next line.
void VCount(CaseNDS& n)
{
    SetUp(n);
    W16(n, Disp3DCnt, Antialias);
    Background(n); ShadowQuad(n); Swap(n);
    Frames(n);
    const int writes[][4] = {
        // at line, value, then at line, value (0 lines: none)
        {50, 100, 0, 0},     // forwards in the picture
        {100, 60, 0, 0},     // back
        {40, 200, 20, 80},   // out of the picture and back into it
        {190, 220, 0, 0},    // past line 215: the 3D picture is not rendered
        {230, 100, 0, 0},    // from the blanking back into the picture
        {60, 262, 0, 0},     // the frame ends early
        {150, 511, 0, 0},
    };
    for (const auto& w : writes)
    {
        n.GPU.StartFrame();
        Lines(n, w[0]);
        W16(n, VCountReg, w[1]);
        if (w[2])
        {
            Lines(n, w[2]);
            W16(n, VCountReg, w[3]);
        }
        FinishFrame(n);
        Frames(n);
    }
}

// Each engine powered off and on in mid-frame, then the screens themselves.
void Power(CaseNDS& n)
{
    SetUp(n, Scene3D | ShowObj, Display | ShowObj);
    Background(n); Swap(n);
    Frames(n);
    for (u32 off : {PowerA, PowerB, PowerRaster, PowerGeometry, PowerA | PowerB | PowerRaster | PowerGeometry, 1u})
    {
        n.GPU.StartFrame();
        Lines(n, 50);
        W16(n, PowCnt, AllOn & ~off);
        Lines(n, 60);
        W16(n, PowCnt, AllOn);
        FinishFrame(n);
        Background(n); Swap(n);
        Frames(n, 2);
        W16(n, PowCnt, AllOn & ~off);       // off through line 215 and a frame start
        Frames(n);
        W16(n, PowCnt, AllOn);
        Frames(n);
    }
    W32(n, DispCntA, Scene3D | 0x80);      // forced blank
    Frames(n);
}

// Screens swapped in mid-frame.
void ScreenSwap(CaseNDS& n)
{
    SetUp(n);
    Background(n); Swap(n);
    Frames(n);
    for (int line : {1, 96, 190})
    {
        n.GPU.StartFrame();
        Lines(n, line);
        W16(n, PowCnt, AllOn & ~PowerSwap);
        Lines(n, 1);
        W16(n, PowCnt, AllOn);
        Lines(n, 1);
        W16(n, PowCnt, AllOn & ~PowerSwap);
        FinishFrame(n);
    }
}

// A 256-colour object with a palette from the extended slots, which banks F and
// G hold: each alone, both at once, and F written while unmapped.
void ObjExtPal(CaseNDS& n)
{
    SetUp(n, Display | ShowObj | ObjTiles1D | ObjExtPalOn);
    W8(n, VramCnt(BankE), EnabledTo(2));                    // object tiles
    for (u32 a = 0; a < 0x1000; a += 4) W32(n, 0x06400000 + a, 0x04030201);
    // a 64x64 object of 256 colours at (64,64) with palette 3
    W16(n, 0x07000000, 64 | 1 << 13);
    W16(n, 0x07000002, 64 | 3 << 14);
    W16(n, 0x07000004, 3 << 12);
    for (u32 i = 1; i < 128; i++) W16(n, 0x07000000 + 8 * i, 0x200);   // hidden

    auto fill = [&](int bank, u32 color) {
        W8(n, VramCnt(bank), EnabledTo(0));
        for (u32 i = 0; i < 16; i++) W16(n, Lcdc[bank] + 0x600 + 2 * i, color + i);
        W8(n, VramCnt(bank), 0);
    };
    fill(BankF, 0x001F);
    fill(BankG, 0x03E0);
    for (const auto& on : {std::initializer_list<int>{BankF}, {BankG}, {BankF, BankG}})
    {
        for (int bank : on) W8(n, VramCnt(bank), EnabledTo(5));
        Frames(n, 2);
        for (int bank : on) W8(n, VramCnt(bank), 0);
    }
    W8(n, VramCnt(BankF), EnabledTo(5));
    Frames(n);
    fill(BankF, 0x7C00);
    W8(n, VramCnt(BankF), EnabledTo(5));
    Frames(n, 2);
}

// Bank A is texture, is changed in mid-frame through the LCDC mapping, and is
// engine A's background for some lines before it is texture again. Those lines
// refresh the background view, which takes the bank's dirty bits: at line 215
// the texture view sees neither a new mapping nor a written block, and stays
// stale. The same change without the background lines is seen.
void StaleView(CaseNDS& n)
{
    SetUp(n);
    W16(n, Disp3DCnt, Textures);
    auto fill = [&](u32 color) {
        W8(n, VramCnt(BankA), EnabledTo(0));
        for (u32 a = 0; a < 128; a += 4) W32(n, Lcdc[BankA] + a, (color | 0x8000) * 0x10001u);
    };
    fill(0x001F);
    W8(n, VramCnt(BankA), EnabledTo(3));                    // texture slot 0
    Gx(n, TexImageParam, 7u << 26);                          // 8x8, direct colour, at 0
    Quad(n, Opaque, -0xC00, -0xC00, 0xC00, 0xC00, 0, 0x7FFF);
    Swap(n);
    Frames(n, 2);
    for (bool background : {true, false})
    {
        n.GPU.StartFrame();
        Lines(n, 100);
        fill(background ? 0x03E0 : 0x7C00);
        if (background)
        {
            W8(n, VramCnt(BankA), EnabledTo(1));            // engine A background
            Lines(n, 100);
        }
        W8(n, VramCnt(BankA), EnabledTo(3));
        FinishFrame(n);
        Frames(n);
    }
}

// The rasteriser's input unchanged, then changed in each way that it compares.
void Repeated3D(CaseNDS& n)
{
    SetUp(n);
    W8(n, VramCnt(BankA), EnabledTo(3));
    W8(n, VramCnt(BankE), EnabledTo(3));                    // texture palette
    Background(n); Swap(n);
    Frames(n, 4);                                            // rendered once
    W32(n, ClearColor, 31 << 16 | 0x001F);
    Frames(n, 2);
    W32(n, FogColor, 0x1F);
    Frames(n, 2);
    for (int bank : {BankA, BankE})                          // texture, then palette
    {
        W8(n, VramCnt(bank), EnabledTo(0));
        W32(n, Lcdc[bank], 0x12345678);
        W8(n, VramCnt(bank), EnabledTo(3));
        Frames(n, 2);
    }
    Background(n); Swap(n);                                  // the same polygons again
    Frames(n, 2);
}

// Display capture: every size, mode and source, into three banks at every
// offset. Source A is the 3D picture or engine A's output, source B VRAM (also
// while VRAM is displayed) or the main memory display FIFO.
void Capture(CaseNDS& n)
{
    SetUp(n);
    W16(n, Disp3DCnt, Antialias);
    for (int bank : {BankA, BankB, BankC, BankD}) W8(n, VramCnt(bank), EnabledTo(0));
    for (u32 a = 0; a < 0x20000; a += 4) W32(n, Lcdc[BankA] + a, a * 0x00040021u | 0x8000);
    for (u32 a = 0; a < 192 * 512; a += 4) W32(n, MainRam + a, a * 0x00210401u | 0x80008000u);
    // DMA channel 3 feeds the display FIFO for one frame: VBlank stops it
    W32(n, 0x040000D4, MainRam);
    W32(n, 0x040000D8, DisplayFifo);
    auto feedFifo = [&] { W32(n, 0x040000DC, 0x80000000u | 4u << 27 | 1 << 26 | 1 << 25 | 2 << 21 | 4); };
    Quad(n, Attr(20, 1), -0xC00, -0xC00, 0xC00, 0xC00, 0, 0x5294, 0x300);
    Swap(n);
    Frames(n, 2);

    u32 i = 0;
    for (u32 size = 0; size < 4; size++)
        for (u32 mode = 0; mode < 4; mode++)
            for (u32 srcA = 0; srcA < 2; srcA++)
                for (u32 srcB = 0; srcB < 2; srcB++, i++)
                {
                    const u32 bank = BankB + i % 3, offset = i / 3 % 4, from = i / 5 % 4;
                    W32(n, DispCntA, i % 8 == 2 ? VramDisplay : Scene3D);
                    W32(n, CaptureCnt, 0x80000000u | mode << 29 | from << 26 | srcB << 25 | srcA << 24 |
                                       size << 20 | offset << 18 | bank << 16 | 7 << 8 | 9);
                    if (srcB && mode) feedFifo();
                    Frames(n);
                }
    // into a bank that is not LCDC, then from one that is not
    W8(n, VramCnt(BankD), 0);
    W32(n, CaptureCnt, 0x80000000u | 3 << 20 | BankD << 16);
    Frames(n);
    W8(n, VramCnt(BankA), 0);
    for (u32 mode : {1, 2})
    {
        W32(n, CaptureCnt, 0x80000000u | mode << 29 | 3 << 20 | BankB << 16 | 7 << 8 | 9);
        Frames(n);
    }
    // the other things engine A can put on a screen: nothing, a bank that is
    // not mapped for it, the FIFO
    for (u32 mode : {0, 2, 3})
    {
        W32(n, DispCntA, mode << 16);
        if (mode == 3) feedFifo();
        Frames(n);
    }
}

const ConstructedCase kCases[] = {
    {"shadows", Shadows},
    {"vcount", VCount},
    {"power", Power},
    {"screen-swap", ScreenSwap},
    {"obj-ext-pal", ObjExtPal},
    {"stale-view", StaleView},
    {"repeated-3d", Repeated3D},
    {"capture", Capture},
};

} // namespace

int CmdPictures(const Options& o)
{
    return WriteCases(o, "pictures", kCases, std::size(kCases));
}

#endif
}
