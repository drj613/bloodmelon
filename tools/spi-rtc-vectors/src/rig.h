// SPDX-License-Identifier: GPL-3.0-or-later
// A reference console driven through the SPI and clock registers. Each call is
// written to the vector file with what the console showed afterwards, and the
// paths it took are counted.
#pragma once

#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "NDS.h"

namespace spirtc
{
using melonDS::s32;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;

// Offsets in the state block: the SPIG, SPPW, SPFW, SPTS, MIC. and RTC.
// savestate section bodies, one after another.
enum : u32
{
    OffCnt = 0,
    OffPwHold = 2, OffPwPos = 6, OffPwIndex = 10, OffPwData = 11, OffPwRegs = 12,
    OffFwHold = 28, OffFwCmd = 32, OffFwPos = 33, OffFwData = 37, OffFwStatus = 38, OffFwAddr = 39,
    OffTsPos = 43, OffTsControl = 47, OffTsData = 48, OffTsResult = 49,
    OffMicOpen = 51, OffMicCycles = 52, OffMicSample = 56, OffMicStop = 58, OffMicCount = 59,
    OffRtcIO = 71, OffRtcInput = 73, OffRtcInputBit = 74, OffRtcInputPos = 78, OffRtcOutput = 82,
    OffRtcOutputBit = 90, OffRtcOutputPos = 94, OffRtcCmd = 98,
    OffStatus1 = 99, OffStatus2 = 100, OffDate = 101, OffAlarm1 = 108, OffAlarm2 = 111,
    OffAdjust = 114, OffFree = 115, OffIrqFlag = 116,
    OffMinutes = 119, OffTimerError = 131, OffClockCount = 135,
    StateBytes = 139
};

struct Settings
{
    std::u16string nickname;    // empty: keep
    u8 language = 7;            // 7: keep
    u8 colour = 0xFF;           // 0xFF: keep
    u8 birthMonth = 0;          // 0: keep
    u8 birthDay = 0;            // 0: keep
    std::u16string message;     // empty: keep
    u8 mac[6] = {};             // all 0: keep
};

class Rig
{
public:
    explicit Rig(const std::string& path);
    ~Rig();

    // A fresh console. `image` replaces the generated firmware, `settings` are
    // applied to it as the frontend does, then the console resets.
    void Case(const std::string& name, const std::vector<u8>* image = nullptr, const Settings* settings = nullptr);
    // An image the core has to refuse.
    void Refused(const std::vector<u8>& image, const std::string& why);

    void Reset();
    void Write(u32 width, u32 addr, u32 val);
    u32 Read(u32 width, u32 addr);
    void Done();                      // the SPI transfer event, if one is pending
    void Touch(u16 x, u16 y);
    void Release();
    void Battery(bool okay);
    void Tick(u32 n);                 // n clock events
    void SetDateTime(s32 y, s32 mo, s32 d, s32 h, s32 mi, s32 s);
    void Mic(u32 cycles);
    void DirectBoot();
    void Image();                     // the whole firmware image
    std::vector<u8> State() const { return Blob; }
    void Load(const std::vector<u8>& state);

    // SPI
    void Cnt(u16 val) { Write(16, 0x040001C0, val); }
    void Send(u8 val) { Write(16, 0x040001C2, val); Done(); }
    u8 Data() { return Read(16, 0x040001C2); }
    bool Pending() const;
    // A transfer of `val` to device `dev`; the chip stays selected when `hold`.
    void Byte(u32 dev, u8 val, bool hold, u32 baud = 0);

    // Clock pins. Read and write one byte at a time, lowest bit first.
    void Select();
    void Deselect();
    void Out(u8 val);
    u8 In();

    u32 Peek32(u32 off) const;

    void Count(const std::string& name) { Counts[name]++; }
    void Want(const std::string& name) { Counts.emplace(name, 0); }
    std::map<std::string, u64> Counts;
    u64 Ops = 0;
    u32 Cases = 0;

    melonDS::NDS& Console() { return *Nds; }

private:
    void Record(u8 tag, const std::vector<u8>& payload);
    void Op(u8 op, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 result);
    void Snapshot();
    void DiffImage();
    void Before(u32 width, u32 addr, u32 val);
    void BeforeData(u8 val);
    void AfterTicks(const std::vector<u8>& before);

    FILE* File = nullptr;
    std::unique_ptr<melonDS::NDS> Nds;
    std::vector<u8> Blob, Written;
    std::vector<u8> Shadow;          // the firmware image as last written out
    u32 SpiIrqs = 0, RtcIrqs = 0, RtcIrqHash = 0, PowerOffs = 0, Tickno = 0;
};

void RunCases(Rig& rig, u64 seed, u32 sessions);

// bench.cpp. 0 on success.
int Bench(const char* statePath, const char* streamPath);
}
