// SPDX-License-Identifier: GPL-3.0-or-later
// Records the VRAM traffic of a ROM: every CPU and DMA access, VRAMCNT and POWCNT1
// writes, and the views the renderer asks for, which are read off its calls.
#include "game.h"

#include <cstdio>
#include <cstring>
#include <memory>

#include "Args.h"
#include "GPU_Soft.h"
#include "stream.h"

namespace vramvec
{
using melonDS::NDS;
using melonDS::NDSArgs;
using melonDS::SoftRenderer;

namespace
{
class TapNDS : public NDS
{
public:
    explicit TapNDS(NDSArgs&& args) : NDS(std::move(args), nullptr) {}

    Writer* Out = nullptr;      // set once recording starts

    u8 ARM9Read8(u32 a) override { u8 v = NDS::ARM9Read8(a); Read(0, 1, a, v); return v; }
    u16 ARM9Read16(u32 a) override { u16 v = NDS::ARM9Read16(a); Read(0, 2, a & ~1u, v); return v; }
    u32 ARM9Read32(u32 a) override { u32 v = NDS::ARM9Read32(a); Read(0, 4, a & ~3u, v); return v; }
    u8 ARM7Read8(u32 a) override { u8 v = NDS::ARM7Read8(a); Read(1, 1, a, v); return v; }
    u16 ARM7Read16(u32 a) override { u16 v = NDS::ARM7Read16(a); Read(1, 2, a & ~1u, v); return v; }
    u32 ARM7Read32(u32 a) override { u32 v = NDS::ARM7Read32(a); Read(1, 4, a & ~3u, v); return v; }

    void ARM9Write8(u32 a, u8 v) override { Write(0, 1, a, v); NDS::ARM9Write8(a, v); Registers(a, 1); }
    void ARM9Write16(u32 a, u16 v) override { Write(0, 2, a & ~1u, v); NDS::ARM9Write16(a, v); Registers(a & ~1u, 2); }
    void ARM9Write32(u32 a, u32 v) override { Write(0, 4, a & ~3u, v); NDS::ARM9Write32(a, v); Registers(a & ~3u, 4); }
    void ARM7Write8(u32 a, u8 v) override { Write(1, 1, a, v); NDS::ARM7Write8(a, v); }
    void ARM7Write16(u32 a, u16 v) override { Write(1, 2, a & ~1u, v); NDS::ARM7Write16(a, v); }
    void ARM7Write32(u32 a, u32 v) override { Write(1, 4, a & ~3u, v); NDS::ARM7Write32(a, v); }

private:
    static bool Video(int cpu, u32 a)
    {
        const u32 top = a >> 24;
        return cpu == 0 ? top >= 5 && top <= 7 : top == 6;
    }
    void Read(int cpu, int size, u32 a, u32 v)
    {
        if (Out && Video(cpu, a)) Out->Access(false, cpu, size, a, v);
    }
    void Write(int cpu, int size, u32 a, u32 v)
    {
        if (Out && Video(cpu, a)) Out->Access(true, cpu, size, a, v);
    }
    // VRAMCNT and POWCNT1 bytes among those an ARM9 write of `size` covered.
    void Registers(u32 a, int size)
    {
        if (!Out) return;
        bool mapped = false;
        for (u32 at = a; at < a + size; at++)
        {
            if (at >= 0x04000240 && at <= 0x04000249 && at != 0x04000247)
            {
                const int bank = at - 0x04000240 - (at > 0x04000247);
                const u8 byte = GPU.VRAMCNT[bank];
                Out->Cnt(bank, byte);
                mapped = true;
            }
            if (at == 0x04000304) Out->Power();
        }
        if (mapped) Out->State();
    }
};

// Each renderer call, followed by the views it must have refreshed.
class TapRenderer : public SoftRenderer
{
public:
    TapRenderer(TapNDS& nds) : SoftRenderer(nds), Console(nds) {}

    void DrawScanline(u32 line) override
    {
        auto& gpu = Console.GPU;
        const u32 vcount = gpu.VCount;
        const bool a = vcount < 192 && gpu.GPU2D_A.Enabled && !gpu.GPU2D_A.ForcedBlank;
        const bool b = vcount < 192 && gpu.GPU2D_B.Enabled && !gpu.GPU2D_B.ForcedBlank;

        // the capture unit's store, found by where it will go
        const u32 cnt = gpu.CaptureCnt;
        const u32 size = (cnt >> 20) & 3;
        const u32 width = size == 0 ? 128 : 256;
        const u32 height = size == 0 ? 128 : 64 * size;
        const u32 bank = (cnt >> 16) & 3;
        const bool captured = vcount < 192 && gpu.CaptureEnable && vcount < height
                              && (gpu.VRAMMap_LCDC & (1 << bank));
        const u32 address = (((cnt >> 18) & 3) << 14) + vcount * width;

        SoftRenderer::DrawScanline(line);

        if (!Console.Out) return;
        if (a) Views({ 0, 4, 5 });
        if (b) Views({ 2, 6, 7 });
        if (captured)
        {
            const u32 offset = (address & 0xFFFF) * 2;
            Console.Out->Stored(bank * 0x20000 + offset, gpu.VRAM[bank] + offset, width * 2);
            Console.Out->Mark(bank * 256 + (address >> 8));
        }
        Console.Out->State();
    }

    void DrawSprites(u32 line) override
    {
        SoftRenderer::DrawSprites(line);
        if (!Console.Out) return;
        if (Console.GPU.GPU2D_A.Enabled) Views({ 1 });
        if (Console.GPU.GPU2D_B.Enabled) Views({ 3 });
        Console.Out->State();
    }

    void Start3DRendering() override
    {
        SoftRenderer::Start3DRendering();
        if (!Console.Out) return;
        Views({ 8, 9 });
        Console.Out->State();
    }

private:
    void Views(std::initializer_list<int> regions)
    {
        for (int region : regions) Console.Out->View(region, 2);
    }

    TapNDS& Console;
};
}

int Game(refcore::Config cfg, unsigned long frames, const std::string& path)
{
    cfg.makeConsole = [](NDSArgs&& args) -> std::unique_ptr<NDS> { return std::make_unique<TapNDS>(std::move(args)); };
    refcore::Machine machine;
    std::string err;
    if (!machine.Setup(cfg, err))
    {
        fprintf(stderr, "vramvec: %s\n", err.c_str());
        return 1;
    }
    TapNDS& nds = static_cast<TapNDS&>(machine.Nds());
    auto renderer = std::make_unique<TapRenderer>(nds);
    TapRenderer& tap = *renderer;
    nds.GPU.SetRenderer(std::move(renderer));    // empties the dirty bits and views
    melonDS::RendererSettings settings {};
    settings.ScaleFactor = 1;
    tap.SetRenderSettings(settings);

    Writer out(path, nds);
    out.Scene("game");
    out.Reset();
    out.Initial();
    nds.Out = &out;
    for (unsigned long i = 0; i < frames; i++)
    {
        machine.RunFrame();
        if (i % 8 == 7 || i + 1 == frames) out.Memory();
    }
    nds.Out = nullptr;
    if (!out.Ok())
    {
        fprintf(stderr, "vramvec: writing %s failed\n", path.c_str());
        return 1;
    }
    return 0;
}
}
