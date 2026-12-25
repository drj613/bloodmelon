// SPDX-License-Identifier: GPL-3.0-or-later
// `run --stream`: records the boundary stream. Needs a REFCORE_HOOKS=ON build.
#include "stream.h"

#include <cstring>

#ifdef REFCORE_HOOKS
#include "Args.h"

using namespace refcore_hooks;

namespace refcore_hooks
{
bool (*Enter)(Kind, Tag, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Leave)() = nullptr;
void (*Result)(uint32_t) = nullptr;
void (*ResultC)(uint32_t) = nullptr;
}
#endif

using namespace melonDS;

namespace refcore
{

#ifndef REFCORE_HOOKS

std::unique_ptr<NDS> MakeStreamConsole(NDSArgs&&) { return nullptr; }
bool StartStream(NDS&, const std::string&, u64, bool) { return false; }
void StreamBeginFrame() {}
void StreamEndFrame(u64) {}
bool FinishStream() { return false; }

#else

std::string StreamNames()
{
#define NAME(n) " " #n
    return "None" REFCORE_KINDS(NAME) "\n" + std::string(REFCORE_TAGS(NAME)).substr(1) + "\n";
#undef NAME
}

// GBATEK's IO map, as offsets from 0x04000000. The 3D and sound registers
// depend on the CPU and are handled apart.
static const struct { u16 first, last; Tag tag; } kIo[] = {
    {0x000, 0x003, Tag_GPU2D}, {0x004, 0x007, Tag_LCD}, {0x008, 0x05F, Tag_GPU2D},
    {0x060, 0x063, Tag_Raster}, {0x064, 0x06B, Tag_LCD}, {0x06C, 0x06F, Tag_Output},
    {0x0B0, 0x0EF, Tag_DMA}, {0x100, 0x10F, Tag_Timer}, {0x130, 0x133, Tag_Keys},
    {0x136, 0x137, Tag_Keys}, {0x138, 0x13B, Tag_RTC}, {0x180, 0x18F, Tag_IPC},
    {0x1A0, 0x1BF, Tag_Cart}, {0x1C0, 0x1C3, Tag_SPI}, {0x204, 0x207, Tag_MemCtl},
    {0x208, 0x217, Tag_IRQ}, {0x240, 0x246, Tag_VRAM}, {0x247, 0x247, Tag_MemCtl},
    {0x248, 0x249, Tag_VRAM}, {0x280, 0x2BF, Tag_Math}, {0x300, 0x308, Tag_MemCtl},
    {0x1000, 0x106B, Tag_GPU2D}, {0x106C, 0x106F, Tag_Output},
};

Tag AddressTag(int cpu, u32 addr)
{
    switch (addr >> 24)
    {
    case 0x02: case 0x03: return Tag_RAM;
    case 0x04: break;
    case 0x05: case 0x07: return Tag_GPU2D;
    case 0x06: return Tag_VRAM;
    case 0x08: case 0x09: case 0x0A: return Tag_GBA;
    default: return LocalAccess(cpu, addr, false) ? Tag_RAM : Tag_Other;
    }
    if (addr >= 0x04800000) return Tag_Wifi;
    if (addr == 0x04100000) return Tag_IPC;
    if (addr == 0x04100010) return Tag_Cart;
    u32 offset = addr - 0x04000000;
    // the 3D engine's registers: the rasteriser's, the command FIFO's with
    // GXSTAT, then the geometry engine's
    if (!cpu && offset >= 0x320 && offset < 0x6A4)
        return offset < 0x400 ? Tag_Raster : offset < 0x604 ? Tag_GX : Tag_Geometry;
    if (cpu && offset >= 0x400 && offset < 0x520) return Tag_SPU;
    for (const auto& r : kIo)
        if (offset >= r.first && offset <= r.last) return r.tag;
    return Tag_Other;
}

StreamRec CallStack::Record(const NDS& nds, Kind kind, Tag to, u32 a, u32 b, u32 c, u32 d)
{
    if (kind == Kind_TurnEnd) inTurn = false;
    Tag from = Tag_Sched;
    if (!open.empty()) from = (Tag)open.back();
    else if (kind == Kind_Keys || kind == Kind_Touch || kind == Kind_Frame || kind == Kind_Pictures) from = Tag_Host;
    else if (inTurn) from = Tag_CPU;
    if (kind == Kind_Turn) inTurn = a == 0;
    return {kind, from, to, (u8)open.size(), (u8)nds.CurCPU, {}, nds.ARM9Timestamp, nds.ARM7Timestamp, a, b, c, d};
}

StreamNDS::StreamNDS(NDSArgs&& args) : NDS(std::move(args), nullptr) {}

void StreamNDS::CheckDMAs(u32 cpu, u32 mode)
{
    REFCORE_DEVICE(DMACheck, DMA, cpu, mode);
    NDS::CheckDMAs(cpu, mode);
}

void StreamNDS::StopDMAs(u32 cpu, u32 mode)
{
    REFCORE_DEVICE(DMAStopMode, DMA, cpu, mode);
    NDS::StopDMAs(cpu, mode);
}

bool StreamNDS::DMAsInMode(u32 cpu, u32 mode) const
{
    REFCORE_CALL(DMAInMode, DMA, cpu, mode);
    bool result = refcoreCall.skip ? Answer() : NDS::DMAsInMode(cpu, mode);
    if (refcoreCall.open) Result(result);
    return result;
}

namespace
{

struct Recorder
{
    FILE* file = nullptr;
    StreamNDS* nds = nullptr;
    bool failed = false;
    bool pictures = false;
    bool declared = false;      // the Pictures record is written
    // A record is written once the outermost call around it has closed, since
    // a call's result is known only when it returns.
    std::vector<StreamRec> pending;
    std::vector<size_t> open;   // index in pending of each open call, or kLeftOut
} W;

constexpr size_t kLeftOut = SIZE_MAX;   // an open call that gets no record

bool OnEnter(Kind kind, Tag to, u32 a, u32 b, u32 c, u32 d)
{
    CallStack& stack = W.nds->Stack;
    if (!W.pictures && IsPicture(kind))
    {
        W.open.push_back(kLeftOut);
        return false;
    }
    W.open.push_back(W.pending.size());
    W.pending.push_back(stack.Record(*W.nds, kind, to, a, b, c, d));
    stack.open.push_back(to);
    return false;
}

void OnLeave()
{
    if (W.open.back() != kLeftOut) W.nds->Stack.open.pop_back();
    W.open.pop_back();
    if (!W.open.empty()) return;
    if (fwrite(W.pending.data(), sizeof(StreamRec), W.pending.size(), W.file) != W.pending.size()) W.failed = true;
    W.pending.clear();
}

void OnResult(u32 value)
{
    if (W.open.back() != kLeftOut) W.pending[W.open.back()].d = value;
}

void OnResultC(u32 value)
{
    if (W.open.back() != kLeftOut) W.pending[W.open.back()].c = value;
}

} // namespace

std::unique_ptr<NDS> MakeStreamConsole(NDSArgs&& args)
{
    return std::make_unique<StreamNDS>(std::move(args));
}

bool StartStream(NDS& nds, const std::string& path, u64 frame, bool pictures)
{
    W.nds = static_cast<StreamNDS*>(&nds);
    W.pictures = pictures;
    W.declared = false;
    W.file = fopen(path.c_str(), "wb");
    if (!W.file) { fprintf(stderr, "refcore: cannot write %s\n", path.c_str()); return false; }
    static char iobuf[1 << 20];
    setvbuf(W.file, iobuf, _IOFBF, sizeof(iobuf));
    std::string names = StreamNames();
    StreamHeader h {{'R', 'C', 'S', 'T', 'R', 'M', '0', '1'}, sizeof(StreamRec), (u32)names.size(), frame};
    if (fwrite(&h, sizeof(h), 1, W.file) != 1 || fwrite(names.data(), 1, names.size(), W.file) != names.size())
        W.failed = true;
    return true;
}

void StreamBeginFrame()
{
    if (!W.file) return;
    refcore_hooks::Enter = OnEnter;
    refcore_hooks::Leave = OnLeave;
    refcore_hooks::Result = OnResult;
    refcore_hooks::ResultC = OnResultC;
    if (W.pictures && !W.declared)
    {
        // tells a reader that the picture records follow
        REFCORE_NOTE(Pictures, Host);
        W.declared = true;
    }
}

void StreamEndFrame(u64 frame)
{
    if (!W.file) return;
    u64 sys = W.nds->SysTs();
    REFCORE_NOTE(Frame, Host, (u32)frame, 0, (u32)sys, (u32)(sys >> 32));
    refcore_hooks::Enter = nullptr;
}

bool FinishStream()
{
    if (!W.file) return false;
    bool ok = !W.failed && W.open.empty() && !ferror(W.file);
    ok = fclose(W.file) == 0 && ok;
    W.file = nullptr;
    return ok;
}

#endif
}
