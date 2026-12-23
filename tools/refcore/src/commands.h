// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "machine.h"

namespace refcore
{
struct Options
{
    Config cfg;
    u64 frames = 60;
    u64 warmup = 0;
    u64 at = 0;                    // dumpstate frame
    std::string out;               // empty = stdout
    std::string dir;               // dumpstate directory
    std::string hash = "all";
    bool finalStateHash = false;
    std::string finalState;         // file for the savestate after the last frame
    // trace
    u64 from = 0, to = 0;
    bool unitCycles = false;
    bool unitFrames = false;
    int cpuMask = 3;               // bit 0 ARM9, bit 1 ARM7
    bool traceText = false;
    std::string events;
    // profile
    u64 samplePeriod = 1000003;    // CPU cycles between samples
};

int CmdRun(const Options&);
int CmdBench(const Options&);
int CmdProfile(const Options&);
int CmdMemory(const Options&);
int CmdDumpState(const Options&);
int CmdTrace(const Options&);

// Raw mixer samples of the current frame (hooks build only, else always empty).
extern std::vector<s16> RawAudio;
void EnableRawAudio();

// Per-frame event and instruction-stream hashes (hooks build only).
struct FrameHashes
{
    u64 events = 0, eventHash = 0;
    u64 insns[2] {}, insnHash[2] {};   // 0 = ARM9, 1 = ARM7
};
void EnableFrameHashes(melonDS::NDS& nds, bool events, bool insns);
void ResetFrameHashes();
FrameHashes TakeFrameHashes();

// Opens opts.out for writing, or stdout.
FILE* OpenOutput(const std::string& path);
std::string HexHash(u64 h);
}
