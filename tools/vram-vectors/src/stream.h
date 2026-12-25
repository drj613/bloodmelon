// SPDX-License-Identifier: GPL-3.0-or-later
// Vector file: VRAM traffic and what the reference holds after it.
//
// Little-endian. "VRVV", u32 version, then records until end of file. Each record
// is a tag byte and a body.
//
//   N  u8 length, name                a scene starts
//   Z                                 console reset: VRAM state, banks, palette,
//                                     OAM, views and POWCNT1 become zero
//   I  banks[0xA4000], palette[0x800], OAM[0x800], u8 VRAMCNT[9], u8 VRAMSTAT,
//      u16 map[89], u64 dirty[36], u16 POWCNT1
//                                     the console as a recording finds it
//   C  u8 bank, u8 value              VRAMCNT write
//   P  u16 value                      POWCNT1 as the console now holds it
//   R  u8 cpu, u8 size, u32 address, u32 value      read and its result
//   W  u8 cpu, u8 size, u32 address, u32 value      write
//   F  u8 region, u8 changed, u64 hash              a consumer asks for its view.
//                                     changed is 2 where the recording cannot see it
//   X  u32 DISPCAPCNT, u32 DISPCNT, u16 VCount, u32 line[256], u32 line3d[256],
//      u16 fifo[256]                  one captured line, through the output stage
//   S  u32 offset, u16 length, bytes  bytes put in the banks without a dirty mark: a
//                                     scene's fill, or what the capture unit stored
//   M  u16 block                      the 512-byte block the capture unit marks written
//   K  u8 VRAMSTAT, u8 VRAMCNT[9], u8 n, n x (u8 word, u64 bits),
//      u8 m, m x (u8 entry, u16 banks)
//                                     state: every nonzero word of the dirty bits, and
//                                     the map entries that changed since the K before
//   A  u64 hash of banks, palette and OAM, u64 hash of each of the 10 views
//   V                                 savestate save
//   L                                 load of the state V saved
//
// Regions are numbered in savestate order: 0 ABG, 1 AOBJ, 2 BBG, 3 BOBJ,
// 4 ABGExtPal, 5 AOBJExtPal, 6 BBGExtPal, 7 BOBJExtPal, 8 Texture, 9 TexPal.
// The 89 map entries are the `VRAMMap_*` words in savestate order: LCDC, ABG[32],
// AOBJ[16], BBG[8], BOBJ[8], ABGExtPal[4], AOBJExtPal, BBGExtPal[4], BOBJExtPal,
// Texture[4], TexPal[8], ARM7[2]. Hashes are FNV-1a over 64-bit words.
#pragma once

#include <array>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "NDS.h"

namespace vramvec
{
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

constexpr u32 kVersion = 1;
constexpr int kBanks = 9;
constexpr int kRegions = 10;
constexpr int kMaps = 89;
constexpr int kDirtyWords = 36;
constexpr u32 kBankBytes = 0xA4000;
constexpr u32 kPaletteBytes = 0x800;
constexpr u32 kOamBytes = 0x800;

u64 Hash(const void* data, size_t size);

// Views of the reference's private layout by the numbering above.
const u8* View(const melonDS::NDS& nds, int region, u32& size);
void Maps(const melonDS::NDS& nds, u32 out[kMaps]);
u8* Bank(melonDS::NDS& nds, int bank, u32& size);
// Runs the reference's `DeriveState` and copy for a region; true if it copied anything.
bool Refresh(melonDS::NDS& nds, int region);
// Puts one line through the reference's capture unit.
void CaptureLine(melonDS::NDS& nds, u32 cnt, u32 dispcnt, u32 vcount, const u32* line,
                 u32* line3d, const u16* fifo);

class Writer
{
public:
    Writer(const std::string& path, melonDS::NDS& nds);
    ~Writer();
    bool Ok() const { return File && !Failed; }

    void Scene(const std::string& name);
    void Reset();
    void Initial();
    void Cnt(int bank, u8 value);
    void Power();
    void Access(bool write, int cpu, int size, u32 address, u32 value);
    void View(int region, int changed);
    void Capture(u32 cnt, u32 dispcnt, u16 vcount, const u32* line, const u32* line3d, const u16* fifo);
    void Stored(u32 offset, const u8* bytes, u16 length);
    void Mark(u16 block);
    void State();
    void Memory();
    void Save();
    void Load();

private:
    template <typename T> void Put(T value)
    {
        const u8* p = reinterpret_cast<const u8*>(&value);
        Buffer.insert(Buffer.end(), p, p + sizeof(T));
    }
    void Put(const void* data, size_t size)
    {
        const u8* p = static_cast<const u8*>(data);
        Buffer.insert(Buffer.end(), p, p + size);
    }
    void Flush();

    melonDS::NDS& Nds;
    FILE* File;
    bool Failed = false;
    std::vector<u8> Buffer;
    std::array<u32, kMaps> LastMaps {};
};
}
