// SPDX-License-Identifier: GPL-3.0-or-later
// `quirks`: register writes and scheduler steps that force each scheduler quirk
// on a freshly booted console, plus the FIFO stall, a DMA cut short and sleep
// mode. Each case writes a boundary stream; scripts/quirks.py finds its
// behaviour in it, and `join` can follow it. Needs a REFCORE_HOOKS=ON build.
#include "stream.h"

#include <cstdio>

#include <sys/stat.h>

#include "commands.h"

#ifdef REFCORE_HOOKS
#include "Args.h"
#include "NDS.h"
#endif

using namespace melonDS;

namespace refcore
{

#ifndef REFCORE_HOOKS

int CmdQuirks(const Options&)
{
    fprintf(stderr, "refcore: quirks needs a REFCORE_HOOKS=ON build\n");
    return 2;
}

#else

namespace
{

class CaseNDS : public StreamNDS
{
public:
    using StreamNDS::StreamNDS;

    // A register access made by CPU `cpu` (0 = ARM9, 1 = ARM7).
    void Write(int cpu, u32 addr, u32 val, int width = 32)
    {
        CurCPU = cpu;
        Stack.inTurn = true;
        if (width == 8) cpu ? ARM7Write8(addr, val) : ARM9Write8(addr, val);
        else if (width == 16) cpu ? ARM7Write16(addr, val) : ARM9Write16(addr, val);
        else cpu ? ARM7Write32(addr, val) : ARM9Write32(addr, val);
        Stack.inTurn = false;
    }

    void Read(int cpu, u32 addr)
    {
        CurCPU = cpu;
        Stack.inTurn = true;
        cpu ? ARM7Read32(addr) : ARM9Read32(addr);
        Stack.inTurn = false;
    }

    // The end of a scheduler slice: a pass at system time `time` with the
    // ARM7 at `ts7`.
    void Pass(u64 time, u64 ts7)
    {
        CurCPU = 1;
        ARM9Timestamp = time << ARM9ClockShift;
        ARM7Timestamp = ts7;
        RunSystem(time);
    }

    // One turn of the main loop that runs the ARM9's DMA 0.
    void DMATurn()
    {
        CurCPU = 0;
        ARM9Target = ARM9Timestamp + (10000 << ARM9ClockShift);
        REFCORE_NOTE(Turn, CPU, 1, ARM9.Halted | ARM9.IRQ << 8, (u32)ARM9Target, (u32)(ARM9Target >> 32));
        DMAs[0].Run();
        REFCORE_NOTE(TurnEnd, CPU, 1, ARM9.Halted | ARM9.IRQ << 8);
    }

    // One step of the main loop in sleep mode.
    void SleepStep(u64 time)
    {
        ARM9Timestamp = time << ARM9ClockShift;
        ARM7Timestamp = time;
        TimerTimestamp[0] = TimerTimestamp[1] = time;
        GPU.GPU3D.Timestamp = time;
        RunSystemSleep(time);
    }

    u64 When(int event) const { return SchedList[event].Timestamp; }
};

// Channel 0 plays the sample -1 in a loop and capture 0 writes the left mixer,
// which is then -1 as well, to the word at `target`.
void CaptureInto(CaseNDS& n, u32 target)
{
    n.Write(1, 0x04000304, 3, 16);            // POWCNT2: sound and Wi-Fi on
    for (u32 a = 0x02000000; a < 0x02000010; a += 4) n.Write(1, a, 0xFFFFFFFF);
    n.Write(1, 0x04000500, 0x807F, 16);       // master enable, full volume
    n.Write(1, 0x04000404, 0x02000000);       // SOUND0SAD
    n.Write(1, 0x04000408, 0xFE00);           // SOUND0TMR, SOUND0PNT
    n.Write(1, 0x0400040C, 4);                // SOUND0LEN
    n.Write(1, 0x04000400, 0xA800007F);       // start: PCM16, loop, left
    n.Write(1, 0x04000418, 0xFE00, 16);       // SOUND1TMR also clocks capture 0
    n.Write(1, 0x04000510, target);
    n.Write(1, 0x04000514, 1, 16);
    n.Write(1, 0x04000508, 0x80, 8);          // capture 0: on, 16 bits, loop
}

// Passes at the next 32 sound mixes, with the ARM7 `ahead` cycles past each.
void Mixes(CaseNDS& n, u64 ahead)
{
    for (int i = 0; i < 32; i++) n.Pass(n.When(Event_SPU), n.When(Event_SPU) + ahead);
}

const struct { const char* name; void (*run)(CaseNDS&); } kCases[] = {
    // The sound mix, event 1, captures a 1 into W_POWER_US and so cancels the
    // Wi-Fi event, id 2, which is due in the same pass.
    {"cancelled-fires", [](CaseNDS& n) {
        CaptureInto(n, 0x04808034);
        n.Write(1, 0x04808036, 0, 16);        // W_POWER_US: Wi-Fi on
        Mixes(n, 0);
    }},
    // A pass four mix periods late: the mix is due again after firing once.
    {"due-not-fired", [](CaseNDS& n) {
        n.Pass(n.When(Event_SPU) + 4096, n.When(Event_SPU) + 4096);
    }},
    // ROMCTRL bit 31 cleared and set again while the transfer runs.
    {"dropped-schedule", [](CaseNDS& n) {
        n.Write(0, 0x04000204, 0, 16);        // EXMEMCNT: the ARM9 owns the card slot
        n.Write(0, 0x040001A0, 0x8000, 16);   // AUXSPICNT: slot on, ROM mode
        n.Write(0, 0x040001A4, 0x80000000);
        n.Write(0, 0x040001A4, 0);
        n.Write(0, 0x040001A4, 0x80000000);
    }},
    // The sound mix captures into SPICNT and SPIDATA, which starts a transfer
    // timed from the ARM7 timestamp, past the pass.
    {"cpu-time-now", [](CaseNDS& n) {
        CaptureInto(n, 0x040001C0);
        Mixes(n, 100);
    }},
    // An immediate DMA stops a CPU that is halted.
    {"halt-ignored", [](CaseNDS& n) {
        n.Write(1, 0x04000301, 0x80, 8);      // HALTCNT
        n.Write(1, 0x040000B0, 0x02000000);
        n.Write(1, 0x040000B4, 0x02000100);
        n.Write(1, 0x040000B8, 0x84000001);   // enable, 32 bits, immediate, one word
    }},
    // A timer overflows long before anything runs the timers.
    {"late-timer", [](CaseNDS& n) {
        n.Write(0, 0x04000100, 0x00C0FFF0);   // TM0: reload 0xFFF0, IRQ, start
        n.ARM9Timestamp += 1000 << n.ARM9ClockShift;
        n.Read(0, 0x04000214);                // IF: nothing yet
        n.RunTimers(0);
        n.Read(0, 0x04000214);
    }},
    // The command FIFO drains, and a DMA waiting for that starts, only when
    // the geometry engine is run.
    {"late-3d", [](CaseNDS& n) {
        n.Write(0, 0x04000304, 0x820F, 16);   // POWCNT1: everything on
        for (int i = 0; i < 150; i++) n.Write(0, 0x04000440, 0);   // MTX_MODE
        n.Write(0, 0x040000B0, 0x02000000);
        n.Write(0, 0x040000B4, 0x04000400);
        n.Write(0, 0x040000B8, 0xBC400001);   // DMA 0: GXFIFO mode, one word
        n.ARM9Timestamp += 100000 << n.ARM9ClockShift;
        n.GPU.GPU3D.Run();
    }},
    // A DMA of 400 commands fills the command FIFO, stalls, and finishes once
    // the engine has drained it.
    {"fifo-stall", [](CaseNDS& n) {
        n.Write(0, 0x04000304, 0x820F, 16);   // POWCNT1: everything on
        n.Write(0, 0x040000B0, 0x02300000);
        n.Write(0, 0x040000B4, 0x04000440);   // MTX_MODE
        n.Write(0, 0x040000B8, 0x85400190);   // immediate, 32 bits, both fixed, 400 words
        n.DMATurn();
        n.ARM9Timestamp += 100000 << n.ARM9ClockShift;
        n.GPU.GPU3D.Run();
        n.DMATurn();
    }},
    // Each write to DIV_NUMER starts a division, whose event pulls in the end
    // of the turn: a DMA of 64 words there is cut short and goes on next turn.
    {"cut-dma", [](CaseNDS& n) {
        n.Write(0, 0x040000B0, 0x02000000);
        n.Write(0, 0x040000B4, 0x04000290);   // DIV_NUMER
        n.Write(0, 0x040000B8, 0x85400040);   // immediate, 32 bits, both fixed, 64 words
        n.DMATurn();
        n.DMATurn();
    }},
    // Sleep mode moves the timers along without running them.
    {"sleep", [](CaseNDS& n) {
        n.Write(1, 0x04000100, 0x00800000, 32);   // TM0 of the ARM7: start
        n.Write(1, 0x04000301, 0xC0, 8);          // HALTCNT: sleep
        n.SleepStep(n.When(Event_LCD) + 10000);
        n.Read(1, 0x04000100);                    // the counter has not moved
    }},
};

} // namespace

int CmdQuirks(const Options& o)
{
    if (o.dir.empty()) { fprintf(stderr, "refcore: quirks needs --dir\n"); return 2; }
    mkdir(o.dir.c_str(), 0777);
    Config cfg = o.cfg;
    cfg.makeConsole = [](NDSArgs&& args) -> std::unique_ptr<NDS> { return std::make_unique<CaseNDS>(std::move(args)); };
    for (const auto& c : kCases)
    {
        Machine m;
        std::string err;
        if (!m.Setup(cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
        CaseNDS& n = static_cast<CaseNDS&>(m.Nds());
        NDS::Current = &n;
        if (!StartStream(n, o.dir + "/" + c.name + ".stream", 0)) return 1;
        StreamBeginFrame();
        c.run(n);
        StreamEndFrame(0);
        if (!FinishStream()) { fprintf(stderr, "refcore: stream not written\n"); return 1; }
    }
    return 0;
}

#endif
}
