// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream.h"

#include <cstdlib>
#include <cstring>

namespace r2dvec
{

u64 Fnv1a(const u8* data, size_t size)
{
    u64 h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < size; i++)
        h = (h ^ data[i]) * 0x100000001B3ull;
    return h;
}

Writer::Writer(const std::string& path) : File(fopen(path.c_str(), "wb"))
{
    if (!File) return;
    Blob head;
    head.Put("R2DV", 4);
    head.Put<u32>(kVersion);
    Emit(head);
    for (int r = 0; r < kRegions; r++)
        Shadow[r].assign(kRegionSize[r], 0);
}

Writer::~Writer()
{
    if (File) fclose(File);
}

void Writer::Emit(const Blob& records)
{
    if (!File) return;
    if (fwrite(records.bytes.data(), 1, records.bytes.size(), File) != records.bytes.size())
        Failed = true;
}

void Writer::Scene(const std::string& name)
{
    for (auto& s : Shadow)
        memset(s.data(), 0, s.size());
    Blob b;
    b.Put<u8>('N');
    b.Put<u8>(name.size());
    b.Put(name.data(), name.size());
    Emit(b);
}

void Writer::Frame()
{
    Blob b;
    b.Put<u8>('F');
    Emit(b);
}

void Writer::Diff(Region region, const u8* now, Blob& out, char tag)
{
    std::vector<u8>& shadow = Shadow[region];
    const u32 size = kRegionSize[region];
    for (u32 offset = 0; offset < size; offset += 512)
    {
        u32 n = size - offset < 512 ? size - offset : 512;
        if (!memcmp(&shadow[offset], now + offset, n)) continue;
        memcpy(&shadow[offset], now + offset, n);
        out.Put<u8>(tag);
        out.Put<u8>(region);
        out.Put<u32>(offset);
        out.Put<u32>(n);
        out.Put(now + offset, n);
    }
}

bool Reader::Open(const std::string& path, std::string& err)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open " + path; return false; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    Data.resize(len < 0 ? 0 : len);
    bool ok = len >= 8 && fread(Data.data(), 1, len, f) == (size_t)len;
    fclose(f);
    if (!ok || memcmp(Data.data(), "R2DV", 4) != 0)
    {
        err = path + " is not a vector file";
        return false;
    }
    Pos = 4;
    if (Get<u32>() != kVersion)
    {
        err = path + " has another format version; record it again";
        return false;
    }
    return true;
}

const u8* Reader::Skip(size_t n)
{
    if (Data.size() - Pos < n)
    {
        fprintf(stderr, "r2dvec: vector file ends inside a record at byte %zu\n", Pos);
        exit(1);
    }
    const u8* p = Data.data() + Pos;
    Pos += n;
    return p;
}

u32 Reader::Peek32() const
{
    u32 v = 0;
    if (Data.size() - Pos >= 4) memcpy(&v, Data.data() + Pos, 4);
    return v;
}

void Reader::Copy(void* dst, size_t n)
{
    memcpy(dst, Skip(n), n);
}

}
