// SPDX-License-Identifier: GPL-3.0-or-later
// One headless console: boot, state load and save, scripted input, one frame.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "NDS.h"
#include "types.h"

namespace lk
{
using melonDS::s16;
using melonDS::s64;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

struct Config
{
    std::string rom, save, state, input, nickname;
    std::string rtc = "2000-01-01 00:00:00";
    int firmwareId = 0;      // picks the MAC address, as melonDS does for its instances
};

// From frame `frame` (0 = the first frame after boot) until the next entry.
struct InputEntry
{
    u64 frame;
    u32 keys;   // melonDS key mask, active low, 0xFFF = nothing pressed
    bool touch;
    u16 x, y;
};

bool ReadWholeFile(const std::string& path, std::vector<u8>& out);
bool WriteWholeFile(const std::string& path, const void* data, size_t n);
bool Gunzip(std::vector<u8>& data, std::string& err);
bool ParseInput(const std::string& path, std::vector<InputEntry>& out, std::string& err);

struct Console
{
    int Id = 0;
    std::unique_ptr<melonDS::NDS> Nds;
    u64 Frame = 0;              // frames completed since boot
    u64 ClockBase = 0;          // link clock = system cycles - ClockBase
    bool CartSaveWritten = false;
    std::vector<s16> Audio;     // resampled stereo output of the last frame
    std::vector<InputEntry> Input;

    bool Setup(const Config& cfg, const std::vector<u8>& rom, std::string& err);
    void RunFrame();
    u64 Clock() const;

    // The core savestate plus what it leaves out: the divider and square-root
    // registers, the key register and the emulated access point.
    bool SaveState(std::vector<u8>& out);
    bool LoadState(const u8* data, size_t len, std::string& err);
    bool LoadCoreState(std::vector<u8>& data, std::string& err);
};

// The emulated clock of the console whose thread is asking.
u64 ThreadClock();
void SetThreadConsole(Console* c);

extern bool VerboseLog;
extern bool StopRequested;
}
