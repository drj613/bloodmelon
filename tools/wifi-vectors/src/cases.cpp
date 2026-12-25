// SPDX-License-Identifier: GPL-3.0-or-later
// The constructed sequences: each drives one part of the unit, at its limits
// and with seeded values around them.
#include <algorithm>
#include <cstring>
#include <random>

#include "SPI.h"
#include "script.h"

namespace wifivec
{

namespace
{

// Every register with its own behaviour, for the random register traffic.
const u16 kRegisters[] = {
    0x000, 0x004, 0x006, 0x008, 0x010, 0x012, 0x018, 0x01A, 0x01C, 0x020, 0x022, 0x024, 0x028, 0x02A,
    0x02C, 0x030, 0x032, 0x034, 0x036, 0x038, 0x03C, 0x040, 0x044, 0x048, 0x050, 0x052, 0x054, 0x056,
    0x058, 0x05A, 0x05C, 0x060, 0x062, 0x064, 0x068, 0x06C, 0x070, 0x074, 0x076, 0x080, 0x084, 0x088,
    0x08C, 0x08E, 0x090, 0x094, 0x098, 0x0A0, 0x0A4, 0x0A8, 0x0AC, 0x0AE, 0x0B0, 0x0B4, 0x0B6, 0x0B8,
    0x0BC, 0x0C0, 0x0C4, 0x0D0, 0x0DA, 0x0E0, 0x0E8, 0x0EA, 0x0EE, 0x0F0, 0x0F2, 0x0F4, 0x0F6, 0x0F8,
    0x0FA, 0x0FC, 0x0FE, 0x10C, 0x110, 0x118, 0x11C, 0x134, 0x158, 0x15A, 0x15C, 0x15E, 0x160, 0x168,
    0x17C, 0x17E, 0x180, 0x184, 0x194, 0x19C, 0x1A8, 0x1AA, 0x1AC, 0x1AE, 0x1C0, 0x1C4, 0x1D0, 0x1D2,
    0x1D4, 0x1D6, 0x1D8, 0x1DA, 0x1DC, 0x1DE, 0x210, 0x214, 0x21C, 0x268, 0x228, 0x244};

// Values a mirror write stores without a mask, held to what the reference can
// use without reading or writing outside its arrays.
u16 MirrorValue(u32 reg, u16 v)
{
    switch (reg)
    {
    case 0x028: return v & 0x000F;          // W_AIDLow: a shift count
    case 0x032: return v & 0x7FFF;          // W_WEPCnt: an FCS past the buffer
    case 0x0B6: return v & 0x001F;          // W_TXBusy: a bit with no slot
    default: return v & 0x0FFF;             // pointers into the 8 KB of RAM
    }
}

void Registers(Script& s, u32 ops)
{
    Rig& r = s.r;
    s.PowerOn();
    s.Tune(1 + s.Rnd(14));
    for (u32 i = 0; i < ops; i++)
    {
        u32 reg = s.Rnd(4) ? kRegisters[s.Rnd(std::size(kRegisters))] : s.Rnd(0x800) * 2;
        static const u32 kMirrors[] = {0, 0, 0, 0, 0, 0, 0x8000, 0x1000, 0x6000, 0x7000, 0x9000, 0xF000};
        u32 mirror = kMirrors[s.Rnd(std::size(kMirrors))];
        bool raw = (mirror & 0x7000) != 0;
        u32 addr = kWifiBase + mirror + reg;
        u16 v = (u16)s.Value();
        if (reg == 0x032) v &= 0x7FFF;
        if (raw) v = MirrorValue(reg, v);
        switch (s.Rnd(14))
        {
        case 0: r.Read(addr, 8); break;
        case 1: r.Read(addr + 1, 8); break;
        case 2: r.Read(addr, 32); break;
        case 3:
        case 4: r.Read(addr, 16); break;
        case 5:
        {
            // a 32-bit write lands on the aligned pair
            u32 base = reg & ~2u;
            u16 lo = v, hi = (u16)s.Value();
            if (base == 0x030) hi &= 0x7FFF;
            if (raw) { lo = MirrorValue(base, lo); hi = MirrorValue(base + 2, hi); }
            r.Write(addr & ~2u, (u32)lo | (u32)hi << 16, 32);
            break;
        }
        case 6: r.Write(addr, v, 8); break;
        case 7: r.Tick(1 + s.Rnd(40)); break;
        case 8:
            r.Read(kWifiBase + 0x4000 + s.Rnd(0x2000), s.Rnd(3) == 0 ? 8 : 16);
            r.Write(kWifiBase + 0x2000 + s.Rnd(0x2000), v, 16);
            r.Read(kWifiBase + 0x2000 + s.Rnd(0x2000), 16);
            break;
        case 9:
            r.Write(kWifiBase + 0x4000 + s.Rnd(0x1000), v, 16);
            if (!s.Rnd(8)) s.r.SendFrame(s.AnyPacket(), r.UsTimestamp() + s.Rnd(512));
            break;
        default: r.Write(addr, v, 16); break;
        }
        if (!(i % 61)) r.Tick(1 + s.Rnd(200));
        if (!(i % 251)) s.PowerOn();
    }
    // POWCNT2 closes the bus: reads give 0 and writes are lost.
    r.PowCnt(0);
    for (int width : {8, 16, 32})
    {
        r.Read(kWifiBase + 0x000, width);
        r.Write(kWifiBase + 0x006, 3, width);
    }
    r.PowCnt(1);
    r.Read(kWifiBase + 0x006, 16);
    r.PowCnt(3);
    r.Read(kWifiBase + 0x006, 16);
    r.Read(kWifiBase + 0x10000, 16);
}

// Each register on its own, at each width, with all bits set and clear.
void EveryRegister(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    for (u32 reg = 0; reg < 0x300; reg += 2)
    {
        for (u16 v : {(u16)0xFFFF, (u16)0x0000, (u16)0x5555, (u16)0xAAAA, (u16)s.Rnd(0x10000)})
        {
            u16 w = reg == 0x032 ? (u16)(v & 0x7FFF) : v;
            r.W(reg, w);
            r.R(reg);
            r.Read(kWifiBase + reg, 8);
            r.Read(kWifiBase + reg + 1, 8);
        }
        if (reg == 0x036) s.PowerOn();
        r.Tick(3);
    }
    for (u32 reg = 0; reg < 0x300; reg += 4) r.Read(kWifiBase + reg, 32);
    // two reads of W_Random in one access: which half steps first
    for (int i = 0; i < 4; i++) r.Read(kWifiBase + 0x044, 32);
    for (int i = 0; i < 4; i++) r.Read(kWifiBase + 0x042, 32);
}

void BasebandAndRF(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    for (u32 id = 0; id < 0x100; id++)
    {
        r.W(0x15A, (u16)s.Rnd(0x10000));
        r.W(0x158, (u16)(0x5000 | id));
        r.W(0x158, (u16)(0x6000 | id));
        r.R(0x15C);
        r.R(0x15E);
    }
    for (u16 top : {0x0000, 0x4000, 0x5000, 0x6000, 0x7000, 0x8000, 0xD000, 0xE000})
    {
        r.W(0x15A, 0x33);
        r.W(0x158, (u16)(top | 0x30));
        r.R(0x15C);
    }
    for (u32 i = 0; i < 600; i++)
    {
        r.W(0x17E, (u16)s.Rnd(0x10000));
        r.W(0x17C, (u16)s.Rnd(0x10000));
        r.R(0x17C);
        r.R(0x17E);
        r.R(0x180);
    }
    r.W(0x184, 0xFFFF);
    r.R(0x184);
    // every channel, then one bit off each of its two words
    for (int ch = 1; ch <= 14; ch++)
    {
        s.Tune(ch);
        r.Check();
        s.Tune(ch, 1);
        r.Check();
        s.Tune(ch, 2);
        r.Check();
    }
}

void Power(Script& s)
{
    Rig& r = s.r;
    // the event runs only with POWCNT2 bit 1 set and W_PowerUS bit 0 clear
    for (u16 us : {0, 1, 2, 3, 0})
    {
        r.W(0x036, us);
        r.PowCnt(2);
        r.W(0x036, us);
        r.Tick(3);
        r.PowCnt(0);
        r.PowCnt(2);
        r.Tick(2);
    }
    for (u32 round = 0; round < 700; round++)
    {
        switch (s.Rnd(12))
        {
        case 0: r.W(0x004, (u16)s.Rnd(2)); break;
        case 1: r.W(0x006, (u16)(s.Rnd(2) ? 3 : s.Rnd(8))); break;
        case 2: r.W(0x038, (u16)s.Rnd(4)); break;
        case 3: r.W(0x03C, (u16)s.Rnd(4)); break;
        case 4: r.W(0x040, (u16)((s.Rnd(2) ? 0x8000 : 0) | s.Rnd(2))); break;
        case 5: r.W(0x048, (u16)s.Rnd(4)); break;
        case 6: r.W(0x036, (u16)(s.Rnd(8) == 0)); break;
        case 7:
            // IRQ13 and IRQ15 power the radio down and up
            r.W(0x012, (u16)s.Rnd(0x10000));
            r.W(0x0EA, 1);
            r.W(0x08C, (u16)(1 + s.Rnd(3)));
            r.W(0x134, (u16)s.Rnd(3));
            r.W(0x110, (u16)(8 * s.Rnd(200)));
            r.W(0x11C, (u16)s.Rnd(3));
            r.W(0x0E8, 1);
            break;
        case 8:
            r.W(0x030, 0x8000);
            r.W(0x0AE, (u16)s.Rnd(16));
            r.W(0x0A0, (u16)(0x8000 | s.Rnd(0x800)));
            break;
        case 9: r.W(0x0AC, 0xF); r.W(0x0B4, 0xF); break;
        case 10: r.Tick(200 + s.Rnd(120)); break;
        default: r.Tick(1 + s.Rnd(12)); break;
        }
        r.R(0x03C);
        r.R(0x19C);
        r.R(0x214);
        r.R(0x034);
        r.R(0x010);
        if (!(round % 7)) r.Check();
    }
    // power-off in the middle of a transmission
    for (u32 ticks : {1, 20, 30, 100})
    {
        s.PowerOn();
        s.Tune(1);
        r.W(0x004, 0);
        r.W(0x004, 1);
        s.PutFrame(0x100, s.DataFrame(200), 0x14);
        r.W(0x030, 0x8000);
        r.W(0x0A0, 0x8080);
        r.W(0x0AE, 0x000D);
        r.Tick(ticks);
        r.PowCnt(0);
        r.Check();
        r.PowCnt(2);
        r.Tick(5);
        r.W(0x036, 1);
        r.Check();
        r.W(0x036, 0);
        r.Tick(5);
    }
}

void Clocks(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    auto counter = [&](u64 v)
    {
        for (int i = 0; i < 4; i++) r.W(0x0F8 + 2 * i, (u16)(v >> (16 * i)));
    };
    auto compare = [&](u64 v)
    {
        for (int i = 3; i >= 0; i--) r.W(0x0F0 + 2 * i, (u16)(v >> (16 * i)));
    };
    auto look = [&]
    {
        for (u32 reg : {0x0F8, 0x0FA, 0x0FC, 0x0FE, 0x0F0, 0x010, 0x118, 0x11C, 0x134, 0x10C, 0x088}) r.R(reg);
        r.Check();
    };
    // compare: the counter at the compare value less a few ticks
    for (u16 cnt : {0, 1, 2, 3})
    {
        for (int below = -2; below <= 2; below++)
        {
            r.W(0x0E8, 0);
            compare(0x12345400);
            counter(0x12345400 - 8 * below - 8);
            r.W(0x0EA, cnt);
            r.W(0x0E8, 1);
            r.W(0x010, 0xFFFF);
            r.Tick(3);
            look();
        }
    }
    // the 64-bit counter wraps
    compare(0);
    counter(~(u64)0 - 8 * 2);
    r.W(0x0E8, 1);
    r.W(0x0EA, 1);
    r.W(0x010, 0xFFFF);
    r.Tick(6);
    look();
    // beacon counts at 0, 1 and 2, with and without the block
    for (u16 block : {0, 1})
    {
        for (u16 first : {0, 1, 2, 3})
        {
            for (u16 second : {0, 1, 2})
            {
                r.W(0x0E8, 1);
                r.W(0x0EA, 1);
                compare(0x10000 | block);
                counter(0x10000 - 16);
                r.W(0x08C, (u16)(first == 3 ? 0 : 2));
                r.W(0x11C, first);
                r.W(0x134, second);
                r.W(0x08E, (u16)s.Rnd(3));
                r.W(0x088, (u16)s.Rnd(3));
                r.W(0x0B4, 0);
                r.W(0x0AE, (u16)s.Rnd(16));
                r.W(0x010, 0xFFFF);
                r.Tick(4);
                look();
                r.Tick(125);
                look();
                r.Tick(125 * 2);
                look();
            }
        }
    }
    // BeaconCount1 counts down to IRQ14 without a compare match
    r.W(0x0EA, 1);
    compare(0x400000000ull);
    counter(0);
    r.W(0x08C, 3);
    r.W(0x11C, 3);
    r.W(0x134, 5);
    r.Tick(125 * 8);
    look();
    // the post-beacon interrupt powers the transceiver down, unless the mode is 3 or
    // W_PowerTX bit 1 is set
    for (u16 mode : {1, 3})
    {
        for (u16 hold : {0, 2})
        {
            s.PowerOn();
            r.W(0x006, mode);
            r.W(0x038, hold);
            r.W(0x048, 0);    // any other value holds the transceiver on in both modes
            r.W(0x11C, 0);
            r.W(0x134, 1);
            r.Tick(130);
            r.R(0x03C);
            look();
        }
    }
    s.PowerOn();
    r.W(0x006, 0);
    // IRQ15 at the pre-beacon point: one below, at, one above each boundary
    for (u32 pre : {0, 1, 7, 8, 9, 1023, 1024, 1025, 2040, 2048, 0xFFFF})
    {
        r.W(0x110, (u16)pre);
        r.W(0x11C, 1);
        r.W(0x038, (u16)s.Rnd(2));
        counter(0x20000);
        r.W(0x010, 0xFFFF);
        r.Tick(140);
        look();
        r.W(0x11C, 2);
        r.Tick(260);
        look();
    }
    // forced IRQ14 takes the old value of bit 0
    for (u16 first : {0, 1})
    {
        for (u16 force : {2, 3})
        {
            r.W(0x0EA, first);
            r.W(0x010, 0xFFFF);
            r.W(0x0EA, force);
            look();
        }
    }
    // the command countdown and ContentFree stop at 0
    for (u16 value : {0, 1, 2, 7, 8, 9, 0x1000, 0xFFFF})
    {
        for (u16 on : {0, 1})
        {
            r.W(0x0EE, on);
            r.W(0x118, value);
            r.W(0x10C, value);
            r.R(0x118);
            r.Tick(1);
            r.R(0x118);
            r.R(0x10C);
            r.Tick(2);
            look();
        }
    }
    // each interrupt against its mask: the line rises when IF & IE leaves 0
    for (int bit = 0; bit < 16; bit++)
    {
        r.W(0x012, 0);
        r.W(0x010, 0xFFFF);
        r.W(0x21C, (u16)(1 << bit));
        r.W(0x012, (u16)(1 << bit));
        r.W(0x012, (u16)(1 << bit));
        r.W(0x21C, (u16)(1 << ((bit + 1) & 15)));
        r.W(0x012, 0xFFFF);
        r.W(0x010, (u16)(1 << bit));
        r.R(0x010);
    }
    for (int i = 0; i < 300; i++)
    {
        r.W(s.Rnd(2) ? 0x012 : s.Rnd(2) ? 0x21C : 0x010, (u16)s.Value());
        r.R(0x010);
        r.R(0x012);
    }
}

// Overwrites `bytes` of a savestate section at `offset`.
void Put(Bytes& section, size_t offset, u64 value, int bytes)
{
    for (int i = 0; i < bytes; i++) section[offset + i] = (u8)(value >> (8 * i));
}

// Waits for the transmitter and the receiver to go quiet.
void Settle(Script& s, u32 limit)
{
    for (u32 i = 0; i < limit; i += 64)
    {
        s.r.Tick(64);
        if (!s.r.Field(at::ComStatus, 4) && !s.r.Io(0x0B6)) return;
    }
}

void Transmit(Script& s)
{
    Rig& r = s.r;
    const u16 ports[] = {0x0A0, 0x0A4, 0x0A8, 0x090, 0x080};
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(1);
    r.W(0x030, 0x8000);
    auto reqs = [&] { r.W(0x0AE, 0x000F); };
    auto look = [&]
    {
        r.R(0x010);
        r.R(0x0B8);
        r.R(0x0B6);
        r.R(0x210);
        r.W(0x010, 0xFFFF);
        r.Check();
    };
    // every slot at both rates, with and without the short preamble
    for (u16 rate : {0x0A, 0x14})
    {
        for (u16 preamble : {0, 4, 6})
        {
            r.W(0x0BC, preamble);
            for (int slot = 0; slot < 5; slot++)
            {
                r.W(0x008, (u16)(s.Rnd(16) << 12));
                s.PutFrame(0x200, s.DataFrame(20 + s.Rnd(120)), rate, (u8)(s.Rnd(4) == 0));
                reqs();
                r.W(ports[slot], 0x8100);
                if (slot == 4)
                {
                    r.W(0x08C, 100);
                    r.W(0x0EA, 2);
                    r.W(0x0EA, 1);
                    r.W(0x0EA, 2);
                }
                r.Tick(40);
                r.R(0x214);
                r.R(0x19C);
                Settle(s, 2000);
                look();
            }
        }
    }
    // a protected frame, with and without WEP
    for (u16 wep : {(u16)0x8000, (u16)0x0000})
    {
        r.W(0x032, wep);
        for (u32 size = 40; size < 48; size++)
        {
            Bytes frame = s.DataFrame(size);
            frame[1] |= 0x40;
            s.PutFrame(0x200, frame, 0x14);
            reqs();
            r.W(0x0A0, 0x8100);
            Settle(s, 3000);
            look();
        }
    }
    // lengths: the shortest, odd ones, and the longest the slot word holds
    for (u32 length : {0, 1, 2, 3, 24, 25, 26, 27, 1000})
    {
        s.PutFrame(0x200, s.DataFrame(64), 0x14, 0, (int)length);
        reqs();
        r.W(0x0A0, 0x8100);
        Settle(s, 3000);
        look();
    }
    // a frame that ends at 0x1FF4 is whole; one byte more is cut
    for (u32 addr : {0x1F00, 0x1FE8, 0x1FF2, 0x1FF4, 0x1FF6, 0x1FFC})
    {
        for (int past = -1; past <= 1; past++)
        {
            int length = 0x1FF4 - (int)addr + past;
            if (length < 0) continue;
            s.PutWord(addr + 8, 0x14);
            s.PutWord(addr + 10, (u16)length);
            reqs();
            r.W(0x0A4, (u16)(0x8000 | addr >> 1));
            Settle(s, 3000);
            look();
        }
    }
    for (u32 length : {0x3FFF, 0xC000 + 40, 0x4000 + 24})
    {
        s.PutFrame(0x1C00, s.DataFrame(40), 0x14, 0, (int)length);
        reqs();
        r.W(0x0A8, 0x8E00);
        Settle(s, 12000);
        look();
    }
    // priorities: all three at once, then a second slot while the first runs
    for (u32 mask = 1; mask < 32; mask++)
    {
        for (int slot = 0; slot < 4; slot++) s.PutFrame(0x400 + 0x100 * slot, s.DataFrame(30 + slot * 8), 0x14);
        reqs();
        r.W(0x0AC, 0x000F);
        for (int slot = 0; slot < 5; slot++)
            if (mask & (1 << slot)) r.W(ports[slot], (u16)(0x8000 | (0x400 + 0x100 * (slot & 3)) >> 1));
        r.W(0x0AE, 0x000F);
        if (mask & 16)
        {
            r.W(0x0EA, 2);
            r.W(0x0EA, 1);
            r.W(0x0EA, 2);
        }
        r.Tick(1 + s.Rnd(60));
        look();
        Settle(s, 4000);
        look();
    }
    for (int round = 0; round < 200; round++)
    {
        int slot = s.Rnd(4);
        s.PutFrame(0x400 + 0x100 * slot, s.DataFrame(10 + s.Rnd(80)), s.Rnd(2) ? 0x14 : 0x0A, (u8)(s.Rnd(3) == 0));
        r.W(ports[slot], (u16)((s.Rnd(8) ? 0x8000 : 0) | s.Rnd(2) * 0x4000 | (0x400 + 0x100 * slot) >> 1));
        switch (s.Rnd(8))
        {
        case 0: r.W(0x0AC, (u16)s.Rnd(16)); break;
        case 1: r.W(0x0B4, (u16)s.Rnd(0x100)); break;
        case 2: r.W(0x1210, (u16)(0x0FFF - s.Rnd(2))); break;
        case 3: r.W(0x194, (u16)s.Rnd(8)); break;
        case 4: r.W(0x008, (u16)s.Value()); break;
        case 5: r.W(0x040, (u16)(s.Rnd(2) ? 0x8001 : 0)); break;
        case 6: r.W(0x030, (u16)(s.Rnd(2) ? 0x8000 : 0)); break;
        default: break;
        }
        r.W(0x0AE, (u16)s.Rnd(16));
        r.Tick(1 + s.Rnd(50));
        r.R(0x0B0);
        if (!(round % 9)) look();
        if (!(round % 40)) { r.W(0x030, 0x8000); r.W(0x040, 0); s.PowerOn(); Settle(s, 4000); }
    }
    // WEP: a marker goes over the last words of the frame
    for (u16 wep : {0x0000, 0x8000})
    {
        for (u32 length = 24; length < 34; length++)
        {
            r.W(0x032, wep);
            Bytes f = s.DataFrame(40);
            f[1] |= 0x40;
            s.PutFrame(0x300, f, 0x14, 0, (int)length);
            reqs();
            r.W(0x0A0, 0x8180);
            Settle(s, 1000);
            look();
        }
    }
    r.W(0x032, 0);
    // a management deauthentication from a host takes it out of MP mode
    Bytes deauth = s.DataFrame(30);
    deauth[0] = 0xC0;
    deauth[1] = 0;
    s.PutFrame(0x300, deauth, 0x14);
    reqs();
    r.W(0x0A0, 0x8180);
    Settle(s, 1000);
    look();
    // no channel: nothing leaves
    s.Tune(3, 1);
    s.PutFrame(0x300, s.DataFrame(40), 0x14);
    reqs();
    r.W(0x0A0, 0x8180);
    Settle(s, 1000);
    look();
    // FireTX before the new RXCnt is stored
    s.Tune(1);
    r.W(0x030, 0);
    r.W(0x0A0, 0x8180);
    r.W(0x030, 0x8000);
    r.Tick(2);
    look();
    r.W(0x030, 0x8000);
    r.Tick(2);
    look();
    Settle(s, 1000);
}

// One frame from the air, taken in and read off the receive buffer.
void Give(Script& s, const Bytes& packet)
{
    Rig& r = s.r;
    r.SendFrame(packet, r.UsTimestamp() + s.Rnd(64));
    r.Tick(70);
    Settle(s, 3000);
    r.R(0x010);
    r.W(0x05A, r.R(0x054));
    r.W(0x010, 0xFFFF);
    r.Check();
}

// The data filter: each of its bits off alone, over every subtype.
void DataFilter(Script& s)
{
    Rig& r = s.r;
    r.W(0x0E0, 0);
    for (int clear = -1; clear < 12; clear++)
    {
        if (clear == 9 || clear == 10) continue;
        r.W(0x0D0, (u16)(clear < 0 ? 0 : 0xFFFF & ~(1 << clear)));
        for (u32 subtype = 0; subtype < 8; subtype++)
        {
            for (const Mac* to : {&s.mine, &s.cmd, &s.ack})
            {
                for (const Mac* third : {&s.bssid, &s.reply})
                {
                    u16 fc = (u16)(0x0208 | subtype << 4 | (s.Rnd(2) << 11));
                    // zeros first: to a client, a command's client time and
                    // mask say how long it hears nothing else
                    Bytes body = s.Body(10);
                    std::fill_n(body.begin(), 4, (u8)0);
                    Give(s, s.Packet(s.Mpdu(fc, *to, s.bssid, *third, (u16)s.Rnd(8), body), 0x14));
                }
            }
        }
    }
}

void Receive(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(1);
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    auto give = [&](const Bytes& packet) { Give(s, packet); };
    // the length limits of a packet: 12 bytes of header and at least 24 of frame
    for (u32 total : {11, 12, 13, 35, 36, 37, 38, 39, 40, 2047, 2048})
    {
        Bytes p = s.Packet(s.DataFrameTo(s.mine, total > 12 ? total - 12 : 0), 0x14);
        p.resize(total);
        if (total >= 12) { p[10] = (u8)(total - 12); p[11] = (u8)((total - 12) >> 8); }
        r.W(0x0D0, 0xFFFF);
        give(p);
    }
    // Removing the initialisation vector of a protected frame longer than 2008
    // bytes reads the fields past the buffer. Past 2024 it overwrites the
    // transmitter's state, and the reference then indexes past its slots.
    r.W(0x032, 0x8000);
    give(s.Packet(s.Mpdu(0x4008, s.mine, s.other, s.bssid, 0, s.Body(2024 - 24)), 0x14));
    r.W(0x032, 0);
    // The length crop leaves this beacon on air for less than 76 microseconds,
    // and the correction to the clock wraps.
    {
        Bytes p = s.Packet(s.Mpdu(0x0080, s.broadcast, s.bssid, s.bssid, 0, Bytes(20, 0)), 0x14);
        r.W(0x0DA, (u16)((p[10] - 16) / 2));
        give(p);
        r.W(0x0DA, 0);
    }
    for (int off = -1; off <= 1; off++)
    {
        Bytes p = s.Packet(s.DataFrameTo(s.mine, 100), 0x0A);
        int said = (int)p.size() - 12 + off;
        p[10] = (u8)said;
        p[11] = (u8)(said >> 8);
        give(p);
    }
    for (int channel = 0; channel < 3; channel++)
    {
        Bytes p = s.Packet(s.DataFrameTo(s.mine, 60), 0x14);
        p[9] = (u8)channel;
        give(p);
    }
    // first as a console in no multiplayer exchange: the loop after it may turn
    // it into a client
    DataFilter(s);
    // the filters: every type and subtype against every address
    const Mac* receivers[] = {&s.mine, &s.other, &s.broadcast, &s.cmd, &s.reply, &s.ack};
    for (u16 filter : {(u16)0x0000, (u16)0xFFFF, (u16)0x0001, (u16)0x0600, (u16)0x0800})
    {
        r.W(0x0D0, filter);
        for (u32 type = 0; type < 64; type++)
        {
            const Mac& to = *receivers[s.Rnd(6)];
            u16 fc = (u16)((type & 3) << 2 | (type >> 2) << 4 | s.Rnd(4) << 8);
            give(s.Packet(s.Mpdu(fc, to, s.other, s.Rnd(2) ? s.bssid : s.other, (u16)s.Rnd(8), s.Body(10)), 0x14));
        }
    }
    for (u32 round = 0; round < 1500; round++)
    {
        r.W(0x0D0, (u16)s.Value());
        r.W(0x0E0, (u16)s.Rnd(16));
        r.W(0x032, (u16)(s.Rnd(2) << 15));
        r.W(0x0DA, (u16)(s.Rnd(3) ? s.Rnd(0x10000) : 0));
        static const u16 kTypes[] = {0x0080, 0x0010, 0x0040, 0x0050, 0x00B0, 0x00C0, 0x00A0, 0x0000, 0x00A4, 0x00D4,
                                     0x0008, 0x0018, 0x0028, 0x0038, 0x0048, 0x0058, 0x0068, 0x0078, 0x0088, 0x00F8,
                                     0x0158, 0x0118, 0x0128, 0x0218, 0x0228};
        u16 fc = kTypes[s.Rnd(std::size(kTypes))] | (u16)(s.Rnd(4) << 8);
        if (!s.Rnd(6)) fc |= 0x4000;
        if (!s.Rnd(8)) fc |= 0x0800;
        const Mac* third[] = {&s.bssid, &s.other, &s.mine, &s.reply};
        Bytes body = s.Body(s.Rnd(3) ? 4 + s.Rnd(40) : s.Rnd(600));
        Mac from = s.Rnd(2) ? s.bssid : s.other;
        give(s.Packet(s.Mpdu(fc, *receivers[s.Rnd(6)], from, *third[s.Rnd(4)], (u16)s.Rnd(3), body),
                      s.Rnd(2) ? 0x14 : 0x0A));
        if (!(round % 5)) s.Drain(1 + s.Rnd(40));
    }
    // two packets waiting: the second is taken after the first
    for (int i = 0; i < 4; i++) r.SendFrame(s.Packet(s.DataFrameTo(s.mine, 40 + i), 0x14), r.UsTimestamp());
    r.Tick(600);
    r.Check();
}

// The receive buffer: its wrap, its exact end, the read cursor and the data port.
void Buffer(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(1);
    s.Addresses();
    r.W(0x0D0, 0xFFFF);
    auto give = [&](u32 length)
    {
        r.SendFrame(s.Packet(s.DataFrameTo(s.mine, length), 0x14), r.UsTimestamp());
        r.Tick(70);
        Settle(s, 3000);
        r.R(0x054);
        r.W(0x010, 0xFFFF);
        r.Check();
    };
    // a 256-byte buffer: packets that end before, at and past its end
    for (u32 length = 200; length <= 270; length += 2)
    {
        s.RxBuffer(0x1000, 0x1100);
        give(length);
        give(40);
    }
    for (u32 start = 0x10E0; start < 0x1100; start += 2)
    {
        s.RxBuffer(0x1000, 0x1100);
        r.W(0x056, (u16)((start - 0x1000 + 0x1000) >> 1));
        r.W(0x030, 0x8001);
        give(24 + s.Rnd(40));
    }
    // the reader is in the way: the receive stops where it is
    for (u32 cursor = 0x0800; cursor < 0x0880; cursor += 3)
    {
        s.RxBuffer(0x1000, 0x1800);
        r.W(0x05A, (u16)cursor);
        give(100);
        give(30);
    }
    // the buffer fills while the transceiver is on its way to sleep
    s.RxBuffer(0x1000, 0x1800);
    r.W(0x05A, 0x0820);
    r.SendFrame(s.Packet(s.DataFrameTo(s.mine, 100), 0x14), r.UsTimestamp());
    r.TickUntil([&] { return (r.Field(at::ComStatus, 4) & 1) != 0; }, 200);
    r.W(0x040, 0x8001);
    r.Tick(70);
    r.R(0x034);
    r.R(0x214);
    r.Check();
    r.W(0x040, 0);
    s.PowerOn();
    // the buffer wraps onto itself and empty buffers are refused
    for (u32 end : {0x1000, 0x1002, 0x1010, 0x0F00, 0x1FFE})
    {
        s.RxBuffer(0x1000, end);
        give(60);
    }
    // header writes at the top of RAM
    for (u32 cursor : {0x0FF8, 0x0FFC, 0x0FFE, 0x0FFF})
    {
        s.RxBuffer(0x0C00, 0x2000);
        r.W(0x056, (u16)cursor);
        r.W(0x030, 0x8001);
        give(40);
    }
    s.RxBuffer(0x1000, 0x1100);
    // the data port: the wrap, the gap, and the count that raises IRQ9
    for (u32 gap = 0x10F0; gap <= 0x1100; gap += 2)
    {
        for (u16 size : {0, 1, 2, 9, 0xFFFF})
        {
            r.W(0x050, 0x5000);
            r.W(0x052, 0x5100);
            r.W(0x062, (u16)gap);
            r.W(0x064, size);
            r.W(0x058, 0x10F4);
            s.Drain(10);
            r.R(0x058);
            r.R(0x064);
        }
    }
    for (u16 count : {0, 1, 2, 5})
    {
        r.W(0x05C, count);
        r.W(0x010, 0xFFFF);
        for (int i = 0; i < 7; i++)
        {
            r.W(0x060, 0);
            r.R(0x05C);
            r.R(0x010);
        }
        r.W(0x05C, count);
        for (int i = 0; i < 7; i++)
        {
            r.R(0x060);
            r.R(0x05C);
            r.R(0x010);
        }
    }
    for (int round = 0; round < 800; round++)
    {
        r.W(0x050, (u16)s.Rnd(0x10000));
        r.W(0x052, (u16)s.Rnd(0x10000));
        r.W(0x058, (u16)s.Rnd(0x10000));
        r.W(0x062, (u16)s.Rnd(0x10000));
        r.W(0x064, (u16)s.Rnd(0x20));
        s.Drain(1 + s.Rnd(8));
        r.Read(kWifiBase + 0x060, s.Rnd(2) ? 8 : 32);
        r.R(0x058);
    }
    // the same for the transmit side
    for (int round = 0; round < 800; round++)
    {
        r.W(0x068, (u16)s.Rnd(0x10000));
        r.W(0x074, (u16)s.Rnd(0x10000));
        r.W(0x076, (u16)s.Rnd(0x20));
        r.W(0x06C, (u16)s.Rnd(4));
        u32 first = s.Rnd(8);
        for (u32 i = 0; i < first; i++)
        {
            r.W(0x070, (u16)s.Rnd(0x10000));
            r.R(0x068);
            r.R(0x06C);
            r.R(0x010);
        }
        r.W(0x010, 0xFFFF);
        r.Check();
    }
    for (u32 gap = 0x0100; gap <= 0x0104; gap += 2)
    {
        r.W(0x068, 0x0100);
        r.W(0x074, (u16)gap);
        r.W(0x076, 4);
        for (int i = 0; i < 6; i++) { r.W(0x070, (u16)i); r.R(0x068); }
        r.Check();
    }
}

// The console as host: a command, its clients' replies, the acknowledgement.
void Host(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(1);
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    r.W(0x0D0, 0xFFFF);
    r.W(0x0EE, 1);
    r.W(0x0E8, 1);
    r.W(0x0EA, 1);
    r.W(0x08C, 100);
    // a peer that asks to join adds to the post-beacon interval
    r.W(0x134, 5);
    Give(s, s.Packet(s.Mpdu(0x0000, s.mine, s.other, s.mine, 0, s.Body(12)), 0x14));
    r.R(0x134);
    auto cycle = [&](u16 mask, u16 replying, u32 length, u16 replytime, u16 count, u16 rate, int shape,
                     bool sleeps = false)
    {
        r.W(0x0C4, replytime);
        r.W(0x118, count);
        s.PutCommand(0x200, mask, replytime, length, rate);
        r.W(0x0AE, 0x0002);
        r.W(0x090, 0x8100);
        r.R(0x0B6);
        // until the command has gone out and the unit waits for the replies
        r.TickUntil([&] { return r.Field(at::TXSlots + at::SlotBytes + 9, 1) == 1 || !r.Io(0x0B6); }, 4000);
        u64 now = r.UsTimestamp();
        for (u32 n = 1; n < 16; n++)
        {
            if (!(replying & (1 << n))) continue;
            Bytes body = s.Body(shape == 3 ? 1024 - 36 : shape == 2 ? s.Rnd(900) : 2 + s.Rnd(60));
            u16 fc = s.Rnd(6) ? 0x0118 : 0x4118;
            if (shape == 5) fc = 0x0118;    // a protected frame would be cropped past what the unit models
            Bytes p = s.Packet(s.Mpdu(fc, s.bssid, s.other, s.reply, (u16)n, body), s.Rnd(2) || shape == 5 ? 0x14 : 0x0A);
            if (shape == 1 && s.Rnd(3) == 0) p.resize(s.Rnd(30));
            if (shape == 4) p.clear();
            if (shape == 5) { p[10] = 2040 & 0xFF; p[11] = 2040 >> 8; }
            r.SendReply((u16)n, p, now);
        }
        r.Tick(1);
        if (sleeps)
        {
            r.TickUntil([&] { return r.Field(at::TXSlots + at::SlotBytes + 9, 1) == 2; }, 4000);
            r.W(0x040, 0x8001);
        }
        Settle(s, 8000);
        r.R(0x010);
        r.R(0x0B8);
        r.R(0x0B6);
        r.R(0x090);
        r.R(0x118);
        for (u32 reg = 0x1D0; reg < 0x1E0; reg += 2) r.R(reg);
        r.W(0x010, 0xFFFF);
        r.Check();
        if (sleeps)
        {
            r.W(0x040, 0);
            s.PowerOn();
        }
    };
    // 0, 1 and 15 clients, all, some and none replying
    for (u16 mask : {(u16)0x0000, (u16)0x0001, (u16)0x0002, (u16)0x8000, (u16)0xFFFE, (u16)0xFFFF, (u16)0x0154})
    {
        for (u16 replying : {(u16)0x0000, (u16)0xFFFE, (u16)0x0002, (u16)0x8000, (u16)0x5555})
        {
            r.W(0x008, (u16)(s.Rnd(8) << 13));
            cycle(mask, replying, 40, 100, 2000, 0x14, 0);
        }
    }
    cycle(0x0002, 0x0002, 40, 100, 2000, 0x14, 3);
    cycle(0x0002, 0x0002, 40, 100, 2000, 0x14, 4);
    // a reply that claims more than the buffer holds, with time to receive it
    cycle(0x0002, 0x0002, 40, 10000, 2000, 0x14, 5);
    // the transceiver sleeps before the replies are due
    cycle(0x0006, 0x0006, 40, 100, 2000, 0x14, 0, true);
    // the counts of missed replies wrap
    for (u32 reg = 0x1D0; reg < 0x1E0; reg += 2) r.W(reg, 0xFFFF);
    cycle(0xFFFE, 0x0000, 40, 100, 2000, 0x14, 0);
    // no channel: no command and no acknowledgement leave
    s.Tune(1, 1);
    cycle(0x0002, 0x0002, 40, 100, 2000, 0x14, 0);
    s.Tune(1);
    for (int i = 0; i < 60; i++)
    {
        r.W(0x008, (u16)s.Value());
        r.W(0x032, (u16)(s.Rnd(2) << 15));
        r.W(0x0DA, (u16)(s.Rnd(3) ? s.Rnd(0x10000) : 0));
        r.W(0x0BC, (u16)s.Rnd(8));
        cycle((u16)s.Rnd(0x10000), (u16)s.Rnd(0x10000), 28 + s.Rnd(60), (u16)s.Rnd(500), (u16)(100 + s.Rnd(3000)),
              s.Rnd(2) ? 0x14 : 0x0A, s.Rnd(3));
    }
    r.W(0x032, 0);
    r.W(0x0DA, 0);
    r.W(0x0BC, 0);
    // the command needs its duration and 100 more on the countdown, to the microsecond
    r.W(0x0EE, 0);
    for (u16 rate : {0x14, 0x0A})
    {
        u32 unit = rate == 0x14 ? 4 : 8;
        u32 length = 40;
        u32 base = (rate == 0x14 ? 96 : 192);
        r.W(0x0BC, rate == 0x14 ? 4 : 0);
        u32 fixed = base + length * unit + 112 + 10 + 32 * unit;
        for (int past = -1; past <= 1; past++)
        {
            u16 count = 300;
            u16 replytime = (u16)(count * 10 - 100 - fixed + past);
            cycle(0x0002, 0x0002, length, replytime, count, rate, 0);
        }
    }
    r.W(0x0BC, 0);
    r.W(0x0EE, 1);
    // short countdowns: the command is dropped at once
    for (u16 count : {0, 1, 9, 10, 11, 12, 99, 100, 101, 102}) cycle(0x0002, 0x0002, 32, 100, count, 0x14, 0);
    // the acknowledgement: the countdown below 1000 us, a beacon due sooner, and one pending
    for (u16 count : {60, 90, 99, 100, 101, 110, 150, 200})
    {
        for (u16 beacons : {0, 1, 2})
        {
            r.W(0x11C, beacons);
            r.W(0x080, (u16)(beacons == 1 ? 0x8100 : 0));
            cycle(0x0002, 0x0002, 30, 20, count, 0x14, 0);
        }
    }
    r.W(0x080, 0);
    // the reply arrives with the receiver off, or with no buffer
    r.W(0x030, 0x0000);
    cycle(0x0006, 0x0006, 30, 100, 2000, 0x14, 0);
    r.W(0x030, 0x8000);
    s.RxBuffer(0x1000, 0x1000);
    cycle(0x0006, 0x0006, 30, 100, 2000, 0x14, 0);
    s.RxBuffer(0x0C00, 0x1F60);
    // a second command while the first is out, and a new mask after failures
    for (int i = 0; i < 20; i++)
    {
        s.PutCommand(0x200, (u16)s.Rnd(0x10000), 50, 40, 0x14);
        r.W(0x118, (u16)(50 + s.Rnd(500)));
        r.W(0x090, (u16)(0x8100 | (s.Rnd(2) << 14)));
        r.W(0x0AE, 0x0002);
        r.Tick(1 + s.Rnd(80));
        r.W(0x090, (u16)(s.Rnd(0x10000)));
        r.R(0x090);
        r.W(0x118, (u16)s.Rnd(20));
        r.W(0x090, 0x8100);
        r.Tick(1 + s.Rnd(80));
        r.Check();
    }
    Settle(s, 8000);
    // The command's last tick is also the one that ends the transceiver's
    // power-up. A savestate puts the two together.
    u64 now = r.UsTimestamp();
    Bytes state = r.Save();
    Put(state, at::Io + 0x03C, 0x0300, 2);
    Put(state, at::USUntilPowerOn, (u32)-8, 4);
    Put(state, at::Io + 0x0B6, 0x0002, 2);
    Put(state, at::TXSlots + at::SlotBytes + 9, 1, 1);    // phase
    Put(state, at::TXSlots + at::SlotBytes + 10, 8, 4);   // phase time
    Put(state, at::MPClientMask, 0x0002, 2);
    Put(state, at::ComStatus, 0, 4);
    r.Load(state);
    r.Schedule();
    r.SendReply(1, s.Packet(s.Mpdu(0x0118, s.bssid, s.other, s.reply, 1, s.Body(16)), 0x14), now);
    r.Tick(1);
    r.Check();
    Settle(s, 8000);
    r.Check();
}

// The console as client: it associates, follows the host's clock, answers commands.
void Client(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(1);
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    r.W(0x0D0, 0xFFFF);
    r.W(0x0E8, 1);
    u64 host = 0x200000;
    auto look = [&]
    {
        r.R(0x010);
        r.R(0x054);
        r.R(0x0B6);
        r.R(0x098);
        r.R(0x094);
        r.W(0x010, 0xFFFF);
        s.Drain(4);
        r.Check();
    };
    auto join = [&](u16 aid)
    {
        Bytes body = s.Body(30);
        body[4] = (u8)aid;
        body[5] = (u8)(aid >> 8);
        r.SendFrame(s.Packet(s.Mpdu(0x0010, s.mine, s.bssid, s.bssid, 1, body), 0x14), host);
        r.Tick(80);
        Settle(s, 2000);
        look();
    };
    auto frame = [&](u64 at, const Bytes& packet)
    {
        r.SendFrame(packet, at);
    };
    for (int round = 0; round < 60; round++)
    {
        u16 aid = (u16)(1 + s.Rnd(15));
        r.W(0x028, (u16)(round % 7 == 6 ? 0 : aid));
        // a response without an aid, then with one
        if (round % 5 == 0)
        {
            join(0);
            r.SendFrame(s.Packet(s.Mpdu(0x0010, s.mine, s.bssid, s.bssid, 1, s.Body(30)), 0x14), 0);
            r.Tick(100);
        }
        host = r.UsTimestamp() + 1000 + s.Rnd(100000);
        join(aid);
        u64 when = r.UsTimestamp();
        for (int command = 0; command < 8; command++)
        {
            u16 clienttime = (u16)(100 + s.Rnd(600));
            u16 mask = (u16)(s.Rnd(0x10000) | (s.Rnd(4) ? 1u << aid : 0));
            u32 length = 4 + s.Rnd(80);
            u32 replylength = 28 + s.Rnd(60);
            u16 rate = s.Rnd(3) ? 0x14 : 0x0A;
            u32 preamble = 96;
            r.W(0x0BC, 4);
            // a reply that exactly fits the time, one byte over, or anything
            if (command == 1) clienttime = (u16)(preamble + replylength * 4);
            if (command == 2) clienttime = (u16)(preamble + replylength * 4 - 1);
            if (command == 3) clienttime = (u16)(preamble + replylength * 4 + 1);
            s.PutFrame(0x300, s.Mpdu(0x0118, s.bssid, s.mine, s.reply, 0, s.Body(replylength - 24)), 0x14,
                       0, (int)replylength);
            r.W(0x094, (u16)(command % 4 == 3 ? 0 : 0x8180));
            Bytes body = s.Body(length);
            if (body.size() < 4) body.resize(4);
            body[0] = (u8)clienttime;
            body[1] = (u8)(clienttime >> 8);
            body[2] = (u8)mask;
            body[3] = (u8)(mask >> 8);
            when += 300 + s.Rnd(3000);
            u16 seq = (u16)(command == 5 ? command - 1 : command);
            Bytes cmd = s.Packet(s.Mpdu((u16)(s.Rnd(8) ? 0x0228 : 0x0208), s.cmd, s.bssid, s.bssid, seq, body), rate);
            frame(when, cmd);
            // the empty reply of one command finds no channel
            if (command == 7)
            {
                r.TickUntil([&] { return (r.Field(at::ComStatus, 4) & 1) != 0; }, 4000);
                s.Tune(1, 1);
            }
            r.Tick(20 + s.Rnd(400));
            Settle(s, 3000);
            look();
            if (command == 7) s.Tune(1);
            Bytes tail(8, 0);
            u32 wait = s.Rnd(2000);
            memcpy(tail.data(), &wait, 4);
            when += 200 + s.Rnd(2000);
            frame(when, s.Packet(s.Mpdu(0x0218, s.ack, s.bssid, s.bssid, (u16)command, tail), 0x14));
            r.Tick(20 + s.Rnd(200));
            Settle(s, 3000);
            look();
            if (s.Rnd(4) == 0)
            {
                // a beacon of the host sets the clock
                Bytes beacon = s.Body(20);
                when += 500;
                frame(when, s.Packet(s.Mpdu(0x0080, s.broadcast, s.bssid, s.bssid, (u16)command, beacon), rate));
                r.Tick(200);
                Settle(s, 3000);
                look();
            }
            if (!s.Rnd(5))
            {
                // junk the host receive must step over
                Bytes junk = cmd;
                junk.resize(s.Rnd((u32)junk.size() + 1));
                frame(when, junk);
                Bytes off = cmd;
                off[9] = 9;
                frame(when, off);
                r.Tick(30);
            }
        }
        // packets with the past and future times
        for (u64 at : {(u64)0, r.UsTimestamp(), r.UsTimestamp() + 8, r.UsTimestamp() + 4096})
        {
            frame(at, s.Packet(s.DataFrameTo(s.mine, 40), 0x14));
            r.Tick(700);
            Settle(s, 3000);
            look();
        }
        if (round % 4 == 1)
        {
            // the client deauthenticates through LOC1..3 while a frame waits
            // for its time, then joins again
            frame(r.UsTimestamp() + 50000, s.Packet(s.DataFrameTo(s.mine, 40), 0x14));
            r.Tick(2);
            s.PutFrame(0x100, s.Mpdu(0x00C0, s.bssid, s.mine, s.bssid, 0, s.Body(2)), 0x14);
            r.W(0x0AE, 0x000D);
            const u16 port[] = {0x0A0, 0x0A4, 0x0A8};
            r.W(port[round / 4 % 3], 0x8080);
            Settle(s, 3000);
            look();
            join(aid);
        }
        // out again: deauthentication, a lost host, or the host's silence
        switch (round % 3)
        {
        case 0:
            frame(r.UsTimestamp() + 100, s.Packet(s.Mpdu(0x00C0, s.mine, s.bssid, s.bssid, 9, s.Body(2)), 0x14));
            r.Tick(2000);
            break;
        case 1:
            r.SendHostGone();
            r.Tick(2000);
            break;
        default:
            r.Tick(3000);
            r.SendHostGone();
            r.Tick(3000);
            break;
        }
        Settle(s, 3000);
        look();
    }
    // A client with nothing under way, to be edited in a savestate.
    auto client = [&]
    {
        Bytes state = r.Save();
        Put(state, at::IsMP, 1, 4);
        Put(state, at::IsMPClient, 1, 4);
        Put(state, at::RXTimestamp, 0, 8);
        Put(state, at::ComStatus, 0, 4);
        Put(state, at::Io + 0x0B6, 0, 2);
        return state;
    };
    // The tick that ends the transceiver's power-up. A client past its host's
    // time takes a frame on it, though it was asleep when the tick began.
    {
        u64 now = r.UsTimestamp();
        Bytes state = client();
        Put(state, at::Io + 0x03C, 0x0300, 2);
        Put(state, at::USUntilPowerOn, (u32)-8, 4);
        Put(state, at::RXCounter, 0, 4);
        Put(state, at::NextSync, now, 8);
        r.Load(state);
        r.Schedule();
        r.SendFrame(s.Packet(s.DataFrameTo(s.mine, 40), 0x14), now);
        r.Tick(1);
        r.Check();
        r.Tick(100);
        Settle(s, 3000);
        look();
    }
    // One tick that takes a host frame and collects replies: a client's command
    // ends as it reaches its host's time.
    u64 now = r.UsTimestamp();
    Bytes state = client();
    Put(state, at::Io + 0x0B6, 0x0002, 2);
    Put(state, at::TXSlots + at::SlotBytes + 9, 1, 1);    // phase
    Put(state, at::TXSlots + at::SlotBytes + 10, 8, 4);   // phase time
    Put(state, at::MPClientMask, 0x0002, 2);
    Put(state, at::NextSync, now, 8);
    r.Load(state);
    r.Schedule();
    r.SendFrame(s.Packet(s.DataFrameTo(s.mine, 40), 0x14), now);
    r.SendReply(1, s.Packet(s.Mpdu(0x0118, s.bssid, s.other, s.reply, 1, s.Body(16)), 0x14), now);
    r.Tick(1);
    r.Check();
    Settle(s, 8000);
    look();
}

// The built-in access point, from the scan to data both ways.
void AccessPoint(Script& s)
{
    Rig& r = s.r;
    const Mac ap = {0x00, 0xF0, 0x77, 0x77, 0x77, 0x77};
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(6);
    s.bssid = ap;
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    r.W(0x0D0, 0xFFFF);
    r.W(0x030, 0x8000);
    auto look = [&]
    {
        r.R(0x010);
        r.R(0x054);
        r.W(0x010, 0xFFFF);
        s.Drain(8);
        r.Check();
    };
    auto send = [&](const Bytes& mpdu, int length = -1)
    {
        s.PutFrame(0x300, mpdu, 0x14, 0, length);
        r.W(0x0AE, 0x0001);
        r.W(0x0A0, 0x8180);
        Settle(s, 4000);
        r.Tick(130);
        Settle(s, 4000);
        look();
    };
    auto management = [&](u16 fc, const Mac& bssid) { send(s.Mpdu(fc, ap, s.mine, bssid, 0, s.Body(12))); };
    auto data = [&](u32 length, u16 fc, u32 llc, u16 llc2)
    {
        Bytes body = s.Body(length);
        if (body.size() >= 6)
        {
            memcpy(body.data(), &llc, 4);
            memcpy(body.data() + 4, &llc2, 2);
        }
        send(s.Mpdu(fc, ap, s.mine, s.other, 0, body));
    };
    auto lan = [&](const Mac& to, const Mac& from, u32 length)
    {
        Bytes p = s.Body(length);
        memcpy(p.data(), to.data(), 6);
        if (length >= 12) memcpy(p.data() + 6, from.data(), 6);
        r.SendLan(p);
    };
    // the beacon comes every 128 ms
    for (int i = 0; i < 3; i++)
    {
        r.TickUntil([&] { return (r.Field(at::ComStatus, 4) & 1) != 0; }, 20000);
        Settle(s, 4000);
        look();
    }
    // data before association goes nowhere, and nothing comes from the network
    data(40, 0x0108, 0x0003AAAA, 0);
    lan(s.mine, s.other, 60);
    r.Tick(300);
    management(0x0040, s.broadcast);
    management(0x0000, ap);
    management(0x00B0, s.other);
    management(0x00B0, ap);
    management(0x0000, s.other);
    management(0x0000, ap);
    // The shortest frame that reaches the network, 34 bytes with the TX header.
    // The LLC header is what the frame before left in the buffer.
    data(40, 0x0108, 0x0003AAAA, 0);
    send(s.Mpdu(0x0108, ap, s.mine, s.other, 0, s.Body(12)), 22);
    for (u32 length : {8, 9, 10, 40, 41, 42, 43, 300, 1500})
    {
        data(length, 0x0108, 0x0003AAAA, 0);
        data(length, 0x0108, 0x0003AAAB, 0);
        data(length, 0x0108, 0x0003AAAA, 1);
        data(length, 0x0208, 0x0003AAAA, 0);
        data(length, 0x0308, 0x0003AAAA, 0);
    }
    for (u32 length : {14, 15, 16, 17, 60, 61, 1500, 1514, 2013, 2014})
    {
        lan(s.mine, s.other, length);
        r.Tick(100);
        Settle(s, 4000);
        look();
    }
    lan(s.broadcast, s.other, 64);
    lan(s.other, s.other, 64);
    lan(s.broadcast, s.mine, 64);
    lan(s.mine, s.other, 30);
    r.Tick(900);
    Settle(s, 4000);
    look();
    // a second request before the first answer is read
    s.PutFrame(0x300, s.Mpdu(0x0040, ap, s.mine, ap, 0, s.Body(12)), 0x14);
    s.PutFrame(0x500, s.Mpdu(0x00B0, ap, s.mine, ap, 0, s.Body(12)), 0x14);
    r.W(0x0AE, 0x000D);
    r.W(0x0A8, 0x8180);
    r.W(0x0A4, 0x8280);
    Settle(s, 4000);
    r.Tick(600);
    Settle(s, 4000);
    look();
    management(0x00A0, ap);
    management(0x0000, ap);
    lan(s.mine, s.other, 60);
    r.Tick(300);
    management(0x00C0, ap);
    management(0x0000, ap);
    lan(s.mine, s.other, 60);
    r.Tick(300);
    // a disassociation from a client that is not known authenticates it
    management(0x00A0, ap);
    management(0x0000, ap);
    for (u32 type = 0; type < 64; type++) send(s.Mpdu((u16)((type & 3) << 2 | (type >> 2) << 4), ap, s.mine, ap, 0, s.Body(12)));
    // The longest frame the network takes is 2048 bytes, made of a body of 2028. The
    // next four bytes land in the reference's client state, which answers what follows.
    for (u32 length : {2027, 2028, 2029, 2030, 2031, 2032})
    {
        management(0x00B0, ap);
        management(0x0000, ap);
        data(length, 0x0108, 0x0003AAAA, 0);
        lan(s.mine, s.other, 60);
        r.Tick(300);
        Settle(s, 4000);
        look();
        management(0x0000, ap);
    }
    // another channel does not reach the access point
    s.Tune(1);
    management(0x0040, ap);
    r.Tick(17000);
    look();
}

// A savestate in the middle of traffic, loaded into a new console.
void Snapshot(Script& s)
{
    Rig& r = s.r;
    s.PowerOn();
    r.W(0x012, 0xFFFF);
    s.Tune(1);
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    r.W(0x0D0, 0xFFFF);
    r.W(0x0E8, 1);
    r.W(0x0EA, 1);
    r.W(0x0EE, 1);
    for (int round = 0; round < 40; round++)
    {
        if (s.Rnd(2))
        {
            s.PutFrame(0x300, s.DataFrame(20 + s.Rnd(300)), 0x14);
            r.W(0x0AE, 0x0001);
            r.W(0x0A0, 0x8180);
        }
        else r.SendFrame(s.Packet(s.DataFrameTo(s.mine, 30 + s.Rnd(300)), 0x14), r.UsTimestamp());
        if (!s.Rnd(3))
        {
            r.W(0x040, (u16)(0x8000 | s.Rnd(2)));
            r.W(0x040, 0);
        }
        r.Tick(1 + s.Rnd(150));
        r.Load(r.Save());
        r.Tick(1 + s.Rnd(400));
        r.Read(kWifiBase + 0x054, 16);
        r.Read(kWifiBase + 0x0B6, 16);
        r.Check();
        if (!s.Rnd(4))
        {
            r.PowCnt(0);
            r.Load(r.Save());
            r.PowCnt(2);
            r.Tick(20);
        }
    }
}

struct Case
{
    const char* name;
    void (*run)(Script&);
    u8 console;
    u8 chip;
};

void RegistersShort(Script& s) { Registers(s, 20000); }

// The data filter as a client, which alone receives the frames to the reply
// address. An association response with an id makes it one.
void ReceiveAsClient(Script& s)
{
    s.PowerOn();
    s.r.W(0x012, 0xFFFF);
    s.Tune(1);
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    Bytes response = s.Body(30);
    response[4] = 1;
    response[5] = 0;
    Give(s, s.Packet(s.Mpdu(0x0010, s.mine, s.bssid, s.bssid, 1, response), 0x14));
    DataFilter(s);
}

const Case kCases[] = {
    {"registers", RegistersShort, 0xFF, 2},
    {"registers-lite", RegistersShort, 0x20, 3},
    {"every", EveryRegister, 0x43, 2},
    {"every-lite", EveryRegister, 0x63, 3},
    {"radio2", BasebandAndRF, 0xFF, 2},
    {"radio3", BasebandAndRF, 0x20, 3},
    {"power", Power, 0xFF, 2},
    {"clocks", Clocks, 0xFF, 2},
    {"transmit", Transmit, 0xFF, 2},
    {"receive", Receive, 0xFF, 2},
    {"buffer", Buffer, 0x20, 3},
    {"buffer-old", Buffer, 0x57, 2},
    {"host", Host, 0xFF, 2},
    {"client", Client, 0xFF, 2},
    {"ap", AccessPoint, 0xFF, 2},
    {"snapshot", Snapshot, 0x20, 3},
    {"receive-client", ReceiveAsClient, 0xFF, 2},
};

}

void ConstructedCases(Rig& rig, u32 seed, const std::string& only)
{
    for (const Case& c : kCases)
    {
        if (!only.empty() && only != c.name) continue;
        FirmwareSetup fw;
        fw.consoleType = c.console;
        fw.rfChipType = c.chip;
        fw.seed = seed + (u32)(&c - kCases);
        rig.Begin(c.name, 1, fw);
        Script s(rig, fw.seed * 7919);
        c.run(s);
        rig.End();
    }
}

}
