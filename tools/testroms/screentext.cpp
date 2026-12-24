// SPDX-License-Identifier: GPL-3.0-or-later
// Reads the screen of a test ROM from a VRAM bank A dump as 24 lines of 32 characters.
//
//   screentext ROM FONT_OFFSET rockwrestler|armwrestler|gbe VRAM.bin
//
// rockwrestler and armwrestler draw a 256x192 LCDC bitmap. Their glyphs come from the test
// ROM's own font, so no ROM data lives in this repository. The GBE+ ROMs use a text
// background whose map is at offset 0x1000; ROM and FONT_OFFSET are not used for them.
//
// Each 8x8 tile becomes the character whose glyph has the same foreground pixels,
// ' ' for an empty tile, or '?' if nothing matches.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

static std::vector<uint8_t> ReadFile(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "screentext: cannot open %s\n", path); exit(2); }
    std::vector<uint8_t> out;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return out;
}

int main(int argc, char** argv)
{
    if (argc != 5) { fprintf(stderr, "usage: screentext ROM FONT_OFFSET rockwrestler|armwrestler|gbe VRAM.bin\n"); return 2; }
    std::vector<uint8_t> rom = ReadFile(argv[1]), vram = ReadFile(argv[4]);
    size_t font = strtoull(argv[2], nullptr, 0);
    bool arm = std::string(argv[3]) == "armwrestler";
    if (vram.size() < 256 * 192 * 2) { fprintf(stderr, "screentext: VRAM dump too short\n"); return 2; }

    if (std::string(argv[3]) == "gbe")
    {
        // Map entries are the ROM's own character numbers: 0 space, 1-10 digits,
        // 11-36 letters, 37 the menu cursor. Upper bits select the palette.
        for (int ty = 0; ty < 24; ty++)
        {
            std::string line;
            for (int tx = 0; tx < 32; tx++)
            {
                size_t at = 0x1000 + 2 * (ty * 32 + tx);
                int c = (vram[at] | (vram[at + 1] << 8)) & 0x3FF;
                line += c == 0 ? ' ' : c <= 10 ? (char)('0' + c - 1) : c <= 36 ? (char)('A' + c - 11) : c == 37 ? '*' : '?';
            }
            puts(line.c_str());
        }
        return 0;
    }

    // armwrestler: space is glyph 0, other characters start at '%'; glyph byte 0 is background.
    // rockwrestler: glyphs are indexed by character code. The screen is cleared to grey
    // (palette index 2) and glyphs are drawn on white (index 3); both are background.
    // armwrestler draws its page titles one pixel below the tile grid.
    auto glyph = [&](int index) -> uint64_t
    {
        size_t at = font + 64 * (size_t)index;
        if (at + 64 > rom.size()) return 0;
        uint64_t m = 0;
        for (int i = 0; i < 64; i++)
            if (arm ? rom[at + i] != 0 : (rom[at + i] != 2 && rom[at + i] != 3)) m |= 1ull << i;
        return m;
    };
    std::vector<std::pair<uint64_t, char>> table;
    if (!arm) table.push_back({glyph(0x16), '>'});   // menu cursor
    for (int c = arm ? 37 : 33; c < 127; c++)
    {
        uint64_t m = glyph(arm ? c - 37 : c);
        if (m) table.push_back({m, (char)c});
    }

    // One text row, starting dx pixels right of the tile grid.
    auto row = [&](int ty, int dx)
    {
        std::string line;
        for (int tx = 0; tx < (dx ? 31 : 32); tx++)
        {
            uint64_t m = 0;
            for (int i = 0; i < 64; i++)
            {
                int y = ty * 8 + i / 8 + (arm && ty == 0 ? 1 : 0);
                size_t at = 2 * (y * 256 + dx + tx * 8 + i % 8);
                uint16_t px = (uint16_t)(vram[at] | (vram[at + 1] << 8));
                if (arm ? px != 0 : (px != 0x56B5 && px != 0x7FFF)) m |= 1ull << i;
            }
            char out = m ? '?' : ' ';
            if (m)
                for (auto& g : table)
                    if (g.first == m) { out = g.second; break; }
            line += out;
        }
        return line;
    };
    auto unknown = [](const std::string& s) { size_t n = 0; for (char c : s) n += c == '?'; return n; };

    for (int ty = 0; ty < 24; ty++)
    {
        std::string line = row(ty, 0);
        // Some armwrestler titles are also 4 pixels off horizontally.
        if (arm && ty == 0 && unknown(line)) { std::string half = row(ty, 4); if (unknown(half) < unknown(line)) line = half; }
        puts(line.c_str());
    }
    return 0;
}
