// SPDX-License-Identifier: GPL-3.0-or-later
// The local wireless transport between two consoles, and the scheduler that
// gives it one fixed order.
//
// Every console runs on its own thread and only the holder of one baton runs.
// A wireless call completes only when its caller has the smallest clock among
// the consoles that are not blocked; equal clocks go to the lower number. The
// queue rules are those of melonDS's LocalMP. Its two host-time timeouts are
// replaced by rules in emulated time.
#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "types.h"

namespace melonDS { class LocalMP; }

namespace lk
{
using melonDS::u8;
using melonDS::u16;
using melonDS::u32;
using melonDS::u64;
using melonDS::s64;

constexpr int kMaxConsoles = 2;

struct Console;

enum class Call : u8
{
    Begin, End, SendPacket, SendCmd, SendReply, SendAck, RecvPacket, RecvHostPacket, RecvReplies
};
const char* CallName(Call c);

// What a frame on the air is, from its header and addresses.
const char* FrameKind(const u8* data, int len);

struct Msg
{
    u64 seq = 0;          // global send number
    u8 sender = 0;
    u8 type = 0;          // 0 packet, 1 command, 2 reply, 3 ack
    u16 aid = 0;
    u64 ts = 0;           // the sender's microsecond timestamp
    std::vector<u8> data; // 12-byte header and 802.11 frame; may be empty
};

// One completed call, kept so that a console can be replayed up to the point
// where a pair state was taken.
struct Rec
{
    Call call = Call::Begin;
    s64 ret = 0;
    u64 ts = 0;
    u64 sentHash = 0;
    std::vector<u8> data;
};

struct Params
{
    u64 replyDeadline = 560190;    // cycles a client may take before the host gives up
    u64 hostTimeout = 33513982;    // cycles a host may run ahead of a waiting client
    int consoles = 2;
    bool stock = false;            // melonDS's LocalMP with free-running threads
    int stockTimeoutMs = 25;       // LocalMP's own host-time timeout
};

struct WaitStats
{
    u64 count = 0;
    u64 total = 0;                 // cycles the other console ran meanwhile
    u64 max = 0;
    std::vector<u32> samples;
    void Add(u64 v);
};

class Link
{
public:
    Link();
    ~Link();

    void Configure(const Params& p);
    void Attach(Console* c);
    void SetLog(FILE* log, bool frameBytes) { Log = log; FrameBytes = frameBytes; }
    void Start();                        // once all consoles are set up or loaded

    // Thread control.
    void Enter(int id);                  // waits for the first turn
    void FrameGate(int id);              // at the end of a frame
    void Leave(int id);                  // the console's thread is ending
    void Quit();                         // calls return at once from now on
    bool Quitting() const { return QuitFlag; }

    // The Platform::MP_* calls.
    void Begin(int id);
    void End(int id);
    int Send(int id, Call call, const u8* data, int len, u64 ts, u16 aid);
    int RecvPacket(int id, u8* data, u64* ts);
    int RecvHostPacket(int id, u8* data, u64* ts);
    u16 RecvReplies(int id, u8* data, u64 ts, u16 aidmask);

    // Pair states.
    void StartRecording(int id);
    void StopRecording();
    void Write(std::vector<u8>& out, int holder);
    bool Read(const u8* data, size_t len, std::string& err);
    bool Replaying(int id) const { return !Ports[id].replay.empty(); }
    u64 ReplayMismatches = 0;

    u64 Calls(int id, Call c) const { return Ports[id].calls[(int)c]; }
    const WaitStats& Waits(int id, int reason) const { return Ports[id].waits[reason]; }
    u64 HostTimeouts = 0, ReplyTimeouts = 0, Deadlocks = 0;
    static constexpr int kReasons = 4;
    static const char* ReasonName(int r); // order, frame, host, replies

private:
    enum class St : u8 { Ready, WaitHost, WaitReplies, Gone };

    struct Port
    {
        Console* con = nullptr;
        St st = St::Gone;
        u64 clock = 0;            // published at the last time this console stopped
        std::deque<Msg> pkt, rep;
        u64 waitStart = 0;        // the clock when the reply wait began
        u64 waitTs = 0;           // and the call's timestamp and expected mask
        u16 waitMask = 0;
        u16 waitConnected = 0;
        bool pending = false;     // a blocking call was in progress when a state was taken
        bool recording = false;
        std::vector<Rec> record;
        std::deque<Rec> replay;
        std::array<u64, 9> calls {};
        std::array<WaitStats, kReasons> waits;
        std::condition_variable cv;
    };

    std::array<Port, kMaxConsoles> Ports;
    Params P;
    std::mutex M;
    int Turn = 0;
    bool QuitFlag = false;
    u16 Connected = 0;
    int Host = 0;
    int LastHost = -1;
    u64 Seq = 0;
    u64 LogSeq = 0;
    FILE* Log = nullptr;
    bool FrameBytes = false;
    std::unique_ptr<melonDS::LocalMP> Stock;

    int Pick();
    bool Runnable(int j);
    void Gate(std::unique_lock<std::mutex>& l, int id, St st, int reason);
    u64 Clock(int id);
    bool HostGone() const;
    bool RepliesComplete(int id, u64 ts, u16 aidmask, u16 connected, size_t* used, u16* ret, u16* senders) const;
    void Deliver(int from, const Msg& m, int to, bool reply);
    void LogCall(int id, Call c, const u8* data, int len, u64 ts, s64 ret, u16 aid, u16 mask);
    bool Replay(int id, Call c, Rec& r);
    void Record(int id, Call c, s64 ret, u64 ts, u64 sentHash, std::vector<u8> data);
};

Link& TheLink();
}
