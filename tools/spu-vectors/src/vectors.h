// SPDX-License-Identifier: GPL-3.0-or-later
// The vector file: what the sound unit of the reference core was asked and what
// it answered. README.md describes the format.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "stream.h"

namespace spuvec
{
using melonDS::s16;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

// The sound unit's section of a savestate, without its header.
std::vector<u8> SoundState(melonDS::NDS& nds);
void LoadSoundState(melonDS::NDS& nds, const std::vector<u8>& body);

class Writer
{
public:
    bool Open(const std::string& path);
    void Case(const std::string& name) { Chunk("CASE", name.data(), name.size()); }
    void State(melonDS::NDS& nds);
    void Records(std::vector<refcore::StreamRec>& records);   // empties them
    void Audio(const std::vector<s16>& stereo) { Chunk("AUDI", stereo.data(), stereo.size() * sizeof(s16)); }
    // A call the stream does not record: the console's reset, and the bias that
    // direct boot sets.
    void Reset() { Chunk("RSET", nullptr, 0); }
    void Bias(u16 bias) { Chunk("BIAS", &bias, sizeof(bias)); }
    bool Close();

private:
    void Chunk(const char* tag, const void* data, size_t length);
    FILE* File = nullptr;
    bool Failed = false;
};

// Collects the records of the boundary stream that are calls into or by the
// sound unit, and the frame ends.
class Recorder
{
public:
    void Attach(refcore::StreamNDS& nds);
    void Detach();
    void EndFrame(u64 frame);
    std::vector<refcore::StreamRec> kept;
};

int CmdRecord(int argc, char** argv);
int CmdCases(int argc, char** argv);
int CmdBench(int argc, char** argv);
}
