// SPDX-License-Identifier: GPL-3.0-or-later
// Vector file: what each 2D renderer call reads and what it must produce.
//
// Little-endian. "R2DV", u32 version, then records until end of file. Each
// record is a tag byte and a body:
//   N  u8 length, name     scene start; every memory region becomes zero
//   F                      frame start
//   M  u8 region, u32 offset, u32 length, bytes      memory as it now reads
//   E  (as M)              memory the output line before must have written
//   Z  state                                          an engine after a reset
//   W  u8 op, u32 addr, u32 value, state, state after       register step
//   R  u8 width, u32 addr, u32 value read, state
//   L  u16 vcount, state, sprites -> state, u32[256], sprites       draw line
//   S  u16 line, state, sprites -> sprites                       draw sprites
//   O  output line -> screen rows and capture, see Recorder::DrawScanline
//   H  u64 FNV-1a of the LCDC banks
// "state" is one engine's GPU2D fields (PutState), "sprites" its OBJ line
// buffers (PutSprites).
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "types.h"

namespace r2dvec
{
using melonDS::s16;
using melonDS::s32;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

constexpr u32 kVersion = 2;

enum Region : u8
{
    BgA, ObjA, BgExtPalA, ObjExtPalA,
    BgB, ObjB, BgExtPalB, ObjExtPalB,
    Palette, Oam, Line3d, Fifo, Lcdc,
    kRegions
};

constexpr u32 kRegionSize[kRegions] =
{
    512*1024, 256*1024, 32*1024, 8*1024,
    128*1024, 128*1024, 32*1024, 8*1024,
    2*1024, 2*1024, 256*4, 256*2, 512*1024,
};

enum StepOp : u8 { Write8, Write16, Write32, Windows, PreDraw, PostDraw };

u64 Fnv1a(const u8* data, size_t size);

struct Blob
{
    std::vector<u8> bytes;

    template <typename T> void Put(T v)
    {
        const u8* p = reinterpret_cast<const u8*>(&v);
        bytes.insert(bytes.end(), p, p + sizeof(T));
    }
    void Put(const void* p, size_t n)
    {
        const u8* b = static_cast<const u8*>(p);
        bytes.insert(bytes.end(), b, b + n);
    }
    void Append(const Blob& other) { Put(other.bytes.data(), other.bytes.size()); }
};

class Writer
{
public:
    explicit Writer(const std::string& path);
    ~Writer();
    bool Ok() const { return File && !Failed; }

    void Scene(const std::string& name);
    void Frame();
    // Appends a record to `out` for every 512-byte block of `now` that differs
    // from what the file already holds for this region: M for memory a call
    // reads, E for memory it must have written.
    void Diff(Region region, const u8* now, Blob& out, char tag = 'M');
    void Emit(const Blob& records);

private:
    FILE* File;
    bool Failed = false;
    std::array<std::vector<u8>, kRegions> Shadow;
};

class Reader
{
public:
    // Loads the whole file. An error message is returned through `err`.
    bool Open(const std::string& path, std::string& err);
    bool AtEnd() const { return Pos == Data.size(); }

    template <typename T> T Get()
    {
        T v;
        Copy(&v, sizeof(T));
        return v;
    }
    void Copy(void* dst, size_t n);
    const u8* Skip(size_t n);
    // The next word, without consuming it.
    u32 Peek32() const;
    size_t Offset() const { return Pos; }
    void Rewind() { Pos = 8; }

private:
    std::vector<u8> Data;
    size_t Pos = 0;
};
}
