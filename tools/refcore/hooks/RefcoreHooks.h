// SPDX-License-Identifier: GPL-3.0-or-later
// Observing hooks compiled into the patched core copy (REFCORE_HOOKS=ON only).
// The hooks only read emulator state. A null pointer means "off".
#pragma once

#ifdef REFCORE_HOOKS
#include <cstdint>
#include <iterator>

namespace melonDS { class ARM; }

namespace refcore_hooks
{
enum EventKind : uint32_t
{
    Event_IRQSet = 1,   // a = cpu, b = irq number
    Event_IRQTaken,     // a = cpu, b = R15 at entry
    Event_DMAStart,     // a = cpu<<8 | channel, b = source, c = destination (d = control)
    Event_Scheduler,    // a = event id, b = function id, c = parameter
    Event_IOWrite,      // a = cpu<<8 | width in bits, b = address, c = value
};

// Called with the instruction already fetched and not yet executed.
extern void (*Insn)(melonDS::ARM* cpu);
extern void (*Event)(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
extern void (*Audio)(int16_t left, int16_t right);
// The scheduler calls Execute() on a CPU (begin) and returns from it.
extern void (*Turn)(uint32_t cpu, bool begin);

// The boundary stream: calls between the CPUs, the scheduler and the devices.
// STREAM.md gives the arguments of each kind. The names are written into every
// stream, so this list is their only definition. The kinds from Pictures on are
// the picture records, which a recording may leave out.
#define REFCORE_KINDS(X) \
    X(Frame) X(Turn) X(TurnEnd) X(Read) X(Write) \
    X(Pass) X(Fire) X(Schedule) X(Cancel) \
    X(SetIRQ) X(ClearIRQ) X(IRQLine) \
    X(Stop) X(Resume) X(Halt) X(GXStall) X(GXUnstall) X(Sleep) \
    X(DMACheck) X(DMAStopMode) X(DMAInMode) X(DMAStart) X(DMARun) X(DMAStall) \
    X(Timers) X(TimerOverflow) \
    X(GXRun) X(GXCycles) X(GXCheckIRQ) X(GXCheckDMA) X(GXVBlank) X(GXEnable) X(GXXPos) \
    X(StartFrame) X(BlankFrame) X(Restart3D) X(LCDPower) \
    X(CartDMA) X(CartSelect) X(SPUPower) X(Sample) X(WifiPower) X(MapWRAM) \
    X(Keys) X(Touch) X(Capture) \
    X(Pictures) X(GXCommand) X(GXFinishWork) X(SubmitPolygon) X(RenderList) X(VRAMFlat) \
    X(RenderFrame) X(ScanlineFinalPass) X(DrawSprites) X(DrawScanline) X(OutputLine) X(FinishFrame)

#define REFCORE_TAGS(X) \
    X(CPU) X(Sched) X(IRQ) X(Timer) X(DMA) X(IPC) X(Cart) X(GX) X(SPU) X(SPI) X(RTC) X(Wifi) \
    X(LCD) X(GPU2D) X(VRAM) X(Math) X(Keys) X(MemCtl) X(GBA) X(RAM) X(Host) X(Other) \
    X(Geometry) X(Raster) X(Views) X(Sprites) X(Lines2D) X(Output)

#define REFCORE_ENUM_KIND(n) Kind_##n,
enum Kind : uint8_t { Kind_None, REFCORE_KINDS(REFCORE_ENUM_KIND) Kind_Count };
#define REFCORE_ENUM_TAG(n) Tag_##n,
enum Tag : uint8_t { REFCORE_TAGS(REFCORE_ENUM_TAG) Tag_Count };

// Opens a call. True means the function must not run: a join is driving one
// device and this call goes to another.
extern bool (*Enter)(Kind kind, Tag to, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
// Closes the innermost call.
extern void (*Leave)();
// Sets argument d of the innermost call: the value it returns.
extern void (*Result)(uint32_t value);
// Sets argument c of the innermost call.
extern void (*ResultC)(uint32_t value);

// The hash a picture record holds: the low 32 bits of XXH64 with seed 0. The
// patched core defines it (GPU.cpp).
uint32_t Hash(const void* data, size_t size);

struct Call
{
    bool open = false;
    bool skip = false;
    Call(Kind kind, Tag to, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0)
    {
        if (Enter) [[unlikely]] { open = true; skip = Enter(kind, to, a, b, c, d); }
    }
    ~Call() { if (open) [[unlikely]] Leave(); }
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;
};

// The device that owns a scheduler event, by the ids in NDS.h.
inline Tag EventTag(int id)
{
    static const Tag tags[] = {Tag_LCD, Tag_SPU, Tag_Wifi, Tag_RTC, Tag_LCD, Tag_Cart, Tag_Cart,
                               Tag_Cart, Tag_Cart, Tag_SPI, Tag_Math, Tag_Math};
    return id < (int)std::size(tags) ? tags[id] : Tag_Other;
}
}

#define REFCORE_INSN(cpu) \
    do { if (refcore_hooks::Insn) [[unlikely]] refcore_hooks::Insn(cpu); } while (0)
#define REFCORE_EVENT(kind, a, b, c, d) \
    do { if (refcore_hooks::Event) [[unlikely]] refcore_hooks::Event(refcore_hooks::kind, a, b, c, d); } while (0)
#define REFCORE_AUDIO(l, r) \
    do { if (refcore_hooks::Audio) [[unlikely]] refcore_hooks::Audio(l, r); } while (0)
#define REFCORE_TURN(cpu, begin) \
    do { if (refcore_hooks::Turn) [[unlikely]] refcore_hooks::Turn(cpu, begin); } while (0)

// A call that stays open to the end of the enclosing block.
#define REFCORE_CALL(kind, tag, ...) \
    refcore_hooks::Call refcoreCall(refcore_hooks::Kind_##kind, refcore_hooks::Tag_##tag, ##__VA_ARGS__)
// The same at the top of a device's void function, which a join may leave out.
#define REFCORE_DEVICE(kind, tag, ...) \
    REFCORE_CALL(kind, tag, ##__VA_ARGS__); \
    if (refcoreCall.skip) return
// A record with nothing inside it.
#define REFCORE_NOTE(kind, tag, ...) \
    do { REFCORE_CALL(kind, tag, ##__VA_ARGS__); } while (0)
#endif
