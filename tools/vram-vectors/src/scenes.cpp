// SPDX-License-Identifier: GPL-3.0-or-later
// Constructed sequences: every VRAMCNT value of every bank, random accesses by both
// CPUs, consumers asking for views in random order, the capture unit, savestate load
// and reset.
#include "scenes.h"

#include <cstring>
#include <memory>
#include <vector>

#include "Savestate.h"

namespace vramvec
{
using melonDS::NDS;
using melonDS::Savestate;
namespace
{
constexpr u32 kCntValueMask[kBanks] = { 0x9B, 0x9B, 0x9F, 0x9F, 0x87, 0x9F, 0x9F, 0x83, 0x83 };
// VRAMCNT_A..G, then H and I past WRAMCNT.
constexpr u32 kCntAddress[kBanks] = { 0x04000240, 0x04000241, 0x04000242, 0x04000243,
                                      0x04000244, 0x04000245, 0x04000246, 0x04000248,
                                      0x04000249 };
// First map entry of each region, and one past the last.
constexpr int kFirstEntry[kRegions + 1] = { 1, 33, 49, 57, 65, 69, 70, 74, 75, 79, 87 };

struct Session
{
    NDS& nds;
    Writer& out;
    u64 seed = 0;

    u32 Rand()
    {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        return seed >> 32;
    }
    u32 Below(u32 n) { return Rand() % n; }
    bool Chance(u32 percent) { return Below(100) < percent; }

    void Scene(const std::string& name, u64 number)
    {
        seed = number * 0x9E3779B97F4A7C15ull + 1;
        out.Scene(name);
        Reset();
    }

    void Reset()
    {
        nds.Reset();
        out.Reset();
        Power(0x820F);
    }

    void Power(u16 value)
    {
        nds.ARM9IOWrite16(0x04000304, value);
        out.Power();
    }

    void Cnt(int bank, u8 value)
    {
        nds.ARM9IOWrite8(kCntAddress[bank], value);
        out.Cnt(bank, value);
        out.State();
    }

    u32 Read(int cpu, int size, u32 address)
    {
        address &= ~u32(size - 1);
        u32 value;
        if (cpu == 0)
            value = size == 1 ? nds.ARM9Read8(address) : size == 2 ? nds.ARM9Read16(address) : nds.ARM9Read32(address);
        else
            value = size == 1 ? nds.ARM7Read8(address) : size == 2 ? nds.ARM7Read16(address) : nds.ARM7Read32(address);
        out.Access(false, cpu, size, address, value);
        return value;
    }

    void Write(int cpu, int size, u32 address, u32 value)
    {
        address &= ~u32(size - 1);
        if (size < 4) value &= (1u << (8 * size)) - 1;
        out.Access(true, cpu, size, address, value);
        if (cpu == 0)
        {
            if (size == 1) nds.ARM9Write8(address, value);
            else if (size == 2) nds.ARM9Write16(address, value);
            else nds.ARM9Write32(address, value);
        }
        else
        {
            if (size == 1) nds.ARM7Write8(address, value);
            else if (size == 2) nds.ARM7Write16(address, value);
            else nds.ARM7Write32(address, value);
        }
    }

    void View(int region) { out.View(region, Refresh(nds, region)); }

    // The mark the capture unit leaves, on its own.
    void Mark(u16 block)
    {
        nds.GPU.VRAMDirty[block >> 8][block & 0xFF] = true;
        out.Mark(block);
    }

    // Sparse random bytes in every bank, stored behind the dirty bits' back, so that
    // the OR of overlapping banks stays telling.
    void Fill()
    {
        u32 offset = 0;
        for (int b = 0; b < kBanks; b++)
        {
            u32 size;
            u8* bank = Bank(nds, b, size);
            for (u32 i = 0; i < size; i += 4)
            {
                const u32 word = Rand() & Rand();
                memcpy(bank + i, &word, 4);
            }
            for (u32 i = 0; i < size; i += 512)
                out.Stored(offset + i, bank + i, 512);
            offset += size;
        }
        for (u32 i = 0; i < kPaletteBytes; i += 4)
        {
            Write(0, 4, 0x05000000 + i, Rand());
            Write(0, 4, 0x07000000 + i, Rand());
        }
    }

    u8 RandomCnt(int bank)
    {
        u32 v = Rand() & kCntValueMask[bank] & ~0x80;
        if (Chance(85)) v |= 0x80;
        v |= Rand() & ~kCntValueMask[bank];
        return v;
    }

    // An address the ARM9 reaches VRAM, palette or OAM by, mirrors included.
    u32 Address9()
    {
        const u32 pick = Below(16);
        if (pick == 0) return 0x05000000 + (Chance(80) ? Below(0x800) : Rand() & 0xFFFFFF);
        if (pick == 1) return 0x07000000 + (Chance(80) ? Below(0x800) : Rand() & 0xFFFFFF);
        const u32 base = 0x06000000 + Below(5) * 0x200000;
        if (base == 0x06800000)
        {
            // past the banks, the rest of each mebibyte is unmapped
            const u32 offset = Chance(20) ? Below(0x29) * 0x4000 + Below(16) - 8
                               : Below(Chance(75) ? 0xA8000 : 0x100000);
            return 0x06800000 + (offset & 0xFFFFF) + (Chance(20) ? Below(8) << 20 : 0);
        }
        const u32 offset = Chance(20) ? Below(32) * 0x4000 + Below(16) - 8
                           : Chance(70) ? Below(0x80000) : Below(0x200000);
        return base + (offset & 0x1FFFFF);
    }

    u32 Address7()
    {
        return 0x06000000 + (Chance(80) ? Below(0x40000) : Rand() & 0xFFFFFF);
    }

    // An address that reaches `bank` as it is now mapped, or false if no CPU does.
    bool AddressOf(int bank, int& cpu, u32& address, int& region)
    {
        u32 maps[kMaps];
        Maps(nds, maps);
        int entries[kMaps];
        int n = 0;
        for (int i = 0; i < kMaps; i++)
            if (maps[i] & (1u << bank)) entries[n++] = i;
        if (!n) return false;
        const int entry = entries[Below(n)];
        region = -1;
        for (int r = 0; r < kRegions; r++)
            if (entry >= kFirstEntry[r] && entry < kFirstEntry[r + 1]) region = r;
        u32 size;
        Bank(nds, bank, size);
        cpu = 0;
        if (entry == 0)
        {
            u32 offset = 0;
            for (int b = 0; b < bank; b++)
            {
                u32 s;
                Bank(nds, b, s);
                offset += s;
            }
            address = 0x06800000 + offset + Below(size);
            return true;
        }
        if (entry >= 87)
        {
            cpu = 1;
            address = 0x06000000 + (entry - 87) * 0x20000 + Below(0x20000);
            return true;
        }
        if (region >= 4) return false;
        static const u32 base[4] = { 0x06000000, 0x06400000, 0x06200000, 0x06600000 };
        address = base[region] + (entry - kFirstEntry[region]) * 0x4000 + Below(0x4000);
        return true;
    }

    // One access that reaches `bank` if any CPU can; a view of it if none can.
    void Touch(int bank, bool write)
    {
        int cpu, region = -1;
        u32 address;
        if (!AddressOf(bank, cpu, address, region))
        {
            if (region >= 0) View(region);
            return;
        }
        const int size = 1 << Below(3);
        if (write) Write(cpu, size, address, Rand());
        else Read(cpu, size, address);
    }

    void RandomAccess(u32 write_percent)
    {
        const int cpu = Chance(25);
        const int size = 1 << Below(3);
        const u32 address = cpu ? Address7() : Address9();
        if (Chance(write_percent)) Write(cpu, size, address, Rand());
        else Read(cpu, size, address);
    }

    void Capture(u32 cnt, u32 dispcnt, u32 line_number)
    {
        u32 line3d[256];
        u32 line[256];
        u16 fifo[256];
        for (int i = 0; i < 256; i++)
        {
            line[i] = Rand() & 0x1F3F3F3F;
            line3d[i] = Rand() & 0x1F3F3F3F;
            fifo[i] = Rand();
        }
        CaptureLine(nds, cnt, dispcnt, line_number, line, line3d, fifo);
        out.Capture(cnt, dispcnt, line_number, line, line3d, fifo);
        out.State();
    }

    void RandomCapture()
    {
        u32 cnt = Rand() & 0xEF3F1F1F;
        if (Chance(60)) cnt |= 0x003C0000;      // 256x192 at offset 3, which wraps
        const int bank = (cnt >> 16) & 3;
        if (Chance(50)) Cnt(bank, 0x80);
        Capture(cnt, Rand() & 0x000F0000, Below(192));
    }
};

// Every VRAMCNT value of every bank after every other, with other banks overlapping.
void MapScene(Session& s)
{
    for (int bank = 0; bank < kBanks; bank++)
    {
        s.Scene(std::string("map ") + char('A' + bank), 100 + bank);
        s.Fill();
        std::vector<u8> values;
        for (u32 v = 0; v < 256; v++)
            if ((v & kCntValueMask[bank]) == v) values.push_back(v);
        u32 pair = 0;
        for (u8 from : values)
        {
            for (u8 to : values)
            {
                if (pair++ % 61 == 0)
                    for (int other = 0; other < kBanks; other++)
                        if (other != bank) s.Cnt(other, s.RandomCnt(other));
                const u8 junk = ~kCntValueMask[bank];
                s.Cnt(bank, from | (s.Rand() & junk));
                if (s.Chance(30)) s.Touch(bank, s.Chance(40));
                s.Cnt(bank, to | (s.Rand() & junk));
                s.Touch(bank, s.Chance(40));
                s.RandomAccess(30);
                if (s.Chance(8)) s.View(s.Below(kRegions));
            }
            s.out.Memory();
        }
    }
}

// Random accesses through random overlapping mappings, with palette and OAM power.
void AccessScene(Session& s)
{
    s.Scene("access", 200);
    s.Fill();
    for (int round = 0; round < 80; round++)
    {
        for (int bank = 0; bank < kBanks; bank++)
            if (s.Chance(60)) s.Cnt(bank, s.RandomCnt(bank));
        // half the rounds pile banks on one region
        if (round & 1)
        {
            static const u8 piles[4][7] = {
                { 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81 },
                { 0x82, 0x82, 0, 0, 0x82, 0x82, 0x82 },
                { 0x83, 0x83, 0x83, 0x83, 0x83, 0x83, 0x83 },
                { 0x80, 0x80, 0x82, 0x82, 0x84, 0x85, 0x85 } };
            const u32 pile = s.Below(4);
            for (int bank = 0; bank < 7; bank++)
                if (s.Chance(75)) s.Cnt(bank, piles[pile][bank]);
        }
        // each engine's bit alone and with the other bits, and everything off
        static const u16 powers[] = { 0x820D, 0x800F, 0x800D, 0x0000, 0x0002, 0x0200, 0x0202 };
        if (round % 4 == 3)
            s.Power(powers[round / 4 % 7]);
        else if (round % 4 == 1)
            s.Power(0x820F);
        for (int i = 0; i < 1200; i++)
            s.RandomAccess(45);
        for (int region = 0; region < kRegions; region++)
            if (s.Chance(30)) s.View(region);
        s.out.State();
        if (round % 8 == 7) s.out.Memory();
    }
}

// Banks move among a few places while consumers look at random, which leaves views
// stale the way the reference leaves them.
struct Churn
{
    Session& s;
    u8 homes[kBanks][4];
    int ignored = 0;

    void PickHomes()
    {
        for (int bank = 0; bank < kBanks; bank++)
        {
            homes[bank][0] = 0x80;
            for (int i = 1; i < 4; i++) homes[bank][i] = s.RandomCnt(bank) | 0x80;
        }
    }

    void Move()
    {
        const int bank = s.Below(kBanks);
        const u32 pick = s.Below(20);
        s.Cnt(bank, pick == 0 ? s.RandomCnt(bank) : pick == 1 ? 0 : homes[bank][s.Below(4)]);
    }

    void Step()
    {
        const u32 pick = s.Below(100);
        if (pick < 25) Move();
        else if (pick < 55)
        {
            s.Touch(s.Below(kBanks), true);
            s.out.State();
        }
        else if (pick < 62) s.RandomAccess(20);
        else if (pick < 95)
        {
            // one region goes unwatched for a long stretch
            if (s.Below(100) == 0) ignored = s.Below(kRegions);
            const int region = s.Below(kRegions);
            if (region != ignored)
            {
                s.View(region);
                s.out.State();
            }
        }
        else if (pick < 97) s.RandomCapture();
        else if (pick < 98)
        {
            s.Mark(s.Below(5 * 256));      // banks A to E, where captures reach
            s.out.State();
        }
        else
            // the same consumers again, with nothing between
            for (int region = 0; region < kRegions; region++)
                s.View(region);
    }
};

void ViewScene(Session& s)
{
    for (int round = 0; round < 6; round++)
    {
        s.Scene("views " + std::to_string(round), 300 + round);
        s.Fill();
        Churn churn { s, {} };
        churn.PickHomes();
        for (int i = 0; i < 12000; i++)
        {
            if (i % 3000 == 2999) churn.PickHomes();
            churn.Step();
            if (i % 1000 == 999) s.out.Memory();
        }
    }
}

// A savestate keeps VRAMCNT, VRAMSTAT, the map words and the bytes. Dirty bits and
// views start over.
void LoadScene(Session& s)
{
    s.Scene("load", 400);
    s.Fill();
    Churn churn { s, {} };
    churn.PickHomes();
    for (int round = 0; round < 40; round++)
    {
        for (int i = 0, n = s.Below(200); i < n; i++) churn.Step();
        Savestate saved;
        s.nds.DoSavestate(&saved);
        s.out.Save();
        for (int i = 0, n = s.Below(200); i < n; i++) churn.Step();
        Savestate load(saved.Buffer(), saved.Length(), false);
        s.nds.DoSavestate(&load);
        s.out.Load();
        s.out.State();
        s.out.Memory();
        if (round % 4 == 0)
        {
            // A recording starts like this: a loaded console that no view has
            // looked at since, handed over whole.
            for (int i = 0; i < 20; i++) churn.Move();
            for (int i = 0; i < 100; i++) s.RandomAccess(100);
            s.out.Reset();
            s.out.Initial();
            s.out.State();
        }
        for (int i = 0, n = s.Below(100); i < n; i++) churn.Step();
        s.out.Memory();
    }
}

void ResetScene(Session& s)
{
    s.Scene("reset", 500);
    Churn churn { s, {} };
    for (int round = 0; round < 6; round++)
    {
        s.Fill();
        churn.PickHomes();
        for (int i = 0; i < 1500; i++) churn.Step();
        s.Reset();
        s.out.State();
        s.out.Memory();
        for (int region = 0; region < kRegions; region++) s.View(region);
        for (int i = 0; i < 200; i++) s.RandomAccess(10);
    }
}

// Each quirk on its own, so a failure names it.
void QuirkScenes(Session& s)
{
    s.Scene("stale view", 600);
    s.Fill();
    s.Cnt(0, 0x81);
    s.View(0);
    s.Cnt(0, 0x80);
    for (u32 i = 0; i < 0x20000; i += 1024) s.Write(0, 4, 0x06800000 + i, i + 1);
    s.out.State();
    s.Cnt(0, 0x82);
    s.View(1);
    s.out.State();
    s.Cnt(0, 0x81);
    s.View(0);
    s.Read(0, 4, 0x06000000);
    s.out.Memory();

    s.Scene("VRAMSTAT", 601);
    for (int bank = 2; bank < 4; bank++)
    {
        for (u8 value : { 0x82, 0x82, 0x8A, 0x8A, 0x81, 0x82, 0x00, 0x00 })
        {
            s.Cnt(bank, value);
            s.Read(1, 1, 0x04000240);
        }
    }
    s.Cnt(2, 0x82);
    s.Cnt(3, 0x8A);
    s.Cnt(2, 0x82);
    s.Write(1, 1, 0x06000001, 0x5A);
    s.Write(1, 2, 0x06020002, 0x1234);
    s.Read(1, 4, 0x06000000);
    s.Read(1, 4, 0x06020000);
    s.out.State();

    // Offset 3, 256x192: from line 64 the unit wraps within its bank and marks the
    // blocks past it.
    for (int bank = 0; bank < 4; bank++)
    {
        s.Scene("capture wrap, bank " + std::string(1, 'A' + bank), 602 + bank);
        s.Fill();
        const int next = bank + 1;
        const u8 watch = next < 4 ? 0x83 : 0x84;   // the next bank as texture, or E as extended palette
        const int region = next < 4 ? 8 : 4;
        s.Cnt(next, watch);
        s.View(region);
        s.Cnt(bank, 0x83);
        s.View(8);
        for (u32 line : { 0, 63, 64, 100, 127, 128, 191 })
        {
            s.Cnt(bank, 0x80);
            s.Capture(0x803C0000u | (bank << 16), 0, line);
            s.Cnt(bank, 0x83);
            s.View(8);
            s.out.State();
            s.View(region);
            s.out.State();
        }
        s.out.Memory();
    }

    s.Scene("extended palettes", 610);
    s.Fill();
    s.Cnt(5, 0x80);
    s.Cnt(6, 0x80);
    for (u32 i = 0; i < 0x4000; i += 4)
    {
        s.Write(0, 4, 0x06890000 + i, 0x11110000 + i);
        s.Write(0, 4, 0x06894000 + i, 0x00002222 + (i << 16));
    }
    for (u8 f : { 0x85, 0x00 })
    {
        for (u8 g : { 0x85, 0x00 })
        {
            s.Cnt(5, f);
            s.Cnt(6, g);
            s.View(5);
        }
    }

    // Writes to a bank while it is away from a view, which then finds the mapping it
    // last saw and only the written blocks to copy.
    auto rewrite = [&](int bank, u8 cnt, u32 lcdc, std::initializer_list<u32> offsets, int region)
    {
        s.View(region);
        s.Cnt(bank, 0x80);
        for (u32 offset : offsets) s.Write(0, 4, lcdc + offset, s.Rand());
        s.Cnt(bank, cnt);
        s.View(region);
        s.out.State();
    };
    // two runs of blocks and the last block of an 8 KiB palette
    s.Cnt(5, 0x85);
    rewrite(5, 0x85, 0x06890000, { 0x0000, 0x0A00, 0x1FFC }, 5);
    s.Cnt(8, 0x83);
    rewrite(8, 0x83, 0x068A0000, { 0x0000, 0x1FFC }, 7);
    // only the higher of two banks in one place is written
    for (const auto& [region, cnt] : { std::pair<int, u8>{ 4, 0x84 }, std::pair<int, u8>{ 9, 0x83 } })
    {
        for (int bank = 4; bank < 7; bank++) s.Cnt(bank, 0);
        s.Cnt(4, cnt);
        s.Cnt(5, cnt);
        rewrite(5, cnt, 0x06890000, { 0x0200 }, region);
        s.Cnt(4, 0);
        s.Cnt(6, cnt);
        rewrite(6, cnt, 0x06894000, { 0x0200 }, region);
    }
    s.out.Memory();

    s.Scene("overlap", 611);
    s.Fill();
    for (int bank = 0; bank < 7; bank++) s.Cnt(bank, 0x81);
    for (u32 i = 0; i < 0x20000; i += 0x1FFC)
    {
        s.Read(0, 4, 0x06000000 + i);
        s.Write(0, 2, 0x06000000 + i, s.Rand());
        s.Read(0, 4, 0x06000000 + i);
        s.View(0);
    }
    for (u32 i = 0; i < 0x20000; i += 0x4000) s.Read(0, 4, 0x06000000 + i);
    s.out.State();
    for (int bank = 0; bank < 7; bank++) s.Cnt(bank, 0);
    for (u32 i = 0; i < 0x20000; i += 0x4000) s.Read(0, 4, 0x06000000 + i);
    s.out.Memory();

    s.Scene("8-bit writes", 612);
    s.Fill();
    s.Cnt(0, 0x81);
    s.Cnt(1, 0x80);
    s.Cnt(2, 0x82);
    for (u32 address : { 0x05000001u, 0x05000401u, 0x06000003u, 0x06820001u, 0x07000005u, 0x07000405u })
    {
        for (int size : { 1, 2 })
        {
            s.Write(0, size, address, 0xA5A5);
            s.Read(0, 4, address);
        }
    }
    s.Write(1, 1, 0x06000003, 0xA5);
    s.Read(1, 4, 0x06000000);
    s.out.State();
    s.out.Memory();

    // F, G, H and I repeat inside their slots.
    s.Scene("mirrors", 613);
    s.Fill();
    for (int bank = 0; bank < kBanks; bank++) s.Cnt(bank, 0x80);
    for (u32 i = 0; i < 0x100000; i += 0x1000)
    {
        s.Read(0, 4, 0x06800000 + i);
        s.Read(0, 4, 0x06F00000 + i);
    }
    static const u8 layouts[][kBanks] = {
        { 0x81, 0, 0x84, 0x84, 0, 0x81, 0x89, 0x81, 0x81 },
        { 0x82, 0x8A, 0, 0, 0, 0x92, 0x9A, 0x81, 0x82 },
        { 0, 0, 0, 0, 0x82, 0x81, 0x81, 0, 0x81 } };
    for (const auto& layout : layouts)
    {
        for (int bank = 0; bank < kBanks; bank++) s.Cnt(bank, layout[bank]);
        for (u32 base = 0x06000000; base < 0x06800000; base += 0x200000)
            for (u32 i = 0; i < 0x80000; i += 0x1000)
            {
                s.Read(0, 4, base + i + 8);
                if (i % 0x3000 == 0) s.Write(0, 2, base + i + 2, s.Rand());
            }
        for (int region = 0; region < kRegions; region++) s.View(region);
        s.out.State();
        s.out.Memory();
    }
}
}

bool RecordScenes(NDS& nds, Writer& out, const std::string& only)
{
    static const std::pair<const char*, void (*)(Session&)> scenes[] = {
        { "quirks", QuirkScenes }, { "map", MapScene }, { "access", AccessScene },
        { "views", ViewScene }, { "load", LoadScene }, { "reset", ResetScene } };
    Session session { nds, out };
    bool found = false;
    for (const auto& [name, scene] : scenes)
    {
        if (!only.empty() && only != name) continue;
        scene(session);
        found = true;
    }
    return found;
}
}
