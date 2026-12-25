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
    // run (record) and replay
    std::string oracle;            // oracle log
    std::string oracleStart;       // savestate written where the log starts
    u64 oracleFrom = 0;            // first logged frame
    bool oracleNoCheck = false;    // replay without comparing against the log
    // run (record) and join
    std::string stream;            // boundary stream
    std::string streamStart;       // savestate written where the stream starts
    u64 streamFrom = 0;            // first recorded frame
    bool pictures = true;          // record the picture records
    std::string device;            // join: timers, dma or sound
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
// Instructions each CPU has executed since the start of the run.
u64 InsnIndex(int cpu);
void SetInsnIndex(u64 arm9, u64 arm7);

// The `cpu` columns and the five CPU-side memory columns of a `run` record.
void PrintCpuColumns(FILE* out, melonDS::NDS& nds);
void PrintRamColumns(FILE* out, melonDS::NDS& nds);

// Opens opts.out for writing, or stdout.
FILE* OpenOutput(const std::string& path);
std::string HexHash(u64 h);
}
