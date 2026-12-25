// SPDX-License-Identifier: GPL-3.0-or-later
// For each call of a frame: are its inputs the ones the same call (engine and
// line) had one frame before? The 3D line and the display FIFO are compared by
// value. A memory region counts as changed when its contents changed since that
// call, so a dirty mark set on every write reports at least as often. Palette and
// OAM are counted per engine, VRAM per area.
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "replay.h"
#include "stream.h"

namespace r2dvec
{
namespace
{
constexpr u32 kStateSize = 150;
const char* const kRegionName[kRegions] =
{
    "bg vram", "obj vram", "bg ext palette", "obj ext palette",
    "bg vram", "obj vram", "bg ext palette", "obj ext palette",
    "palette", "oam", "3d line", "display fifo", "lcdc vram",
};

// The inputs a call reads by value, by name.
using Values = std::vector<std::pair<const char*, std::vector<u8>>>;

struct Seen
{
    Values inputs;
    std::vector<u8> output;
    u64 record = 0, frame = 0;
};

struct Totals
{
    u64 calls = 0, sameInputs = 0, sameOutput = 0;
    std::map<std::string, u64> changed;
};

struct Scan
{
    Reader In;
    std::map<std::tuple<char, u32, u32>, Seen> Last;
    std::array<u64, kRegions> Written {};
    // Palette and OAM hold engine A's half first.
    std::array<u64, 2> PaletteWritten {}, OamWritten {};
    std::map<char, Totals> Kinds;
    std::vector<u8> Source3d = std::vector<u8>(kRegionSize[Line3d]);
    std::vector<u8> DisplayFifo = std::vector<u8>(kRegionSize[Fifo]);
    u64 Record = 0, Frame = 0;

    // The sprite line as one value, whether or not it is stored in full.
    std::vector<u8> Sprites()
    {
        const u8* start = In.Skip(1);
        const size_t n = (*start ? 256 * 4 + 256 : 0) + 4;
        In.Skip(n);
        return std::vector<u8>(start, start + 1 + n);
    }

    std::vector<u8> Bytes(size_t n)
    {
        const u8* p = In.Skip(n);
        return std::vector<u8>(p, p + n);
    }

    // `regions` are the memory areas the call reads.
    void Call(char kind, u32 engine, u32 line, Values inputs, std::vector<u8> output,
              const std::vector<Region>& regions)
    {
        Seen& last = Last[{ kind, engine, line }];
        if (Frame > 0 && last.frame + 1 == Frame && last.record)
        {
            Totals& t = Kinds[kind];
            t.calls++;
            bool same = true;
            std::map<std::string, bool> changed;
            for (size_t i = 0; i < inputs.size(); i++)
                if (i >= last.inputs.size() || inputs[i] != last.inputs[i])
                    changed[inputs[i].first] = true;
            for (Region r : regions)
            {
                const u64 written = r == Palette ? PaletteWritten[engine]
                                  : r == Oam ? OamWritten[engine]
                                  : Written[r];
                if (written > last.record) changed[kRegionName[r]] = true;
            }
            for (const auto& [name, _] : changed)
            {
                t.changed[name]++;
                same = false;
            }
            t.sameInputs += same;
            t.sameOutput += output == last.output;
        }
        last = { std::move(inputs), std::move(output), Record, Frame };
    }

    void Run()
    {
        while (!In.AtEnd())
        {
            const u8 tag = In.Get<u8>();
            Record++;
            switch (tag)
            {
            case 'N':
                In.Skip(In.Get<u8>());
                Last.clear();
                Written.fill(0);
                PaletteWritten.fill(0);
                OamWritten.fill(0);
                Source3d.assign(Source3d.size(), 0);
                DisplayFifo.assign(DisplayFifo.size(), 0);
                Frame = 0;
                break;
            case 'F': Frame++; break;
            case 'M':
            case 'E':
            {
                const u8 region = In.Get<u8>();
                const u32 offset = In.Get<u32>();
                const u32 length = In.Get<u32>();
                const u8* bytes = In.Skip(length);
                if (tag == 'M' && region == Line3d) memcpy(&Source3d[offset], bytes, length);
                if (tag == 'M' && region == Fifo) memcpy(&DisplayFifo[offset], bytes, length);
                // M records are 512 bytes or less, so each is inside one half
                if (tag == 'M' && region == Palette) PaletteWritten[offset >= 1024] = Record;
                if (tag == 'M' && region == Oam) OamWritten[offset >= 1024] = Record;
                if (tag == 'M') Written[region] = Record;
                else Written[Lcdc] = Record;
                break;
            }
            case 'Z': In.Skip(kStateSize); break;
            case 'W': In.Skip(9 + 2 * kStateSize); break;
            case 'R': In.Skip(9 + kStateSize); break;
            case 'H': In.Skip(8); break;
            case 'L':
            {
                const u16 line = In.Get<u16>();
                auto state = Bytes(kStateSize);
                u32 num;
                memcpy(&num, state.data(), 4);
                auto sprites = Sprites();
                In.Skip(kStateSize);
                auto output = Bytes(256 * 4);
                Sprites();
                Values inputs { { "registers", std::move(state) }, { "sprite line", std::move(sprites) } };
                if (num)
                {
                    Call('L', num, line, std::move(inputs), std::move(output),
                         { BgB, BgExtPalB, ObjExtPalB, Palette });
                }
                else
                {
                    inputs.emplace_back("3d line", Source3d);
                    Call('L', num, line, std::move(inputs), std::move(output),
                         { BgA, BgExtPalA, ObjExtPalA, Palette });
                }
                break;
            }
            case 'S':
            {
                const u16 line = In.Get<u16>();
                auto state = Bytes(kStateSize);
                u32 num;
                memcpy(&num, state.data(), 4);
                auto before = Sprites();
                auto output = Sprites();
                // a disabled engine keeps the sprite line, any other clears it first
                const bool enabled = state[4] != 0;
                Values inputs { { "registers", std::move(state) } };
                if (!enabled) inputs.emplace_back("sprite line", std::move(before));
                if (num)
                    Call('S', num, line, std::move(inputs), std::move(output), { ObjB, Oam });
                else
                    Call('S', num, line, std::move(inputs), std::move(output), { ObjA, Oam });
                break;
            }
            case 'O':
            {
                const u16 line = In.Get<u16>();
                auto regs = Bytes(2 + 2 + 4 + 1 + 1 + 2 + 4 + 4);
                const bool capture = regs[8] != 0;
                u32 control;
                memcpy(&control, &regs[12], 4);
                const u32 display = (control >> 16) & 3;
                Values inputs { { "registers", std::move(regs) },
                                { "engine lines", Bytes(2 * 256 * 4) } };
                auto output = Bytes(2 * 256 * 4);
                In.Get<u32>();
                std::vector<Region> regions;
                if (capture || display == 2) regions.push_back(Lcdc);
                if (capture || display == 3) inputs.emplace_back("display fifo", DisplayFifo);
                if (capture) inputs.emplace_back("3d line", Source3d);
                Call('O', 0, line, std::move(inputs), std::move(output), regions);
                break;
            }
            default:
                fprintf(stderr, "r2dvec: unknown record tag %u\n", tag);
                return;
            }
        }
    }
};

double Percent(u64 n, u64 total) { return total ? 100.0 * n / total : 0; }

}

int Stats(const std::string& path)
{
    Scan scan;
    std::string err;
    if (!scan.In.Open(path, err))
    {
        fprintf(stderr, "r2dvec: %s\n", err.c_str());
        return 1;
    }
    scan.Run();
    const std::pair<char, const char*> kinds[] = { { 'S', "sprites" }, { 'L', "lines" }, { 'O', "output" } };
    for (const auto& [kind, name] : kinds)
    {
        const Totals& t = scan.Kinds[kind];
        printf("%-8s %7llu calls  inputs unchanged %5.1f%%  output unchanged %5.1f%%\n", name,
               (unsigned long long)t.calls, Percent(t.sameInputs, t.calls), Percent(t.sameOutput, t.calls));
        for (const auto& [input, n] : t.changed)
            printf("         %-16s changed for %5.1f%% of calls\n", input.c_str(), Percent(n, t.calls));
    }
    return 0;
}

}
