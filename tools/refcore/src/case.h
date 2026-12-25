// SPDX-License-Identifier: GPL-3.0-or-later
// A console that the constructed cases (`quirks`, `cases`) drive with register
// accesses and scheduler steps.
#pragma once

#include "stream.h"

#include <algorithm>

#ifdef REFCORE_HOOKS
#include "Args.h"
#include "NDS.h"

namespace refcore
{
struct Options;

struct ConstructedCase
{
    const char* name;
    void (*run)(class CaseNDS&);
};

// Writes DIR/NAME.stream for each case, each on a freshly booted console.
int WriteCases(const Options& o, const char* command, const ConstructedCase* cases, size_t count);

class CaseNDS : public StreamNDS
{
public:
    using StreamNDS::StreamNDS;

    // A register access made by CPU `cpu` (0 = ARM9, 1 = ARM7).
    void Write(int cpu, melonDS::u32 addr, melonDS::u32 val, int width = 32)
    {
        CurCPU = cpu;
        Stack.inTurn = true;
        if (width == 8) cpu ? ARM7Write8(addr, val) : ARM9Write8(addr, val);
        else if (width == 16) cpu ? ARM7Write16(addr, val) : ARM9Write16(addr, val);
        else cpu ? ARM7Write32(addr, val) : ARM9Write32(addr, val);
        Stack.inTurn = false;
    }

    void Read(int cpu, melonDS::u32 addr, int width = 32)
    {
        CurCPU = cpu;
        Stack.inTurn = true;
        if (width == 16) cpu ? ARM7Read16(addr) : ARM9Read16(addr);
        else cpu ? ARM7Read32(addr) : ARM9Read32(addr);
        Stack.inTurn = false;
    }

    // Lets `cycles` of CPU `cpu`'s clock pass without running anything.
    void Advance(int cpu, melonDS::u64 cycles)
    {
        if (cpu) ARM7Timestamp += cycles;
        else ARM9Timestamp += cycles << ARM9ClockShift;
    }

    // The end of a scheduler slice: a pass at system time `time` with the
    // ARM7 at `ts7`.
    void Pass(melonDS::u64 time, melonDS::u64 ts7)
    {
        CurCPU = 1;
        ARM9Timestamp = time << ARM9ClockShift;
        ARM7Timestamp = ts7;
        RunSystem(time);
    }

    // The DMA turn of the main loop: the channels of `cpu`, with a target
    // `cycles` of that CPU's system clock ahead.
    void DmaTurn(int cpu, melonDS::u32 cycles, int channels = 4)
    {
        CurCPU = cpu;
        melonDS::u64& target = cpu ? ARM7Target : ARM9Target;
        const melonDS::ARM& arm = cpu ? (melonDS::ARM&)ARM7 : (melonDS::ARM&)ARM9;
        target = cpu ? ARM7Timestamp + cycles : ARM9Timestamp + (melonDS::u64(cycles) << ARM9ClockShift);
        REFCORE_NOTE(Turn, CPU, 1, arm.Halted | arm.IRQ << 8, (melonDS::u32)target, (melonDS::u32)(target >> 32));
        DMAs[cpu * 4].Run();
        for (int i = 1; i < channels; i++)
            if (cpu || !(CPUStop & melonDS::CPUStop_GXStall)) DMAs[cpu * 4 + i].Run();
        REFCORE_NOTE(TurnEnd, CPU, 1, arm.Halted | arm.IRQ << 8);
    }

    // DMA turns of `cpu` until none of its channels runs, running the geometry
    // engine while its FIFO stalls them.
    void FinishDma(int cpu, melonDS::u32 cycles = 1 << 20)
    {
        const melonDS::u32 mask = cpu ? melonDS::CPUStop_DMA7 : melonDS::CPUStop_DMA9;
        while (CPUStop & mask)
        {
            if (!cpu && (CPUStop & melonDS::CPUStop_GXStall)) RunGeometry(10000);
            else DmaTurn(cpu, cycles);
        }
    }

    // The 3D catch-up of the main loop, `cycles` of the system clock later.
    void RunGeometry(melonDS::u32 cycles)
    {
        CurCPU = 0;
        Advance(0, cycles);
        GPU.GPU3D.Run();
    }

    // The main loop without the CPUs, for `cycles` of the system clock: DMA
    // turns up to the next event, the geometry engine, then the scheduler
    // pass. A slice ends at the next event, not after 64 cycles, which keeps
    // the streams small.
    void Run(melonDS::u64 cycles)
    {
        const melonDS::u64 end = SysTimestamp + cycles;
        while (SysTimestamp < end)
        {
            melonDS::u64 target = end;
            for (int i = 0; i < melonDS::Event_MAX; i++)
                if (SchedListMask & (1 << i)) target = std::min(target, SchedList[i].Timestamp);

            if (ARM9Timestamp >> ARM9ClockShift < target)
            {
                if (CPUStop & melonDS::CPUStop_DMA9 && !(CPUStop & melonDS::CPUStop_GXStall))
                    DmaTurn(0, target - (ARM9Timestamp >> ARM9ClockShift));
                ARM9Timestamp = std::max(ARM9Timestamp, target << ARM9ClockShift);
            }
            CurCPU = 0;
            GPU.GPU3D.Run();

            if (ARM7Timestamp < target)
            {
                if (CPUStop & melonDS::CPUStop_DMA7) DmaTurn(1, target - ARM7Timestamp);
                ARM7Timestamp = std::max(ARM7Timestamp, target);
            }
            CurCPU = 1;
            RunSystem(target);
        }
    }

    // Whole frames of the LCD, which raise the video start signals.
    void Frames(int count)
    {
        for (int i = 0; i < count; i++)
        {
            GPU.StartFrame();
            Run(263 * 2130);
        }
    }

    // One step of the main loop in sleep mode.
    void SleepStep(melonDS::u64 time)
    {
        ARM9Timestamp = time << ARM9ClockShift;
        ARM7Timestamp = time;
        TimerTimestamp[0] = TimerTimestamp[1] = time;
        GPU.GPU3D.Timestamp = time;
        RunSystemSleep(time);
    }

    melonDS::u64 When(int event) const { return SchedList[event].Timestamp; }
};
}
#endif
