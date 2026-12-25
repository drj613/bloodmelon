// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream.h"

#include <cstring>

#include "../../render2d-vectors/src/peek.h"

namespace vramvec
{
using melonDS::NDS;
using melonDS::NonStupidBitField;
using melonDS::SoftRenderer;
namespace peek = r2dvec::peek;

u64 Hash(const void* data, size_t size)
{
    u64 h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < size; i += 8)
    {
        u64 word;
        memcpy(&word, static_cast<const u8*>(data) + i, 8);
        h = (h ^ word) * 0x100000001B3ull;
    }
    return h;
}

const u8* View(const NDS& nds, int region, u32& size)
{
    const auto& gpu = nds.GPU;
    switch (region)
    {
    case 0: size = sizeof(gpu.VRAMFlat_ABG); return gpu.VRAMFlat_ABG;
    case 1: size = sizeof(gpu.VRAMFlat_AOBJ); return gpu.VRAMFlat_AOBJ;
    case 2: size = sizeof(gpu.VRAMFlat_BBG); return gpu.VRAMFlat_BBG;
    case 3: size = sizeof(gpu.VRAMFlat_BOBJ); return gpu.VRAMFlat_BOBJ;
    case 4: size = sizeof(gpu.VRAMFlat_ABGExtPal); return gpu.VRAMFlat_ABGExtPal;
    case 5: size = sizeof(gpu.VRAMFlat_AOBJExtPal); return gpu.VRAMFlat_AOBJExtPal;
    case 6: size = sizeof(gpu.VRAMFlat_BBGExtPal); return gpu.VRAMFlat_BBGExtPal;
    case 7: size = sizeof(gpu.VRAMFlat_BOBJExtPal); return gpu.VRAMFlat_BOBJExtPal;
    case 8: size = sizeof(gpu.VRAMFlat_Texture); return gpu.VRAMFlat_Texture;
    default: size = sizeof(gpu.VRAMFlat_TexPal); return gpu.VRAMFlat_TexPal;
    }
}

bool Refresh(NDS& nds, int region)
{
    auto& gpu = nds.GPU;
    auto run = [&](auto& tracking, const u32* maps, auto copy)
    {
        auto dirty = tracking.DeriveState(maps, gpu);
        return (gpu.*copy)(dirty);
    };
    using G = melonDS::GPU;
    switch (region)
    {
    case 0: return run(gpu.VRAMDirty_ABG, gpu.VRAMMap_ABG, &G::MakeVRAMFlat_ABGCoherent);
    case 1: return run(gpu.VRAMDirty_AOBJ, gpu.VRAMMap_AOBJ, &G::MakeVRAMFlat_AOBJCoherent);
    case 2: return run(gpu.VRAMDirty_BBG, gpu.VRAMMap_BBG, &G::MakeVRAMFlat_BBGCoherent);
    case 3: return run(gpu.VRAMDirty_BOBJ, gpu.VRAMMap_BOBJ, &G::MakeVRAMFlat_BOBJCoherent);
    case 4: return run(gpu.VRAMDirty_ABGExtPal, gpu.VRAMMap_ABGExtPal, &G::MakeVRAMFlat_ABGExtPalCoherent);
    case 5: return run(gpu.VRAMDirty_AOBJExtPal, &gpu.VRAMMap_AOBJExtPal, &G::MakeVRAMFlat_AOBJExtPalCoherent);
    case 6: return run(gpu.VRAMDirty_BBGExtPal, gpu.VRAMMap_BBGExtPal, &G::MakeVRAMFlat_BBGExtPalCoherent);
    case 7: return run(gpu.VRAMDirty_BOBJExtPal, &gpu.VRAMMap_BOBJExtPal, &G::MakeVRAMFlat_BOBJExtPalCoherent);
    case 8: return run(gpu.VRAMDirty_Texture, gpu.VRAMMap_Texture, &G::MakeVRAMFlat_TextureCoherent);
    default: return run(gpu.VRAMDirty_TexPal, gpu.VRAMMap_TexPal, &G::MakeVRAMFlat_TexPalCoherent);
    }
}

void Maps(const NDS& nds, u32 out[kMaps])
{
    const auto& gpu = nds.GPU;
    u32* at = out;
    auto put = [&](const u32* from, int n) { memcpy(at, from, n * 4); at += n; };
    put(&gpu.VRAMMap_LCDC, 1);
    put(gpu.VRAMMap_ABG, 32);
    put(gpu.VRAMMap_AOBJ, 16);
    put(gpu.VRAMMap_BBG, 8);
    put(gpu.VRAMMap_BOBJ, 8);
    put(gpu.VRAMMap_ABGExtPal, 4);
    put(&gpu.VRAMMap_AOBJExtPal, 1);
    put(gpu.VRAMMap_BBGExtPal, 4);
    put(&gpu.VRAMMap_BOBJExtPal, 1);
    put(gpu.VRAMMap_Texture, 4);
    put(gpu.VRAMMap_TexPal, 8);
    put(gpu.VRAMMap_ARM7, 2);
}

u8* Bank(NDS& nds, int bank, u32& size)
{
    size = nds.GPU.VRAMMask[bank] + 1;
    return nds.GPU.VRAM[bank];
}

void CaptureLine(NDS& nds, u32 cnt, u32 dispcnt, u32 vcount, const u32* line, u32* line3d,
                 const u16* fifo)
{
    auto& gpu = nds.GPU;
    auto& renderer = static_cast<SoftRenderer&>(gpu.GetRenderer());
    gpu.CaptureCnt = cnt;
    gpu.GPU2D_A.DispCnt = dispcnt;
    gpu.VCount = vcount;
    memcpy((renderer.*Access(peek::Output2D{}))[0], line, 256 * 4);
    renderer.*Access(peek::Output3D{}) = line3d;
    memcpy(gpu.DispFIFOBuffer, fifo, 256 * 2);
    (renderer.*Access(peek::DoCapture{}))(vcount);
}

Writer::Writer(const std::string& path, NDS& nds) : Nds(nds), File(fopen(path.c_str(), "wb"))
{
    Put("VRVV", 4);
    Put<u32>(kVersion);
}

Writer::~Writer()
{
    Flush();
    if (File) fclose(File);
}

void Writer::Flush()
{
    if (File && fwrite(Buffer.data(), 1, Buffer.size(), File) != Buffer.size())
        Failed = true;
    Buffer.clear();
}

void Writer::Scene(const std::string& name)
{
    Flush();
    Put<u8>('N');
    Put<u8>(name.size());
    Put(name.data(), name.size());
}

void Writer::Reset()
{
    Put<u8>('Z');
    LastMaps.fill(0);
}

void Writer::Initial()
{
    Put<u8>('I');
    for (int b = 0; b < kBanks; b++)
    {
        u32 size;
        const u8* bank = Bank(Nds, b, size);
        Put(bank, size);
    }
    Put(Nds.GPU.Palette, kPaletteBytes);
    Put(Nds.GPU.OAM, kOamBytes);
    Put(Nds.GPU.VRAMCNT, 9);
    Put<u8>(Nds.GPU.VRAMSTAT);
    u32 maps[kMaps];
    Maps(Nds, maps);
    for (int i = 0; i < kMaps; i++)
    {
        Put<u16>(maps[i]);
        LastMaps[i] = maps[i];
    }
    for (int b = 0; b < kBanks; b++)
        Put(Nds.GPU.VRAMDirty[b].Data, 32);
    Put<u16>(Nds.PowerControl9);
}

void Writer::Cnt(int bank, u8 value)
{
    Put<u8>('C');
    Put<u8>(bank);
    Put<u8>(value);
}

void Writer::Power()
{
    Put<u8>('P');
    Put<u16>(Nds.PowerControl9);
}

void Writer::Access(bool write, int cpu, int size, u32 address, u32 value)
{
    Put<u8>(write ? 'W' : 'R');
    Put<u8>(cpu);
    Put<u8>(size);
    Put<u32>(address);
    Put<u32>(value);
    if (Buffer.size() > (1u << 20)) Flush();
}

void Writer::View(int region, int changed)
{
    u32 size;
    const u8* view = vramvec::View(Nds, region, size);
    Put<u8>('F');
    Put<u8>(region);
    Put<u8>(changed);
    Put<u64>(Hash(view, size));
}

void Writer::Capture(u32 cnt, u32 dispcnt, u16 vcount, const u32* line, const u32* line3d, const u16* fifo)
{
    Put<u8>('X');
    Put<u32>(cnt);
    Put<u32>(dispcnt);
    Put<u16>(vcount);
    Put(line, 256 * 4);
    Put(line3d, 256 * 4);
    Put(fifo, 256 * 2);
}

void Writer::Stored(u32 offset, const u8* bytes, u16 length)
{
    Put<u8>('S');
    Put<u32>(offset);
    Put<u16>(length);
    Put(bytes, length);
}

void Writer::Mark(u16 block)
{
    Put<u8>('M');
    Put<u16>(block);
}

void Writer::State()
{
    Put<u8>('K');
    Put<u8>(Nds.GPU.VRAMSTAT);
    Put(Nds.GPU.VRAMCNT, 9);

    u8 n = 0;
    const size_t count_at = Buffer.size();
    Put<u8>(0);
    for (int w = 0; w < kDirtyWords; w++)
    {
        const u64 bits = Nds.GPU.VRAMDirty[w / 4].Data[w % 4];
        if (!bits) continue;
        Put<u8>(w);
        Put<u64>(bits);
        n++;
    }
    Buffer[count_at] = n;

    u32 maps[kMaps];
    Maps(Nds, maps);
    n = 0;
    const size_t maps_at = Buffer.size();
    Put<u8>(0);
    for (int i = 0; i < kMaps; i++)
    {
        if (maps[i] == LastMaps[i]) continue;
        LastMaps[i] = maps[i];
        Put<u8>(i);
        Put<u16>(maps[i]);
        n++;
    }
    Buffer[maps_at] = n;
}

void Writer::Memory()
{
    Put<u8>('A');
    std::vector<u8> all;
    for (int b = 0; b < kBanks; b++)
    {
        u32 size;
        const u8* bank = Bank(Nds, b, size);
        all.insert(all.end(), bank, bank + size);
    }
    all.insert(all.end(), Nds.GPU.Palette, Nds.GPU.Palette + kPaletteBytes);
    all.insert(all.end(), Nds.GPU.OAM, Nds.GPU.OAM + kOamBytes);
    Put<u64>(Hash(all.data(), all.size()));
    for (int r = 0; r < kRegions; r++)
    {
        u32 size;
        const u8* view = vramvec::View(Nds, r, size);
        Put<u64>(Hash(view, size));
    }
}

void Writer::Save()
{
    Put<u8>('V');
}

void Writer::Load()
{
    Put<u8>('L');
}

}
