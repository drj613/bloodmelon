// SPDX-License-Identifier: GPL-3.0-or-later
#include "rig.h"

#include <cstdlib>
#include <cstring>
#include <random>

#include "Args.h"
#include "Platform.h"
#include "RefcoreHooks.h"
#include "SPI.h"
#include "Savestate.h"

using namespace melonDS;

// The core calls through these whether or not anything listens. stream.cpp
// defines the three this tool uses.
namespace refcore_hooks
{
void (*Insn)(melonDS::ARM*) = nullptr;
void (*Event)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Audio)(int16_t, int16_t) = nullptr;
void (*Turn)(uint32_t, bool) = nullptr;
}

namespace wifivec
{

namespace
{
// The console whose unit is running: the hooks are not told.
Console* running = nullptr;

constexpr size_t kSectionAt = 32;   // past the file header and the section header

bool OnEnter(refcore_hooks::Kind kind, refcore_hooks::Tag, u32 a, u32 b, u32 c, u32)
{
    if (!running) return false;
    if (kind == refcore_hooks::Kind_Schedule && (a & 0xFF) == Event_Wifi)
        running->effects.push_back({K_Schedule, (u16)((a >> 16) & 1), c, 0, {}});
    else if (kind == refcore_hooks::Kind_Cancel && a == Event_Wifi)
        running->effects.push_back({K_Cancel, 0, 0, 0, {}});
    else if (kind == refcore_hooks::Kind_SetIRQ && a == 1 && b == IRQ_Wifi)
        running->effects.push_back({K_Irq, 0, 0, 0, {}});
    return false;
}
void OnLeave() {}
void OnResult(u32) {}

// A word of the unit's savestate section.
u32 Word(Console& c, size_t offset)
{
    Savestate state(1 << 20);
    c.nds->Wifi.DoSavestate(&state);
    u32 v;
    memcpy(&v, static_cast<const u8*>(state.Buffer()) + kSectionAt + offset, 4);
    return v;
}

// Whether the queue holds a frame the unit's host receive would take.
bool HasFrame(Console& c)
{
    if (c.frames.empty()) return false;
    u32 channel = Word(c, at::CurChannel);   // a frame for another one is thrown away
    for (const Frame& f : c.frames)
    {
        size_t n = f.data.size();
        if (n >= 36 && (size_t)(f.data[10] | f.data[11] << 8) == n - 12 && channel && f.data[9] == channel)
            return true;
    }
    return false;
}
}

bool Writer::Open(const std::string& path)
{
    file = fopen(path.c_str(), "wb");
    if (!file) return false;
    failed = fwrite("WIFVEC01", 1, 8, file) != 8;
    return !failed;
}

bool Writer::Close()
{
    bool ok = file && !failed;
    if (file && fclose(file) != 0) ok = false;
    file = nullptr;
    return ok;
}

void Writer::Record(Kind kind, int side, u16 aux, u32 a, u32 b, u64 ts, const u8* data, size_t len)
{
    u8 h[24] = {};
    u32 n = (u32)len;
    h[0] = kind;
    h[1] = (u8)side;
    memcpy(h + 2, &aux, 2);
    memcpy(h + 4, &a, 4);
    memcpy(h + 8, &b, 4);
    memcpy(h + 12, &n, 4);
    memcpy(h + 16, &ts, 8);
    if (fwrite(h, 1, sizeof(h), file) != sizeof(h) || (len && fwrite(data, 1, len, file) != len))
        failed = true;
    records++;
}

Rig::~Rig() = default;

void Rig::Start(Console& console, const FirmwareSetup& fw)
{
    NDSArgs args;
    args.JIT = std::nullopt;
    if (!fw.generated)
    {
        auto& header = args.Firmware.GetHeader();
        header.ConsoleType = fw.consoleType;
        header.RFChipType = (decltype(header.RFChipType))fw.rfChipType;
        std::mt19937 rng(fw.seed);
        u8* raw = args.Firmware.Buffer();
        // the RF tables of both chip types: InitialRF56Values, then the indices and data of type 3
        for (size_t i = 242; i < 242 + 84; i++) raw[i] = (u8)rng();
        if (fw.rfChipType == 3)
        {
            for (size_t i = 278; i < 308; i++) raw[i] = (u8)rng();
            // the two register numbers index 64 registers; past them the reference
            // writes over its own state
            raw[278] &= 63;
            raw[293] &= 63;
        }
        else
        {
            for (size_t ch = 0; ch < 14; ch++) raw[242 + 6 * ch + 2] = (u8)(5 << 2 | (rng() & 3));
            for (size_t ch = 0; ch < 14; ch++) raw[242 + 6 * ch + 5] = (u8)(6 << 2 | (rng() & 3));
        }
    }

    console.nds = std::make_unique<WifiNDS>(std::move(args), &console);
    console.nds->Reset();
    console.frames.clear();
    console.replies.clear();
    console.lan.clear();
    console.hostGone = false;
    console.effects.clear();
    console.image.assign(at::Length, 0);
    console.ticks = 0;
}

void Rig::Begin(const std::string& name, int sides, FirmwareSetup fw)
{
    firmware = fw;
    side = 0;
    pair = false;
    opsSinceCheck = 0;
    w.Record(K_Case, 0, (u16)sides, 0, 0, 0, (const u8*)name.data(), name.size());
    refcore_hooks::Enter = nullptr;
    for (int s = 0; s < sides; s++)
    {
        FirmwareSetup own = fw;
        c[s] = Console();
        c[s].side = s;
        Start(c[s], own);
        const Firmware& image = c[s].nds->SPI.GetFirmware();
        w.Record(K_Reset, s, 0, 0, 0, 0, image.Buffer(), kFirmwareBytes);
    }
    refcore_hooks::Enter = OnEnter;
    refcore_hooks::Leave = OnLeave;
    refcore_hooks::Result = OnResult;
}

void Rig::End()
{
    int sides = c[1].nds ? 2 : 1;
    for (int s = 0; s < sides; s++) CheckConsole(c[s]);
    for (int s = 0; s < 2; s++) c[s] = Console();
}

void Rig::Run(Console& console, const std::function<void()>& op)
{
    Console* before = running;
    running = &console;
    size_t had = console.effects.size();
    op();
    running = before;
    for (size_t i = had; i < console.effects.size(); i++)
    {
        Kind kind = console.effects[i].kind;
        if (kind == K_Schedule) seen[0]++;
        else if (kind == K_Cancel) seen[1]++;
        else if (kind == K_Irq) seen[2]++;
    }
}

void Rig::Schedule() { c[side].nds->Resume(); }

// Writes what the operation did and, in a pair, hands the frames to the peer.
void Rig::Emit(Console& console, u32 tick)
{
    for (const Effect& e : console.effects)
    {
        w.Record(e.kind, console.side, e.aux, e.a, tick, e.ts, e.data.data(), e.data.size());
    }
    console.effects.clear();
}

void Rig::Tally()
{
    if (++opsSinceCheck >= 97 && !pair) Check();
}

void Rig::PowCnt(u16 value)
{
    Console& con = Cur();
    Run(con, [&] { con.nds->ARM7Write16(kPowCnt2, value); });
    w.Record(K_PowCnt, side, 0, value, 0, pair ? con.ticks : 0);
    for (const Effect& e : con.effects)
        if (e.kind == K_Send) Deliver(con, e);
    Emit(con, con.ticks);
    Tally();
}

u32 Rig::Read(u32 addr, int width)
{
    Console& con = Cur();
    u32 value = 0;
    Run(con, [&]
    {
        if (width == 8) value = con.nds->ARM7Read8(addr);
        else if (width == 16) value = con.nds->ARM7Read16(addr);
        else value = con.nds->ARM7Read32(addr);
    });
    w.Record(K_Read, side, (u16)width, addr, value, pair ? con.ticks : 0);
    Emit(con, con.ticks);
    Tally();
    return value;
}

void Rig::Write(u32 addr, u32 value, int width)
{
    Console& con = Cur();
    Run(con, [&]
    {
        if (width == 8) con.nds->ARM7Write8(addr, (u8)value);
        else if (width == 16) con.nds->ARM7Write16(addr, (u16)value);
        else con.nds->ARM7Write32(addr, value);
    });
    w.Record(K_Write, side, (u16)width, addr, value, pair ? con.ticks : 0);
    for (const Effect& e : con.effects)
        if (e.kind == K_Send) Deliver(con, e);
    Emit(con, con.ticks);
    Tally();
}

void Rig::Deliver(Console& from, const Effect& e)
{
    if (!from.peer) return;
    Console& to = *from.peer;
    switch (e.aux)
    {
    case S_Begin:
        from.frames.clear();
        from.replies.clear();
        break;
    case S_Packet:
    case S_Ack:
        to.frames.push_back({e.ts, e.data});
        break;
    case S_Cmd:
        from.replies.clear();
        to.frames.push_back({e.ts, e.data});
        break;
    case S_Reply:
        to.replies.push_back({(u16)e.a, e.ts, e.data});
        break;
    default:
        break;
    }
}

void Rig::FlushRun(Console& console)
{
    if (!runCount) return;
    w.Record(K_Tick, console.side, 0, runCount, (u32)runDelays, 0);
    runCount = 0;
    runDelays = 0;
}

// Fires one event and leaves in console.effects what it did besides
// rescheduling itself. A run that is open closes first when the tick takes
// something from the host.
void Rig::TickOne(Console& console)
{
    console.taken = 0;
    Run(console, [&] { console.nds->Fire(); });
    console.ticks++;

    if (console.taken)
    {
        FlushRun(console);
        w.Record(K_Ask, console.side, 0, console.taken, pair ? console.ticks : 0, 0);
    }
    std::vector<Effect> rest;
    for (Effect& e : console.effects)
    {
        if (e.kind == K_Schedule && e.aux == 1) runDelays += e.a;
        else rest.push_back(std::move(e));
    }
    console.effects = std::move(rest);
}

void Rig::Tick(u32 n)
{
    Console& con = Cur();
    for (u32 i = 0; i < n && con.nds->Scheduled(); i++)
    {
        TickOne(con);
        runCount++;
        if (!con.effects.empty())
        {
            FlushRun(con);
            Emit(con, con.ticks);
        }
        if (con.ticks % 1024 == 0)
        {
            FlushRun(con);
            CheckConsole(con);
        }
    }
    FlushRun(con);
}

bool Rig::TickUntil(const std::function<bool()>& done, u32 limit)
{
    for (u32 i = 0; i < limit; i++)
    {
        if (done()) return true;
        if (!Cur().nds->Scheduled()) return false;
        Tick();
    }
    return done();
}

void Rig::SendFrame(const Bytes& data, u64 ts)
{
    Cur().frames.push_back({ts, data});
    w.Record(K_Frame, side, 0, 0, 0, ts, data.data(), data.size());
}

void Rig::SendReply(u16 client, const Bytes& data, u64 ts)
{
    Cur().replies.push_back({client, ts, data});
    w.Record(K_Reply, side, 0, client, 0, ts, data.data(), data.size());
}

void Rig::SendHostGone()
{
    Cur().hostGone = true;
    w.Record(K_HostGone, side, 0, 0, 0, 0);
}

void Rig::SendLan(const Bytes& data)
{
    Cur().lan.push_back(data);
    w.Record(K_Lan, side, 0, 0, 0, 0, data.data(), data.size());
}

Bytes Rig::Save()
{
    Savestate state(1 << 20);
    Cur().nds->Wifi.DoSavestate(&state);
    state.Finish();
    const u8* p = static_cast<const u8*>(state.Buffer());
    if (state.Length() != kSectionAt + at::Length)
    {
        fprintf(stderr, "wifivec: the Wi-Fi section is %u bytes, not %zu\n",
                state.Length() - (u32)kSectionAt, at::Length);
        exit(1);
    }
    return Bytes(p + kSectionAt, p + kSectionAt + at::Length);
}

void Rig::Load(const Bytes& section)
{
    // The unit is reset, loaded and then told about POWCNT2, as NDS::DoSavestate does.
    Console& con = Cur();
    u16 powcnt = con.nds->PowCnt2();
    Start(con, firmware);
    w.Record(K_Load, side, 0, 0, 0, 0, section.data(), section.size());

    Savestate blank(1 << 20);
    con.nds->Wifi.DoSavestate(&blank);
    blank.Finish();
    Bytes buffer((const u8*)blank.Buffer(), (const u8*)blank.Buffer() + blank.Length());
    memcpy(buffer.data() + kSectionAt, section.data(), at::Length);
    Run(con, [&]
    {
        Savestate load(buffer.data(), (u32)buffer.size(), false);
        con.nds->Wifi.DoSavestate(&load);
        con.nds->SetPowCnt2(powcnt);
        con.nds->Wifi.SetPowerCnt(powcnt & 0x0002);
    });
    w.Record(K_PowCnt, side, 0, powcnt, 0, 0);
    Emit(con, 0);
    CheckConsole(con);
}

u16 Rig::Io(u32 reg)
{
    Bytes s = Save();
    return (u16)(s[at::Io + reg] | s[at::Io + reg + 1] << 8);
}

u8 Rig::Ram(u32 a) { return Save()[at::Ram + a]; }

u32 Rig::Field(size_t offset, int bytes)
{
    Bytes s = Save();
    u32 v = 0;
    for (int i = 0; i < bytes; i++) v |= (u32)s[offset + i] << (8 * i);
    return v;
}

u64 Rig::UsTimestamp()
{
    Bytes s = Save();
    u64 v = 0;
    for (int i = 0; i < 8; i++) v |= (u64)s[at::USTimestamp + i] << (8 * i);
    return v;
}

void Rig::CheckConsole(Console& console)
{
    int was = side;
    side = console.side;
    Bytes now = Save();
    side = was;
    Bytes delta;
    for (size_t i = 0; i < at::Length;)
    {
        if (now[i] == console.image[i]) { i++; continue; }
        size_t end = i + 1, same = 0;
        for (size_t j = end; j < at::Length && same < 8 && j - i < 0xFFFF; j++)
        {
            if (now[j] == console.image[j]) same++;
            else { same = 0; end = j + 1; }
        }
        u32 where = (u32)i;
        u16 n = (u16)(end - i);
        delta.insert(delta.end(), (u8*)&where, (u8*)&where + 4);
        delta.insert(delta.end(), (u8*)&n, (u8*)&n + 2);
        delta.insert(delta.end(), now.begin() + i, now.begin() + end);
        i = end;
    }
    w.Record(K_Check, console.side, 0, 0, pair ? console.ticks : 0, 0, delta.data(), delta.size());
    console.image = std::move(now);
}

void Rig::Check()
{
    opsSinceCheck = 0;
    CheckConsole(Cur());
}

// Two consoles on one clock: the one with fewer events fired goes next, the
// first on a tie. A console that asks the host for something not yet there
// lets the other run, at most kWaitTicks past itself.
namespace { constexpr u32 kWaitTicks = 5000; }

void Rig::StartPair(u32 ticks)
{
    pair = true;
    pairTicks = ticks;
    blocked[0] = blocked[1] = false;
    for (int s = 0; s < 2; s++)
    {
        c[s].peer = &c[s ^ 1];
        c[s].waitPeer = [this, s]
        {
            int other = s ^ 1;
            if (blocked[other] || c[other].ticks >= c[s].ticks + kWaitTicks) return;
            blocked[s] = true;
            Console* before = running;
            int was = side;
            while (c[s].waitPeer && !blocked[other] && c[other].ticks < c[s].ticks + kWaitTicks)
            {
                bool got = c[s].taken & Ask_Replies ? !c[s].replies.empty() : HasFrame(c[s]);
                if (got) break;
                StepSide(other);
            }
            side = was;
            running = before;
            blocked[s] = false;
        };
    }
    w.Record(K_PairRun, 0, 0, ticks, 0, 0);
}

void Rig::StepSide(int s)
{
    Console& con = c[s];
    if (!con.nds->Scheduled()) { con.ticks++; return; }
    TickOne(con);
    for (const Effect& e : con.effects)
        if (e.kind == K_Send) Deliver(con, e);
    Emit(con, con.ticks);
    if (con.ticks % 1024 == 0) CheckConsole(con);
}

// The script speaks to the console about to be stepped, between steps of the
// whole run only: the checker applies its operations at the same place.
void Rig::RunPair(const std::function<void(int, u32)>& script)
{
    while (c[0].ticks < pairTicks || c[1].ticks < pairTicks)
    {
        side = c[0].ticks <= c[1].ticks ? 0 : 1;
        script(side, c[side].ticks);
        StepSide(side);
    }
    pair = false;
}

}

// The host side of the reference's transport. refcore's own definitions are
// renamed out of the way when it is compiled.
namespace melonDS::Platform
{
namespace
{
wifivec::Console& Of(void* userdata) { return *static_cast<wifivec::Console*>(userdata); }

void Out(void* userdata, wifivec::Send send, u16 client, u64 ts, const u8* data, int len)
{
    wifivec::Bytes b;
    if (len > 0) b.assign(data, data + len);
    Of(userdata).effects.push_back({wifivec::K_Send, (u16)send, client, ts, std::move(b)});
}

int Take(wifivec::Console& c, u8* data, u64* timestamp)
{
    if (c.frames.empty()) return 0;
    wifivec::Frame f = std::move(c.frames.front());
    c.frames.pop_front();
    memcpy(data, f.data.data(), f.data.size());
    if (timestamp) *timestamp = f.ts;
    return (int)f.data.size();
}
}

void MP_Begin(void* userdata) { Out(userdata, wifivec::S_Begin, 0, 0, nullptr, 0); }
void MP_End(void* userdata) { Out(userdata, wifivec::S_End, 0, 0, nullptr, 0); }

int MP_SendPacket(u8* data, int len, u64 timestamp, void* userdata)
{
    Out(userdata, wifivec::S_Packet, 0, timestamp, data, len);
    return len;
}

int MP_SendCmd(u8* data, int len, u64 timestamp, void* userdata)
{
    Out(userdata, wifivec::S_Cmd, 0, timestamp, data, len);
    return len;
}

// The reference leaves the first bytes of the two frames it builds on its
// stack as they were: the transport clears them.
int MP_SendReply(u8* data, int len, u64 timestamp, u16 aid, void* userdata)
{
    if (len == 40 && data[12] == 0x58 && data[13] == 0x01) memset(data, 0, 8);
    Out(userdata, wifivec::S_Reply, aid, timestamp, data, len);
    return len;
}

int MP_SendAck(u8* data, int len, u64 timestamp, void* userdata)
{
    memset(data + 4, 0, 4);
    Out(userdata, wifivec::S_Ack, 0, timestamp, data, len);
    return len;
}

int MP_RecvPacket(u8* data, u64* timestamp, void* userdata)
{
    wifivec::Console& c = Of(userdata);
    int n = Take(c, data, timestamp);
    // a client takes its host's frames here too, on the tick that wakes the transceiver
    if (n > 0 && wifivec::Word(c, wifivec::at::IsMPClient)) c.taken |= wifivec::Ask_Frame;
    return n;
}

int MP_RecvHostPacket(u8* data, u64* timestamp, void* userdata)
{
    wifivec::Console& c = Of(userdata);
    c.taken |= wifivec::Ask_Frame;
    if (c.waitPeer) c.waitPeer();
    bool nothing = c.frames.empty();    // a queued frame of no bytes is not the host leaving
    int n = Take(c, data, timestamp);
    if (nothing && c.hostGone)
    {
        c.hostGone = false;
        n = -1;
    }
    return n;
}

u16 MP_RecvReplies(u8* data, u64 timestamp, u16 aidmask, void* userdata)
{
    wifivec::Console& c = Of(userdata);
    c.taken |= wifivec::Ask_Replies;
    if (c.waitPeer) c.waitPeer();
    u16 got = 0;
    while (!c.replies.empty())
    {
        wifivec::Reply r = std::move(c.replies.front());
        c.replies.pop_front();
        if (c.peer && r.ts < timestamp - 32) continue;
        if (!r.client || r.data.empty()) continue;
        memcpy(data + (r.client - 1) * 1024, r.data.data(), r.data.size());
        got |= 1 << r.client;
    }
    return got;
}

int Net_SendPacket(u8* data, int len, void* userdata)
{
    // both of the reference's network drivers refuse a longer frame
    if (len > 2048) return 0;
    Out(userdata, wifivec::S_Lan, 0, 0, data, len);
    return len;
}

int Net_RecvPacket(u8* data, void* userdata)
{
    wifivec::Console& c = Of(userdata);
    if (c.lan.empty()) return 0;
    wifivec::Bytes b = std::move(c.lan.front());
    c.lan.pop_front();
    memcpy(data, b.data(), b.size());
    return (int)b.size();
}
}
