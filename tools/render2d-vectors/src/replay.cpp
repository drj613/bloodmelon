// SPDX-License-Identifier: GPL-3.0-or-later
#include "replay.h"

#include <cstdlib>
#include <cstring>
#include <memory>

#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "Args.h"
#include "GPU_Soft.h"
#include "NDS.h"
#include "peek.h"
#include "state.h"

namespace r2dvec
{
namespace
{
using melonDS::GPU;
using melonDS::GPU2D;
using melonDS::SoftRenderer;
using melonDS::SoftRenderer2D;

// Instructions and cycles of this thread in user space, counted while enabled.
class Counter
{
public:
    Counter()
    {
        Lead = Open(PERF_COUNT_HW_INSTRUCTIONS, -1);
        Cycles = Open(PERF_COUNT_HW_CPU_CYCLES, Lead);
    }
    void Start() const { if (Lead >= 0) ioctl(Lead, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP); }
    void Stop() const { if (Lead >= 0) ioctl(Lead, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP); }
    bool Read(u64 (&out)[2]) const
    {
        u64 data[3] {};
        if (Lead < 0 || Cycles < 0 || read(Lead, data, sizeof(data)) != sizeof(data)) return false;
        out[0] = data[1];
        out[1] = data[2];
        return true;
    }

private:
    static int Open(u64 config, int group)
    {
        perf_event_attr attr {};
        attr.size = sizeof(attr);
        attr.type = PERF_TYPE_HARDWARE;
        attr.config = config;
        attr.disabled = group < 0;
        attr.exclude_kernel = 1;
        attr.exclude_hv = 1;
        attr.read_format = PERF_FORMAT_GROUP;
        return syscall(SYS_perf_event_open, &attr, 0, -1, group, 0);
    }

    int Lead = -1;
    int Cycles = -1;
};

class Replayer final : public SoftRenderer
{
public:
    using SoftRenderer::SoftRenderer;
    SoftRenderer2D& Engine(int n)
    {
        return static_cast<SoftRenderer2D&>(*(n ? Rend2D_B : Rend2D_A));
    }
};

struct Run
{
    Reader In;
    std::unique_ptr<melonDS::NDS> Nds;
    Replayer* Rend = nullptr;
    u32 Line3dBuffer[256] {};
    u32 Screen[2][256] {};
    Counter Sprites, Lines, Output;
    u64 Frames = 0, LineCalls = 0;
    std::string Scene;
    u64 Record = 0;

    GPU& Gpu() { return Nds->GPU; }

    [[noreturn]] void Fail(const char* what)
    {
        fprintf(stderr, "r2dvec: scene %s, record %llu: the reference gives a different %s\n",
                Scene.c_str(), (unsigned long long)Record, what);
        exit(1);
    }

    void Expect(const void* got, size_t n, const char* what)
    {
        if (memcmp(got, In.Skip(n), n) != 0) Fail(what);
    }

    GPU2D& State()
    {
        GPU2D& engine = In.Peek32() ? Gpu().GPU2D_B : Gpu().GPU2D_A;
        GetState(In, engine);
        return engine;
    }

    void ExpectState(const GPU2D& engine)
    {
        Blob b;
        PutState(b, engine);
        Expect(b.bytes.data(), b.bytes.size(), "engine state");
    }

    void ExpectSprites(SoftRenderer2D& engine)
    {
        Blob b;
        PutSprites(b, engine);
        Expect(b.bytes.data(), b.bytes.size(), "sprite line");
    }

    u8* At(u8 region, u32 offset)
    {
        if (region == Line3d) return reinterpret_cast<u8*>(Line3dBuffer) + offset;
        return Memory(Gpu(), static_cast<Region>(region), offset);
    }

    void ClearMemory()
    {
        for (int r = 0; r < kRegions; r++)
            for (u32 offset = 0; offset < kRegionSize[r]; offset += 512)
                memset(At(r, offset), 0, kRegionSize[r] - offset < 512 ? kRegionSize[r] - offset : 512);
    }

    void Setup()
    {
        Nds = std::make_unique<melonDS::NDS>(melonDS::NDSArgs {}, nullptr);
        Nds->Reset();
        auto rend = std::make_unique<Replayer>(*Nds);
        Rend = rend.get();
        Gpu().SetRenderer(std::move(rend));
        // The renderer copies mapped VRAM over its flat views when a mapping
        // changes. Nothing is ever mapped here: run it once so that it has
        // nothing left to copy, then the views hold what the records say.
        for (int n = 0; n < 2; n++)
        {
            GPU2D& engine = n ? Gpu().GPU2D_B : Gpu().GPU2D_A;
            engine.SetEnabled(true);
            engine.ForcedBlank = 0;
            Rend->Engine(n).DrawScanline(0);
            Rend->Engine(n).DrawSprites(0);
        }
    }

    void Fresh()
    {
        const u32 num = In.Peek32();
        GPU2D& engine = num ? Gpu().GPU2D_B : Gpu().GPU2D_A;
        engine.Reset();
        engine.BlendAlpha = 0;
        ExpectState(engine);
    }

    void Step()
    {
        const u8 op = In.Get<u8>();
        const u32 addr = In.Get<u32>();
        const u32 value = In.Get<u32>();
        GPU2D& engine = State();
        Apply(Gpu(), engine, static_cast<StepOp>(op), addr, value);
        ExpectState(engine);
    }

    void Read()
    {
        const u8 width = In.Get<u8>();
        const u32 addr = In.Get<u32>();
        const u32 value = In.Get<u32>();
        GPU2D& engine = State();
        const u32 got = width == 1 ? engine.Read8(addr) : width == 2 ? engine.Read16(addr) : engine.Read32(addr);
        if (got != value) Fail("register value");
    }

    void DrawLine()
    {
        const u16 vcount = In.Get<u16>();
        GPU2D& engine = State();
        SoftRenderer2D& renderer = Rend->Engine(engine.Num);
        GetSprites(In, renderer);
        Gpu().VCount = vcount;
        static_cast<SoftRenderer&>(*Rend).*Access(peek::Output3D{}) = Line3dBuffer;
        Lines.Start();
        renderer.DrawScanline(vcount);
        Lines.Stop();
        LineCalls++;
        ExpectState(engine);
        auto& output = static_cast<SoftRenderer&>(*Rend).*Access(peek::Output2D{});
        Expect(output[engine.Num], sizeof(output[0]), "engine line");
        ExpectSprites(renderer);
    }

    void DrawSprites()
    {
        const u16 line = In.Get<u16>();
        GPU2D& engine = State();
        SoftRenderer2D& renderer = Rend->Engine(engine.Num);
        GetSprites(In, renderer);
        Sprites.Start();
        renderer.DrawSprites(line);
        Sprites.Stop();
        ExpectSprites(renderer);
    }

    void DrawOutput()
    {
        GPU& gpu = Gpu();
        SoftRenderer& base = *Rend;
        const u16 vcount = In.Get<u16>();
        gpu.VCount = vcount;
        gpu.MasterBrightnessA = In.Get<u16>();
        gpu.MasterBrightnessB = In.Get<u16>();
        gpu.CaptureCnt = In.Get<u32>();
        gpu.CaptureEnable = In.Get<u8>();
        gpu.ScreensEnabled = In.Get<u8>();
        gpu.VRAMMap_LCDC = In.Get<u16>();
        gpu.GPU2D_A.DispCnt = In.Get<u32>();
        gpu.GPU2D_B.DispCnt = In.Get<u32>();
        auto& output = base.*Access(peek::Output2D{});
        In.Copy(output, sizeof(output));
        base.*Access(peek::Output3D{}) = Line3dBuffer;
        for (int i = 0; i < 9; i++) gpu.VRAMDirty[i].Clear();

        Output.Start();
        if (vcount < 192)
        {
            (base.*Access(peek::DrawScanlineA{}))(vcount, Screen[0]);
            (base.*Access(peek::DrawScanlineB{}))(vcount, Screen[1]);
            if (gpu.CaptureEnable) (base.*Access(peek::DoCapture{}))(vcount);
        }
        else
        {
            for (int i = 0; i < 256; i++) Screen[0][i] = Screen[1][i] = 0x3F3F3F;
        }
        if (gpu.ScreensEnabled)
        {
            (base.*Access(peek::ExpandColor{}))(Screen[0]);
            (base.*Access(peek::ExpandColor{}))(Screen[1]);
        }
        else
        {
            for (int i = 0; i < 256; i++) Screen[0][i] = Screen[1][i] = 0xFF000000;
        }
        Output.Stop();

        Expect(Screen[0], sizeof(Screen[0]), "screen A row");
        Expect(Screen[1], sizeof(Screen[1]), "screen B row");
        const u32 block = In.Get<u32>();
        u32 marked = 0xFFFFFFFF;
        for (u32 bank = 0; bank < 9; bank++)
            for (u32 bit = 0; bit < 256; bit++)
                if (gpu.VRAMDirty[bank][bit]) marked = bank * 256 + bit;
        if (marked != block) Fail("captured block");
    }

    void Pass()
    {
        In.Rewind();
        while (!In.AtEnd())
        {
            const u8 tag = In.Get<u8>();
            Record++;
            switch (tag)
            {
            case 'N':
            {
                const u8 n = In.Get<u8>();
                Scene.assign(reinterpret_cast<const char*>(In.Skip(n)), n);
                ClearMemory();
                break;
            }
            case 'F': Frames++; break;
            case 'M':
            case 'E':
            {
                const u8 region = In.Get<u8>();
                const u32 offset = In.Get<u32>();
                const u32 length = In.Get<u32>();
                if (tag == 'M') In.Copy(At(region, offset), length);
                else Expect(At(region, offset), length, "captured memory");
                break;
            }
            case 'Z': Fresh(); break;
            case 'W': Step(); break;
            case 'R': Read(); break;
            case 'L': DrawLine(); break;
            case 'S': DrawSprites(); break;
            case 'O': DrawOutput(); break;
            case 'H':
            {
                std::vector<u8> banks(kRegionSize[Lcdc]);
                for (u32 bank = 0; bank < 4; bank++)
                    memcpy(&banks[bank << 17], Gpu().VRAM[bank], 1 << 17);
                if (Fnv1a(banks.data(), banks.size()) != In.Get<u64>()) Fail("LCDC content");
                break;
            }
            default: Fail("record tag");
            }
        }
    }
};

void Report(const char* name, const Counter& counter, u64 frames)
{
    u64 v[2];
    if (counter.Read(v))
        printf("%-8s %12llu instructions/frame %12llu cycles/frame\n", name,
               (unsigned long long)(v[0] / frames), (unsigned long long)(v[1] / frames));
    else
        printf("%-8s no hardware counters on this machine\n", name);
}

}

int Replay(const std::string& path, int rounds)
{
    auto run = std::make_unique<Run>();
    std::string err;
    if (!run->In.Open(path, err))
    {
        fprintf(stderr, "r2dvec: %s\n", err.c_str());
        return 1;
    }
    run->Setup();
    for (int i = 0; i < rounds; i++)
        run->Pass();
    // A file without frame marks counts as one frame per 2*192 engine lines.
    const u64 frames = run->Frames ? run->Frames : run->LineCalls / 384 ? run->LineCalls / 384 : 1;
    printf("reference reproduces %s (%llu frames x %d)\n", path.c_str(),
           (unsigned long long)(frames / rounds), rounds);
    Report("sprites", run->Sprites, frames);
    Report("lines", run->Lines, frames);
    Report("output", run->Output, frames);
    return 0;
}

}
