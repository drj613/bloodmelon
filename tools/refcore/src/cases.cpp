// SPDX-License-Identifier: GPL-3.0-or-later
// `cases`: register writes that take the DMA channels and the timers through
// the paths a recorded game leaves out. Each case writes a boundary stream for
// `join` to follow. Needs a REFCORE_HOOKS=ON build.
#include "case.h"

#include <cstdio>
#include <iterator>

#include "commands.h"

using namespace melonDS;

namespace refcore
{

#ifndef REFCORE_HOOKS

int CmdCases(const Options&)
{
    fprintf(stderr, "refcore: cases needs a REFCORE_HOOKS=ON build\n");
    return 2;
}

#else

namespace
{

// DMAxCNT. ARM9 channels take a 3-bit start mode at bit 27, ARM7 channels a
// 2-bit one at bit 28.
constexpr u32 Enable = 1u << 31, Irq = 1u << 30, Word = 1u << 26, Repeat = 1u << 25;
enum Step : u32 { Inc, Dec, Fixed, Reload };   // Reload is the destination's; 3 is forbidden for the source
constexpr u32 DstStep(u32 step) { return step << 21; }
constexpr u32 SrcStep(u32 step) { return step << 23; }
constexpr u32 Mode9(u32 mode) { return mode << 27; }
constexpr u32 Mode7(u32 mode) { return mode << 28; }
enum : u32 { Immediate9, VBlank9, HBlank9, DisplayStart, MainMemoryDisplay, Cart9, GbaSlot9, GxFifo };
enum : u32 { Immediate7, VBlank7, Cart7, Wireless7 };

constexpr u32 MainRam = 0x02100000, Wram9 = 0x03000000, Wram7 = 0x03800000;
constexpr u32 Regs(int ch) { return 0x040000B0 + ch * 12; }

void Set(CaseNDS& n, int cpu, int ch, u32 src, u32 dst, u32 cnt)
{
    n.Write(cpu, Regs(ch), src);
    n.Write(cpu, Regs(ch) + 4, dst);
    n.Write(cpu, Regs(ch) + 8, cnt);
}

void ReadRegs(CaseNDS& n, int cpu)
{
    for (int ch = 0; ch < 4; ch++)
        for (u32 r = 0; r < 12; r += 4) n.Read(cpu, Regs(ch) + r);
}

// One address in every region with its own timing. IO addresses are unused ones.
const u32 kRegions[2][10] = {
    // main RAM, WRAM, IO, palette, VRAM, OAM, GBA ROM, GBA RAM, BIOS, nothing
    {MainRam, Wram9, 0x04000140, 0x05000000, 0x06800000, 0x07000000, 0x08000000, 0x0A000000, 0xFFFF0000, 0x01000000},
    // main RAM, WRAM, IO, Wi-Fi 0, Wi-Fi 1, VRAM, GBA ROM, GBA RAM, BIOS, nothing
    {MainRam, Wram7, 0x04000140, 0x04804000, 0x0480C000, 0x06000000, 0x08000000, 0x0A000000, 0x00000000, 0x01000000},
};

// GBA slot and Wi-Fi waitstates, and which CPU owns the slot.
void SetBusTimings(CaseNDS& n, int gbaOwner, bool fast)
{
    u32 waits = fast ? 0x1F : 0;               // ROM sequential 4 instead of 6, shorter first accesses
    n.Write(0, 0x04000204, 0x6000 | gbaOwner << 7 | waits, 16);
    n.Write(1, 0x04000204, waits, 16);
    n.Write(1, 0x04000304, 3, 16);             // POWCNT2: sound and Wi-Fi on
    n.Write(1, 0x04000206, fast ? 0x3F : 0, 16);
}

// Six units of every width and address step from each region into each region,
// each CPU with the GBA slot on its side.
// The source offsets reach the 0x1E and 0x1C positions that main RAM times
// apart when its address does not increment.
void Grid(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
    {
        SetBusTimings(n, cpu, false);
        for (u32 s = 0; s < 10; s++)
            for (u32 d = 0; d < 10; d++)
                for (u32 width : {0u, Word})
                    for (u32 src = 0; src < 4; src++)
                        for (u32 dst = 0; dst < 4; dst++)
                        {
                            u32 offset = src == Dec ? 0x22 : src == Fixed ? 0x1E : 0x1A;
                            if (width) offset = src == Dec ? 0x24 : src == Fixed ? 0x1C : 0x18;
                            Set(n, cpu, 0, kRegions[cpu][s] + offset, kRegions[cpu][d] + 0x20,
                                Enable | width | SrcStep(src) | DstStep(dst) | 6);
                            n.FinishDma(cpu);
                        }
    }
}

// Transfers long enough to run through every main RAM burst pattern, both ways.
void Bursts(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
        for (u32 p = 1; p < 10; p++)
            for (u32 width : {0u, Word})
            {
                Set(n, cpu, 0, MainRam, kRegions[cpu][p], Enable | width | DstStep(Fixed) | 250);
                n.FinishDma(cpu);
                Set(n, cpu, 0, kRegions[cpu][p], MainRam, Enable | width | SrcStep(Fixed) | 250);
                n.FinishDma(cpu);
            }
}

// An address that runs into or out of main RAM during a transfer, after an
// earlier transfer has left the burst position in the middle of a pattern.
void Crossing(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
        for (u32 width : {0u, Word})
        {
            const u32 wram = cpu ? Wram7 : Wram9, before = 4 * (width ? 4 : 2);
            for (u32 cnt : {Enable | width | SrcStep(Fixed) | DstStep(Inc) | 12u, Enable | width | DstStep(Fixed) | 12u})
            {
                Set(n, cpu, 0, MainRam, wram, Enable | width | 7);
                n.FinishDma(cpu);
                const bool intoDst = cnt & SrcStep(Fixed);
                Set(n, cpu, 0, intoDst ? wram : 0x02000000 - before, intoDst ? 0x02000000 - before : wram, cnt);
                n.FinishDma(cpu);
                Set(n, cpu, 0, intoDst ? wram : 0x03000000 - before, intoDst ? 0x03000000 - before : wram, cnt);
                n.FinishDma(cpu);
            }
        }
}

// Turns too short for a transfer, so that it is cut and goes on. In the last
// pair a turn of channel 0 ends at its target to the cycle, and channel 1 waits.
void Cut(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
    {
        SetBusTimings(n, cpu, false);
        const u32 wram = cpu ? Wram7 : Wram9, rom = 0x08000000;
        for (u32 width : {0u, Word})
        {
            const u32 pairs[][3] = {
                {MainRam, wram, 0}, {wram, MainRam, 0}, {rom, wram, 0},
                {MainRam, rom, SrcStep(Dec)}, {rom, MainRam, DstStep(Fixed)},
            };
            for (const auto& p : pairs)
            {
                Set(n, cpu, 0, p[0] + 0x100, p[1], Enable | width | p[2] | 40);
                n.FinishDma(cpu, 30);
            }
        }
        for (int ch = 0; ch < 2; ch++) Set(n, cpu, ch, wram, wram + 0x100, Enable | 40);
        n.FinishDma(cpu, 30);   // 10 units of 3 cycles
    }
}

// The remaining-units count that each channel takes from a count of zero.
void CountZero(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
    {
        for (int ch = 0; ch < 4; ch++) Set(n, cpu, ch, MainRam, cpu ? Wram7 : Wram9, Enable | DstStep(Fixed));
        n.DmaTurn(cpu, 1);
        n.DmaTurn(cpu, 1);
    }
}

// Count bits above a channel's width: 21 on the ARM9, 14 on ARM7 channels 0
// to 2 and 16 on ARM7 channel 3.
void CountMask(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
    {
        for (int ch = 0; ch < 4; ch++)
            Set(n, cpu, ch, MainRam, cpu ? Wram7 : Wram9, Enable | DstStep(Fixed) | (cpu ? 0x1FC005 : 0x1A0005));
        n.DmaTurn(cpu, 1);
        n.DmaTurn(cpu, 1);
    }
}

// Register accesses of 16 and 32 bits, the fill registers, the four channels of
// each CPU at once, and a channel that starts another one.
void Registers(CaseNDS& n)
{
    for (u32 r = 0; r < 16; r += 4) n.Write(0, 0x040000E0 + r, 0x11223344 + r);
    for (u32 r = 0; r < 16; r += 4) n.Read(0, 0x040000E0 + r);
    for (u32 r = 0; r < 16; r += 2) n.Write(0, 0x040000E0 + r, 0xA000 + r, 16);
    for (u32 r = 0; r < 16; r += 4) n.Read(0, 0x040000E0 + r);
    for (u32 r = 0; r < 16; r += 2) n.Read(0, 0x040000E0 + r, 16);
    Set(n, 0, 0, 0x040000E4, Wram9, Enable | Word | SrcStep(Fixed) | 8);   // memory fill
    n.FinishDma(0);
    Set(n, 0, 0, 0x040000E0, Wram9, Enable | 8);
    n.FinishDma(0);

    for (int cpu = 0; cpu < 2; cpu++)
    {
        const u32 wram = cpu ? Wram7 : Wram9;
        for (int ch = 3; ch >= 0; ch--)
            Set(n, cpu, ch, MainRam + ch * 64, wram + ch * 64, Enable | Irq | Word | (ch + 1));
        ReadRegs(n, cpu);
        n.FinishDma(cpu);
        n.Read(cpu, 0x04000214);
        ReadRegs(n, cpu);
        for (int ch = 0; ch < 4; ch++)
        {
            // CNT written in halves: the upper one starts the channel.
            n.Write(cpu, Regs(ch) + 8, 3, 16);
            n.Write(cpu, Regs(ch) + 10, (Enable | Word) >> 16, 16);
            n.Read(cpu, Regs(ch) + 8, 16);
            n.Read(cpu, Regs(ch) + 10, 16);
            n.FinishDma(cpu);
            n.Read(cpu, Regs(ch) + 8);
            n.Write(cpu, Regs(ch) + 8, 5, 16);
            n.Read(cpu, Regs(ch) + 8);
        }
        // Channel 1 writes channel 0's CNT, which starts it.
        const u32 value = cpu ? 0x02200004 : 0x02200000;
        n.Write(cpu, value, Enable | Word | 4);
        n.Write(cpu, Regs(0), MainRam);
        n.Write(cpu, Regs(0) + 4, wram);
        Set(n, cpu, 1, value, Regs(0) + 8, Enable | Word | 1);
        n.FinishDma(cpu);
    }
}

// CNT, SAD and DAD written while a channel runs. A new enable edge takes the
// new addresses at once but not a new count.
void RunningWrites(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
    {
        const u32 wram = cpu ? Wram7 : Wram9;
        Set(n, cpu, 0, MainRam, wram, Enable | Word | 100);
        n.DmaTurn(cpu, 30);
        n.Write(cpu, Regs(0) + 8, Enable | 100);                    // 16-bit units from here on
        n.DmaTurn(cpu, 30);
        n.Write(cpu, Regs(0), MainRam + 0x1000);
        n.Write(cpu, Regs(0) + 4, wram + 0x1000);
        n.DmaTurn(cpu, 30);
        n.Write(cpu, Regs(0) + 8, Word);                            // disabled, still running
        n.DmaTurn(cpu, 30);
        n.Write(cpu, Regs(0) + 8, Enable | Word | DstStep(Dec) | 7);
        n.DmaTurn(cpu, 30);
        n.Write(cpu, Regs(0) + 8, Enable | Irq | Repeat | Word | 7);
        n.FinishDma(cpu);
        n.Read(cpu, Regs(0) + 8);
    }
}

void SetVBlankChannels(CaseNDS& n, int cpu, u32 mode, u32 wram)
{
    Set(n, cpu, 3, MainRam + 0x300, wram + 0x300, Enable | mode | Irq | 6);
    Set(n, cpu, 2, MainRam + 0x200, wram + 0x200, Enable | mode | Repeat | Word | SrcStep(Reload) | DstStep(Fixed) | 4);
    Set(n, cpu, 1, MainRam + 0x100, wram + 0x100, Enable | mode | Repeat | SrcStep(Dec) | DstStep(Dec) | 3);
    Set(n, cpu, 0, MainRam, wram, Enable | mode | Repeat | Irq | Word | DstStep(Reload) | 5);
}

// VBlank starts on both CPUs, repeating with every address step.
void VBlank(CaseNDS& n)
{
    SetVBlankChannels(n, 0, Mode9(VBlank9), Wram9);
    SetVBlankChannels(n, 1, Mode7(VBlank7), Wram7);
    n.Frames(2);
    for (int cpu = 0; cpu < 2; cpu++)
    {
        ReadRegs(n, cpu);
        for (int ch = 0; ch < 3; ch++) n.Write(cpu, Regs(ch), MainRam + 0x1000);
    }
    n.Frames(1);
}

// HBlank starts, some while the channel they are for is still running.
void HBlank(CaseNDS& n)
{
    Set(n, 0, 1, MainRam, Wram9, Enable | Mode9(HBlank9) | Word | 3000);
    Set(n, 0, 0, MainRam, Wram9 + 0x4000, Enable | Mode9(HBlank9) | Repeat | DstStep(Reload) | 2);
    n.Frames(1);
    ReadRegs(n, 0);
}

// The display start mode runs on lines 2 to 193 and is switched off after.
void DisplayStartMode(CaseNDS& n)
{
    Set(n, 0, 2, MainRam, Wram9, Enable | Mode9(DisplayStart) | Repeat | Word | 2);
    n.Frames(1);
    ReadRegs(n, 0);
}

// Main memory display mode, which feeds the display FIFO until VBlank.
void DisplayFifo(CaseNDS& n)
{
    Set(n, 0, 3, MainRam, 0x04000068, Enable | Mode9(MainMemoryDisplay) | Repeat | Word | DstStep(Fixed) | 4);
    n.Frames(1);
    ReadRegs(n, 0);
    n.GPU.StartFrame();                        // looks for a channel in this mode: VBlank disabled it
}

// The start modes the reference does not implement: they never start.
void NeverStart(CaseNDS& n)
{
    Set(n, 0, 0, MainRam, Wram9, Enable | Mode9(GbaSlot9) | 4);
    Set(n, 1, 0, MainRam, Wram7, Enable | Mode7(Wireless7) | 4);
    n.Frames(1);
    ReadRegs(n, 0);
    ReadRegs(n, 1);
}

// Starts a 512-byte card read.
void StartCardRead(CaseNDS& n, int cpu)
{
    n.Write(cpu, 0x040001A0, 0x8000, 16);      // AUXSPICNT: slot on, ROM mode
    n.Write(cpu, 0x040001A8, 0xB7);            // read data at address 0
    n.Write(cpu, 0x040001AC, 0);
    n.Write(cpu, 0x040001A4, 0x81000000);      // ROMCTRL: start, 0x200 bytes
}

// Card starts: a channel waiting for data, one enabled while data is ready,
// and two at once.
void Card(CaseNDS& n)
{
    constexpr u32 Transfer = 20000;            // cycles, enough for one read
    for (int cpu = 0; cpu < 2; cpu++)
    {
        n.Write(0, 0x04000204, 0x6000 | cpu << 11, 16);   // EXMEMCNT: owner of the card slot
        const u32 mode = cpu ? Mode7(Cart7) : Mode9(Cart9);
        const u32 port = 0x04100010, read = Enable | mode | Word | SrcStep(Fixed);
        const u32 out = cpu ? Wram7 : Wram9;
        Set(n, cpu, 0, port, out, read | Repeat | Irq | 1);
        StartCardRead(n, cpu);
        n.Run(Transfer);
        n.Write(cpu, Regs(0) + 8, 0);
        StartCardRead(n, cpu);
        n.Run(Transfer);
        Set(n, cpu, 1, port, out + 0x200, read | 1);       // data is ready: starts at once
        n.FinishDma(cpu);
        n.Run(Transfer);
        Set(n, cpu, 2, port, out + 0x300, read | 2);
        Set(n, cpu, 3, port, out + 0x400, read | Repeat | 1);
        n.Run(Transfer);
        ReadRegs(n, cpu);
        for (int ch = 0; ch < 4; ch++) n.Write(cpu, Regs(ch) + 8, 0);
    }
}

// Geometry command FIFO starts while the engine runs: transfers around the batch
// of 112 words, which also fill the FIFO and stall, and an immediate channel
// that feeds the FIFO beside them.
void GeometryFifo(CaseNDS& n)
{
    n.Write(0, 0x04000304, 0x820F, 16);        // POWCNT1: everything on
    for (u32 i = 0; i < 640; i++) n.Write(0, 0x02300000 + 4 * i, 0x11111111);   // MTX_PUSH x4
    const u32 fifo = Enable | Mode9(GxFifo) | Word | DstStep(Fixed);
    for (u32 count : {111, 112, 113, 225})
    {
        Set(n, 0, 1, 0x02300000, 0x04000400, fifo | Irq | count);
        n.Run(40000);
    }
    Set(n, 0, 2, 0x02300000, 0x04000400, fifo | Repeat | 300);
    Set(n, 0, 0, 0x02300000, 0x04000400, Enable | Word | DstStep(Fixed) | 200);
    n.Run(80000);
    n.Write(0, Regs(2) + 8, 0);
    ReadRegs(n, 0);
}

// Runs the geometry engine until it starts an ARM9 channel.
void DrainUntilStart(CaseNDS& n)
{
    for (int i = 0; i < 1000 && !(n.CPUStop & CPUStop_DMA9); i++) n.RunGeometry(100);
}

// A FIFO channel disabled and enabled between two batches goes on with the
// count it had left. One enabled again as immediate in the middle of a batch
// ends that batch without asking the FIFO for another.
void GeometryReenable(CaseNDS& n)
{
    n.Write(0, 0x04000304, 0x820F, 16);        // POWCNT1: everything on
    for (int i = 0; i < 150; i++) n.Write(0, 0x04000440, 0);   // the CPU queues MTX_MODE
    for (u32 i = 0; i < 300; i++) n.Write(0, 0x02300000 + 4 * i, 0x11);   // one MTX_PUSH a word
    Set(n, 0, 0, 0x02300000, 0x04000400, Enable | Mode9(GxFifo) | Word | DstStep(Fixed) | 300);
    DrainUntilStart(n);
    n.DmaTurn(0, 10000);
    n.Write(0, Regs(0) + 8, 0);
    Set(n, 0, 0, 0x02300100, 0x04000400, Enable | Mode9(GxFifo) | Word | DstStep(Fixed) | 20);
    DrainUntilStart(n);
    n.DmaTurn(0, 30);
    n.Write(0, Regs(0) + 8, 0);
    n.Write(0, Regs(0) + 8, Enable | Word | DstStep(Fixed));
    n.FinishDma(0);
}

// Every prescaler on every timer, changed while running, read between uneven
// steps.
void Prescalers(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
        for (u32 turn = 0; turn < 4; turn++)
        {
            for (u32 t = 0; t < 4; t++)
                n.Write(cpu, 0x04000100 + 4 * t, (0xFF00 + t) | (0xC0 | ((t + turn) & 3)) << 16);
            for (u32 step : {1, 63, 1, 255, 1, 1023, 5, 70000})
            {
                n.Advance(cpu, step);
                for (u32 t = 0; t < 4; t++) n.Read(cpu, 0x04000100 + 4 * t, 16);
            }
            n.Read(cpu, 0x04000214);
        }
}

// Count-up timers in a chain, a broken chain, and the last timer of one CPU
// next to the first of the other.
void Cascade(CaseNDS& n)
{
    n.Write(1, 0x04000100, 0x00C4FFF0);        // ARM7 timer 0 as count-up: never counts
    for (int cpu : {0, 1})
    {
        if (cpu) n.Write(1, 0x04000100, 0);
        n.Write(cpu, 0x04000104, 0x00C4FFFD);
        n.Write(cpu, 0x04000108, 0x0084FFFE);
        n.Write(cpu, 0x0400010C, 0x00C4FFFF);
        n.Write(cpu, 0x04000100, 0x00C0FFFE);
        for (u32 step : {1, 2, 3, 5, 13, 100, 1000})
        {
            n.Advance(cpu, step);
            for (u32 t = 0; t < 4; t++) n.Read(cpu, 0x04000100 + 4 * t);
            n.Read(1, 0x04000100);
        }
        n.Write(cpu, 0x04000108, 0x0044FFFE);  // timer 2 count-up but stopped
        n.Advance(cpu, 100);
        n.Read(cpu, 0x04000108);
        n.Write(cpu, 0x04000108, 0x00C0FFF8);  // timer 2 counts on its own,
        n.Write(cpu, 0x0400010C, 0x00C0FFF0);  // and so does timer 3
        n.Advance(cpu, 100);
        for (u32 t = 0; t < 4; t++) n.Read(cpu, 0x04000100 + 4 * t);
        n.Read(1, 0x04000100);
        n.Read(cpu, 0x04000214);
    }
}

// Reload, stop and start while running, then many overflows in one catch-up.
void Reloads(CaseNDS& n)
{
    for (int cpu = 0; cpu < 2; cpu++)
    {
        const u32 tm = 0x04000104;
        n.Write(cpu, tm, 0x0080FFF0);
        n.Advance(cpu, 5);
        n.Write(cpu, tm, 0xFF00, 16);          // new reload: taken at the overflow
        n.Read(cpu, tm, 16);
        n.Advance(cpu, 20);
        n.Read(cpu, tm, 16);
        n.Write(cpu, tm + 2, 0x80, 16);        // still started: no reload
        n.Read(cpu, tm, 16);
        n.Advance(cpu, 7);
        n.Write(cpu, tm + 2, 0, 16);           // stopped: holds the count
        n.Advance(cpu, 50);
        n.Read(cpu, tm, 16);
        n.Write(cpu, tm + 2, 0x80, 16);        // started again: reloads
        n.Read(cpu, tm, 16);
        for (u32 t = 0; t < 4; t++) n.Write(cpu, 0x04000100 + 4 * t, (0xFFF0 - 16 * t) | 0x00C0u << 16);
        n.Advance(cpu, 500);
        n.RunTimers(cpu);
        for (u32 t = 0; t < 4; t++) n.Read(cpu, 0x04000100 + 4 * t);
    }
}

const ConstructedCase kCases[] = {
    {"dma-grid", Grid},
    {"dma-bursts", [](CaseNDS& n) {
        for (int owner = 0; owner < 2; owner++)
            for (bool fast : {false, true})
            {
                SetBusTimings(n, owner, fast);
                Bursts(n);
            }
    }},
    {"dma-crossing", Crossing},
    {"dma-cut", Cut},
    {"dma-count-zero", CountZero},
    {"dma-count-mask", CountMask},
    {"dma-registers", Registers},
    {"dma-running-writes", RunningWrites},
    {"dma-vblank", VBlank},
    {"dma-hblank", HBlank},
    {"dma-display-start", DisplayStartMode},
    {"dma-display-fifo", DisplayFifo},
    {"dma-never-start", NeverStart},
    {"dma-card", Card},
    {"dma-gxfifo", GeometryFifo},
    {"dma-gxfifo-reenable", GeometryReenable},
    {"timer-prescalers", Prescalers},
    {"timer-cascade", Cascade},
    {"timer-reloads", Reloads},
};

} // namespace

int CmdCases(const Options& o)
{
    return WriteCases(o, "cases", kCases, std::size(kCases));
}

#endif
}
