// SPDX-License-Identifier: GPL-3.0-or-later
// The vector file: a stream of 32-bit words, and the engine state as words. README.md
// gives the layout. check/vectors.blood reads it.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "GPU3D.h"
#include "NDS.h"

namespace g3dvec
{
using melonDS::s16;
using melonDS::s32;
using melonDS::s64;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

constexpr u32 kMagic[2] = {0x56443347, 0x00314345}; // "G3DVEC1"

enum Record : u32
{
    kSnapshot = 1,   // count, state words
    kCommand = 2,    // command, param, expected
    kPoke = 3,       // field, value
    kFinishWork = 4, // cycles, expected
    kVBlank = 5,     // rendering, expected, lists
    kClipRead = 6,   // expected
    kPowerOn = 7,    // the snapshot that follows is of a console just switched on
    kReset = 8,      // expected, state hash
};

// State that code outside the commands writes between them.
enum Field : u32
{
    kCycleCount,
    kGXStat,
    kDispCnt,
    kZeroDotWLimit,
    kProjStackPointer,
    kTexStackPointer,
    kNumPushPop,
    kNumTest,
    kRenderCount,
    kFields,
};

constexpr u32 kCounterWords = 12;
constexpr u32 kExpectedWords = kCounterWords + 5;
constexpr u32 kVertexWords = 17;
constexpr u32 kPolygonWords = 48;
u32 Hash(const u32* words, size_t count);
u32 ReadField(melonDS::GPU3D& gpu, Field field);
void WriteField(melonDS::GPU3D& gpu, Field field, u32 value);

void SaveState(melonDS::GPU3D& gpu, std::vector<u32>& out);
void LoadState(melonDS::GPU3D& gpu, const u32* words);

void SaveVertex(const melonDS::Vertex& v, std::vector<u32>& out);
void SavePolygon(melonDS::GPU3D& gpu, const melonDS::Polygon& p, std::vector<u32>& out);
u32 PolygonIndex(melonDS::GPU3D& gpu, const melonDS::Polygon* p);

// The counters and the five hashes that follow every record that runs the engine.
// `vertices` and `polygons` are the counts before it ran.
void SaveExpected(melonDS::GPU3D& gpu, u32 vertices, u32 polygons, std::vector<u32>& out);

bool WriteWords(const std::string& path, const std::vector<u32>& words);
bool ReadWords(const std::string& path, std::vector<u32>& words);
}
