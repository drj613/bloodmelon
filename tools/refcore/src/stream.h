// SPDX-License-Identifier: GPL-3.0-or-later
// The boundary stream: every call between the CPUs, the scheduler and the
// devices, in order. STREAM.md describes the format.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "oracle.h"

#ifdef REFCORE_HOOKS
#include "NDS.h"
#include "RefcoreHooks.h"
#endif

namespace melonDS { struct NDSArgs; }

namespace refcore
{
struct Options;

// A console that can record the stream (hooks build only, else null).
std::unique_ptr<melonDS::NDS> MakeStreamConsole(melonDS::NDSArgs&& args);

// Opens `path`; `frame` is the number of the next frame. Without `pictures` the
// stream holds no picture records.
bool StartStream(melonDS::NDS& nds, const std::string& path, u64 frame, bool pictures);
// Recording is on between these two, so reading the console is not recorded.
void StreamBeginFrame();
void StreamEndFrame(u64 frame);
// Closes the stream. False if any write failed.
bool FinishStream();

int CmdJoin(const Options&);
int CmdQuirks(const Options&);
int CmdCases(const Options&);
int CmdPictures(const Options&);

#ifdef REFCORE_HOOKS
// Little-endian, 40 bytes.
struct StreamRec
{
    u8 kind;
    u8 from, to;
    u8 depth;      // open calls around this one
    u8 cpu;        // NDS::CurCPU: 0 in the ARM9 half of a slice, 1 in the ARM7 half
    u8 zero[3];
    u64 ts9, ts7;
    u32 a, b, c, d;
};
static_assert(sizeof(StreamRec) == 40);

struct StreamHeader
{
    char magic[8];    // RCSTRM01
    u32 recordSize;   // 40
    u32 namesSize;    // bytes of the name lists that follow
    u64 frame;        // number of the first recorded frame
};
static_assert(sizeof(StreamHeader) == 24);

// The kind names and the tag names, each list on one line, in enum order.
std::string StreamNames();

// The picture records are the kinds from Pictures on.
inline bool IsPicture(u8 kind) { return kind >= refcore_hooks::Kind_Pictures; }

// The device behind a bus address.
refcore_hooks::Tag AddressTag(int cpu, u32 addr);

// The calls that are open. They give a new record its caller and depth.
struct CallStack
{
    std::vector<u8> open;   // the tag each open call went to
    bool inTurn = false;    // inside Execute()

    bool FromCpu() const { return open.empty() && inTurn; }
    // The record of a call made now. Does not open it.
    StreamRec Record(const melonDS::NDS& nds, refcore_hooks::Kind kind, refcore_hooks::Tag to,
                     u32 a, u32 b, u32 c, u32 d);
};

// A console whose bus and DMA entry points are calls of the stream, too.
class StreamNDS : public melonDS::NDS
{
public:
    explicit StreamNDS(melonDS::NDSArgs&& args);

    CallStack Stack;
    u64 SysTs() const { return SysTimestamp; }

#define STREAM_BUS(NUM, ARMN) \
    u8 ARMN##Read8(u32 a) override { return Read(NUM, 8, a, [&] { return (u32)NDS::ARMN##Read8(a); }); } \
    u16 ARMN##Read16(u32 a) override { return Read(NUM, 16, a, [&] { return (u32)NDS::ARMN##Read16(a); }); } \
    u32 ARMN##Read32(u32 a) override { return Read(NUM, 32, a, [&] { return NDS::ARMN##Read32(a); }); } \
    void ARMN##Write8(u32 a, u8 v) override { Write(NUM, 8, a, v, [&] { NDS::ARMN##Write8(a, v); }); } \
    void ARMN##Write16(u32 a, u16 v) override { Write(NUM, 16, a, v, [&] { NDS::ARMN##Write16(a, v); }); } \
    void ARMN##Write32(u32 a, u32 v) override { Write(NUM, 32, a, v, [&] { NDS::ARMN##Write32(a, v); }); }

    STREAM_BUS(0, ARM9)
    STREAM_BUS(1, ARM7)
#undef STREAM_BUS

    void CheckDMAs(u32 cpu, u32 mode) override;
    void StopDMAs(u32 cpu, u32 mode) override;
    bool DMAsInMode(u32 cpu, u32 mode) const override;

protected:
    // What a call that did not run returns.
    virtual u32 Answer() const { return 0; }

private:
    // The registers see an address aligned to the access (NDS::ARM9Write16 and its
    // neighbours), so that picks the device. The record keeps the address as given.
    static u32 Aligned(u32 width, u32 addr) { return addr & ~(width / 8 - 1); }

    // A CPU's own RAM and BIOS accesses cross no boundary.
    template <typename Base> u32 Read(int cpu, u32 width, u32 addr, Base base)
    {
        if (!refcore_hooks::Enter || (Stack.FromCpu() && LocalAccess(cpu, addr, false))) return base();
        refcore_hooks::Call call(refcore_hooks::Kind_Read, AddressTag(cpu, Aligned(width, addr)), addr, width, cpu);
        u32 value = call.skip ? Answer() : base();
        refcore_hooks::Result(value);
        return value;
    }

    template <typename Base> void Write(int cpu, u32 width, u32 addr, u32 value, Base base)
    {
        if (!refcore_hooks::Enter || (Stack.FromCpu() && LocalAccess(cpu, addr, true))) return base();
        refcore_hooks::Call call(refcore_hooks::Kind_Write, AddressTag(cpu, Aligned(width, addr)), addr, width, cpu, value);
        if (!call.skip) base();
    }
};
#endif
}
