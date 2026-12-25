// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the reference on its own vectors and counts its instructions by kind of call,
// for comparison with `vramcheck --bench`. Both count each call on its own.
#include "replay.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "Savestate.h"
#include "stream.h"

namespace vramvec
{
using melonDS::NDS;
using melonDS::Savestate;

namespace
{
class Counter
{
public:
    Counter()
    {
        perf_event_attr attr {};
        attr.size = sizeof(attr);
        attr.type = PERF_TYPE_HARDWARE;
        attr.config = PERF_COUNT_HW_INSTRUCTIONS;
        attr.exclude_kernel = 1;
        attr.exclude_hv = 1;
        Fd = syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
    }
    bool Ok() const { return Fd >= 0; }
    u64 Now() const
    {
        u64 value = 0;
        if (read(Fd, &value, sizeof(value)) != sizeof(value)) return 0;
        return value;
    }

private:
    int Fd;
};

enum Kind
{
    R9_8, R9_16, R9_32, W9_8, W9_16, W9_32, R7, W7, CntWrite, ViewSame, ViewCopied, kKinds
};
const char* const kNames[kKinds] =
{
    "ARM9 read8", "ARM9 read16", "ARM9 read32", "ARM9 write8", "ARM9 write16", "ARM9 write32",
    "ARM7 read", "ARM7 write", "VRAMCNT write", "view, nothing to copy", "view, copied"
};

struct Totals
{
    u64 calls = 0, instructions = 0;
};

struct Run
{
    std::unique_ptr<NDS> Nds;
    Counter Instructions;
    Totals Kinds[kKinds];
    u64 Empty = 0;          // what a pair of counter reads costs

    template <typename Call> void Count(int kind, Call call)
    {
        const u64 before = Instructions.Now();
        call();
        One(kind, Instructions.Now() - before);
    }

    void One(int kind, u64 spent)
    {
        Kinds[kind].calls++;
        Kinds[kind].instructions += spent > Empty ? spent - Empty : 0;
    }

    // The `R` and `W` records.
    void Access(bool write, int cpu, int size, u32 address, u32 value)
    {
        NDS& nds = *Nds;
        const int kind = cpu ? (write ? W7 : R7) : (write ? W9_8 : R9_8) + (size >> 1);
        switch (kind)
        {
        case R9_8: Count(kind, [&] { nds.ARM9Read8(address); }); break;
        case R9_16: Count(kind, [&] { nds.ARM9Read16(address); }); break;
        case R9_32: Count(kind, [&] { nds.ARM9Read32(address); }); break;
        case W9_8: Count(kind, [&] { nds.ARM9Write8(address, value); }); break;
        case W9_16: Count(kind, [&] { nds.ARM9Write16(address, value); }); break;
        case W9_32: Count(kind, [&] { nds.ARM9Write32(address, value); }); break;
        case R7:
            if (size == 1) Count(kind, [&] { nds.ARM7Read8(address); });
            else if (size == 2) Count(kind, [&] { nds.ARM7Read16(address); });
            else Count(kind, [&] { nds.ARM7Read32(address); });
            break;
        default:
            if (size == 1) Count(kind, [&] { nds.ARM7Write8(address, value); });
            else if (size == 2) Count(kind, [&] { nds.ARM7Write16(address, value); });
            else Count(kind, [&] { nds.ARM7Write32(address, value); });
            break;
        }
    }
};

bool ReadFile(const std::string& path, std::vector<u8>& data)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    data.resize(length < 0 ? 0 : length);
    const bool ok = fread(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    u32 version = 0;
    if (ok && data.size() >= 8) memcpy(&version, &data[4], 4);
    return version == kVersion && !memcmp(data.data(), "VRVV", 4);
}
}

int Replay(const std::string& path)
{
    std::vector<u8> data;
    if (!ReadFile(path, data))
    {
        fprintf(stderr, "vramvec: %s is not a version %u vector file\n", path.c_str(), kVersion);
        return 1;
    }
    Run run;
    if (!run.Instructions.Ok())
    {
        fprintf(stderr, "vramvec: the instruction counter does not open (perf_event_open)\n");
        return 1;
    }
    run.Nds = std::make_unique<NDS>(melonDS::NDSArgs {}, nullptr);
    run.Nds->Reset();
    NDS& nds = *run.Nds;
    for (int i = 0; i < 1000; i++)
    {
        const u64 before = run.Instructions.Now();
        run.Empty += run.Instructions.Now() - before;
    }
    run.Empty /= 1000;
    std::unique_ptr<Savestate> saved;

    static const u32 cnt_address[kBanks] = { 0x04000240, 0x04000241, 0x04000242, 0x04000243,
        0x04000244, 0x04000245, 0x04000246, 0x04000248, 0x04000249 };
    size_t at = 8;
    auto u16_at = [&](size_t p) { u16 v; memcpy(&v, &data[p], 2); return v; };
    auto u32_at = [&](size_t p) { u32 v; memcpy(&v, &data[p], 4); return v; };

    while (at < data.size())
    {
        const u8 tag = data[at++];
        switch (tag)
        {
        case 'N': at += 1 + data[at]; break;
        case 'Z': nds.Reset(); break;
        case 'I':
        {
            for (int b = 0; b < kBanks; b++)
            {
                u32 size;
                u8* bank = Bank(nds, b, size);
                memcpy(bank, &data[at], size);
                at += size;
            }
            memcpy(nds.GPU.Palette, &data[at], kPaletteBytes); at += kPaletteBytes;
            memcpy(nds.GPU.OAM, &data[at], kOamBytes); at += kOamBytes;
            for (int b = 0; b < kBanks; b++) nds.ARM9IOWrite8(cnt_address[b], data[at + b]);
            at += 9;
            nds.GPU.VRAMSTAT = data[at++];
            at += kMaps * 2;
            for (int b = 0; b < kBanks; b++)
            {
                memcpy(nds.GPU.VRAMDirty[b].Data, &data[at], 32);
                at += 32;
            }
            nds.ARM9IOWrite16(0x04000304, u16_at(at));
            at += 2;
            break;
        }
        case 'C':
        {
            const u32 address = cnt_address[data[at]];
            const u64 before = run.Instructions.Now();
            nds.ARM9IOWrite8(address, data[at + 1]);
            run.One(CntWrite, run.Instructions.Now() - before);
            at += 2;
            break;
        }
        case 'P': nds.ARM9IOWrite16(0x04000304, u16_at(at)); at += 2; break;
        case 'R':
        case 'W':
        {
            const u32 address = u32_at(at + 2);
            if (address >> 24 != 4)        // VRAMSTAT is a register
                run.Access(tag == 'W', data[at], data[at + 1], address, u32_at(at + 6));
            at += 10;
            break;
        }
        case 'F':
        {
            const u64 before = run.Instructions.Now();
            const bool copied = Refresh(nds, data[at]);
            run.One(copied ? ViewCopied : ViewSame, run.Instructions.Now() - before);
            at += 10;
            break;
        }
        case 'X':       // not counted, but its bytes and marks decide later views
        {
            u32 line[256], line3d[256];
            u16 fifo[256];
            memcpy(line, &data[at + 10], sizeof(line));
            memcpy(line3d, &data[at + 10 + 1024], sizeof(line3d));
            memcpy(fifo, &data[at + 10 + 2048], sizeof(fifo));
            CaptureLine(nds, u32_at(at), u32_at(at + 4), u16_at(at + 8), line, line3d, fifo);
            at += 10 + 2048 + 512;
            break;
        }
        case 'S':
        {
            const u32 offset = u32_at(at);
            const u16 length = u16_at(at + 4);
            u32 base = 0;
            for (int b = 0; b < kBanks; b++)
            {
                u32 size;
                u8* bank = Bank(nds, b, size);
                if (offset >= base && offset < base + size) memcpy(bank + offset - base, &data[at + 6], length);
                base += size;
            }
            at += 6 + length;
            break;
        }
        case 'M':
        {
            const u16 block = u16_at(at);
            nds.GPU.VRAMDirty[block >> 8][block & 0xFF] = true;
            at += 2;
            break;
        }
        case 'K':
            at += 10;
            at += 1 + data[at] * 9;
            at += 1 + data[at] * 3;
            break;
        case 'A': at += 8 * (1 + kRegions); break;
        case 'V':
            saved = std::make_unique<Savestate>();
            nds.DoSavestate(saved.get());
            break;
        case 'L':
        {
            Savestate load(saved->Buffer(), saved->Length(), false);
            nds.DoSavestate(&load);
            break;
        }
        default:
            fprintf(stderr, "vramvec: unknown record %u at byte %zu\n", tag, at - 1);
            return 1;
        }
    }

    printf("%-24s %12s %16s %10s\n", "reference", "calls", "instructions", "each");
    for (int k = 0; k < kKinds; k++)
    {
        const Totals& t = run.Kinds[k];
        if (!t.calls) continue;
        printf("%-24s %12llu %16llu %10.1f\n", kNames[k], (unsigned long long)t.calls,
               (unsigned long long)t.instructions, double(t.instructions) / t.calls);
    }
    return 0;
}
}
