// SPDX-License-Identifier: GPL-3.0-or-later
// The reference's Wi-Fi unit under a scripted host, and the vector file it
// writes. Each operation a case makes is written with what the reference did.
#pragma once

#include <array>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "NDS.h"

namespace wifivec
{

using melonDS::s32;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::u8;
using Bytes = std::vector<u8>;

// The record kinds of a vector file. check/vectors.blood reads them.
enum Kind : u8
{
    K_Case = 1,   // data = name, aux = consoles
    K_Reset,      // data = the first bytes of the firmware image
    K_PowCnt,     // a = POWCNT2
    K_Read,       // a = address, aux = width, b = value, ts = tick in a pair
    K_Write,      // a = address, aux = width, b = value, ts = tick in a pair
    K_Tick,       // a = events fired, b = sum of the delays they scheduled
    K_Ask,        // a = what the next tick takes from the host, a set of Ask; b = tick in a pair
    K_Frame,      // ts, data
    K_Reply,      // a = client, ts, data
    K_HostGone,
    K_Lan,        // data
    K_Check,      // data = changes to the savestate section: {u32 at, u16 len, bytes}
    K_Irq,        // b = tick in a pair
    K_Schedule,   // aux = periodic, a = delay
    K_Cancel,
    K_Send,       // aux = Send, a = client, b = tick in a pair, ts, data
    K_Load,       // data = the savestate section to load
    K_PairRun,    // a = ticks each console runs
};

enum Send : u16 { S_Begin, S_End, S_Packet, S_Cmd, S_Reply, S_Ack, S_Lan };

enum Ask : u32 { Ask_Nothing, Ask_Frame, Ask_Replies };

constexpr u32 kWifiBase = 0x04800000;
constexpr u32 kPowCnt2 = 0x04000304;
constexpr size_t kFirmwareBytes = 512;

class Writer
{
public:
    bool Open(const std::string& path);
    bool Close();
    void Record(Kind kind, int side, u16 aux, u32 a, u32 b, u64 ts, const u8* data = nullptr, size_t len = 0);
    u64 records = 0;

private:
    FILE* file = nullptr;
    bool failed = false;
};

// The console, with the parts of NDS a test needs to reach.
class WifiNDS : public melonDS::NDS
{
public:
    WifiNDS(melonDS::NDSArgs&& args, void* userdata) : NDS(std::move(args), userdata) {}
    bool Scheduled() const { return SchedListMask & (1u << melonDS::Event_Wifi); }
    void Fire()
    {
        SchedListMask &= ~(1u << melonDS::Event_Wifi);
        melonDS::SchedEvent& e = SchedList[melonDS::Event_Wifi];
        e.Funcs[e.FuncID](e.That, e.Param);
    }
    u16 PowCnt2() const { return PowerControl7; }
    void SetPowCnt2(u16 value) { PowerControl7 = value; }
    void Resume() { ScheduleEvent(melonDS::Event_Wifi, false, 33, 0, 0); }
};

struct Frame { u64 ts; Bytes data; };
struct Reply { u16 client; u64 ts; Bytes data; };
struct Effect { Kind kind; u16 aux; u32 a; u64 ts; Bytes data; };

// One console and the host side of its transport.
struct Console
{
    std::unique_ptr<WifiNDS> nds;
    int side = 0;
    std::deque<Frame> frames;
    std::deque<Reply> replies;
    std::deque<Bytes> lan;
    bool hostGone = false;
    std::vector<Effect> effects;    // of the operation running
    u32 taken = 0;                  // Ask bits: what the tick being run takes from the host
    Bytes image;                    // the savestate section at the last check
    u32 ticks = 0;
    Console* peer = nullptr;        // two-console runs
    std::function<void()> waitPeer; // lets the peer run while this console waits
};

struct FirmwareSetup
{
    bool generated = false;  // the image as melonDS generates it; the rest is unused
    u8 consoleType = 0xFF;   // DS
    u8 rfChipType = 2;
    u32 seed = 1;            // of the RF tables
};

// A case's view of the consoles. Operations go to the console `side`.
class Rig
{
public:
    Rig(Writer& writer) : w(writer) {}
    ~Rig();

    void Begin(const std::string& name, int sides = 1, FirmwareSetup fw = {});
    void End();

    void PowCnt(u16 value);
    u32 Read(u32 addr, int width);
    void Write(u32 addr, u32 value, int width);
    u16 R(u32 reg) { return (u16)Read(kWifiBase + reg, 16); }
    void W(u32 reg, u16 value) { Write(kWifiBase + reg, value, 16); }

    // Fires the Wi-Fi event n times. Stops early when nothing is scheduled.
    void Tick(u32 n = 1);
    // Fires until `done` or `limit` events. Returns false at the limit.
    bool TickUntil(const std::function<bool()>& done, u32 limit);

    void SendFrame(const Bytes& data, u64 ts);
    void SendReply(u16 client, const Bytes& data, u64 ts);
    void SendHostGone();
    void SendLan(const Bytes& data);
    void Check();

    // A savestate of this console into a new one with the same firmware.
    Bytes Save();
    void Load(const Bytes& section);

    // State of the reference, for a case to steer by. None of these touch it.
    u16 Io(u32 reg);
    u8 Ram(u32 at);
    u32 Field(size_t offset, int bytes);
    u64 UsTimestamp();

    // Two consoles.
    void StartPair(u32 ticks);
    void RunPair(const std::function<void(int, u32)>& script);

    // Puts the event back after a load of a unit that was running.
    void Schedule();

    // Counts the instructions of each case of a vector file (bench.cpp).
    void Bench(const std::string& path);

    int side = 0;
    u64 seen[3] = {};   // schedules, cancels and interrupts of the reference
    Writer& w;
    Console c[2];
    FirmwareSetup firmware;
    bool pair = false;

private:
    Console& Cur() { return c[side]; }
    void Start(Console& console, const FirmwareSetup& fw);
    void Run(Console& console, const std::function<void()>& op);
    void Emit(Console& console, u32 tick);
    void CheckConsole(Console& console);
    void Tally();
    void TickOne(Console& console);
    void Deliver(Console& from, const Effect& e);
    void StepSide(int s);

    u32 runCount = 0;
    u64 runDelays = 0;
    void FlushRun(Console& console);
    u32 opsSinceCheck = 0;
    u32 pairTicks = 0;
    bool blocked[2] = {false, false};
};

// Offsets in the savestate section, in the order of Wifi::DoSavestate.
namespace at
{
constexpr size_t Ram = 0;
constexpr size_t Io = Ram + 0x2000;
constexpr size_t Enabled = Io + 0x1000;
constexpr size_t PowerOn = Enabled + 4;
constexpr size_t Random = PowerOn + 4;
constexpr size_t TimerError = Random + 2;
constexpr size_t BBRegs = TimerError + 4;
constexpr size_t BBRegsRO = BBRegs + 0x100;
constexpr size_t RFVersion = BBRegsRO + 0x100;
constexpr size_t RFRegs = RFVersion + 1;
constexpr size_t CurChannel = RFRegs + 0x100;
constexpr size_t USCounter = CurChannel + 4;
constexpr size_t USCompare = USCounter + 8;
constexpr size_t BlockBeaconIRQ14 = USCompare + 8;
constexpr size_t CmdCounter = BlockBeaconIRQ14 + 4;
constexpr size_t USTimestamp = CmdCounter + 4;
constexpr size_t TXSlots = USTimestamp + 8;
constexpr size_t SlotBytes = 4 + 2 + 2 + 1 + 1 + 4 + 4;
constexpr size_t TXBuffer = TXSlots + 6 * SlotBytes;
constexpr size_t RXBuffer = TXBuffer + 0x2000;
constexpr size_t RXBufferPtr = RXBuffer + 2048;
constexpr size_t RXTime = RXBufferPtr + 4;
constexpr size_t RXHalfwordTimeMask = RXTime + 4;
constexpr size_t ComStatus = RXHalfwordTimeMask + 4;
constexpr size_t TXCurSlot = ComStatus + 4;
constexpr size_t RXCounter = TXCurSlot + 4;
constexpr size_t MPReplyTimer = RXCounter + 4;
constexpr size_t MPClientMask = MPReplyTimer + 4;
constexpr size_t MPClientFail = MPClientMask + 2;
constexpr size_t MPClientReplies = MPClientFail + 2;
constexpr size_t MPLastSeqno = MPClientReplies + 15 * 1024;
constexpr size_t USUntilPowerOn = MPLastSeqno + 2;
constexpr size_t IsMP = USUntilPowerOn + 4;
constexpr size_t IsMPClient = IsMP + 4;
constexpr size_t NextSync = IsMPClient + 4;
constexpr size_t RXTimestamp = NextSync + 8;
constexpr size_t Length = RXTimestamp + 8;
}

// cases.cpp, pair.cpp
void ConstructedCases(Rig& rig, u32 seed, const std::string& only);
void PairCases(Rig& rig, u32 seed, const std::string& only);
void BenchCases(Rig& rig);

// replay.cpp: a recorded stream and the savestate it starts from, as one case.
bool ReplayStream(Rig& rig, const std::string& name, const std::string& stream, const std::string& state,
                  std::string& error);

}
