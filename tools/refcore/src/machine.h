// SPDX-License-Identifier: GPL-3.0-or-later
// One headless console: boot, state load, scripted input, one frame at a time.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "NDS.h"
#include "types.h"

namespace melonDS { struct NDSArgs; }

namespace refcore
{
using melonDS::s16;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

struct Config
{
    std::string rom, save, state, input;
    std::string rtc = "2000-01-01 00:00:00";
    double audioRate = 48000.0;
    bool threaded3d = false;
    bool audio10bit = false;
    bool verbose = false;
    // Builds the console; null for a plain melonDS::NDS.
    std::unique_ptr<melonDS::NDS> (*makeConsole)(melonDS::NDSArgs&&) = nullptr;
};

// From frame `frame` (0 = first frame run by the harness) until the next entry.
struct InputEntry
{
    u64 frame;
    u32 keys;   // melonDS key mask, active low, 0xFFF = nothing pressed
    bool touch;
    u16 x, y;
};

double NowMs();
bool ReadWholeFile(const std::string& path, std::vector<u8>& out);
bool ParseInput(const std::string& path, std::vector<InputEntry>& out, std::string& err);

class Machine
{
public:
    bool Setup(const Config& cfg, std::string& err);
    // Applies the input for the current frame and runs it. Returns RunFrame's line count.
    u32 RunFrame();

    melonDS::NDS& Nds() { return *Console; }
    u64 SysTimestamp() const;

    u64 Frame = 0;                // frames run so far
    std::vector<s16> Audio;       // resampled stereo output of the last frame
    double StateReadMs = 0;       // file read and decompression
    double StateLoadMs = 0;       // deserialisation into the console
    std::vector<u8> FirmwareImage; // generated firmware as handed to the console
    std::string FirmwareSha256;
    std::string UnsavedAtStart;   // NdsPeek::Unsaved() before the first frame

private:
    bool LoadState(const std::string& path, std::string& err);

    std::unique_ptr<melonDS::NDS> Console;
    std::vector<InputEntry> Input;
    size_t InputPos = 0;
    u32 Keys = 0xFFF;
    bool Touch = false;
    u16 TouchX = 0, TouchY = 0;
};

// Platform state shared with platform.cpp.
extern bool VerboseLog;
extern melonDS::NDS* ClockSource;
extern bool StopRequested;
extern bool CartSaveRestored; // set when the core hands back cart save memory
}
