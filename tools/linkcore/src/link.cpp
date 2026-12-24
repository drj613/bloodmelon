// SPDX-License-Identifier: GPL-3.0-or-later
#include "link.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include "console.h"
#include "net/LocalMP.h"
#include "xxhash/xxhash.h"

namespace lk
{

Link& TheLink()
{
    static Link link;
    return link;
}

const char* CallName(Call c)
{
    static const char* names[] = {"Begin", "End", "SendPacket", "SendCmd", "SendReply", "SendAck",
                                  "RecvPacket", "RecvHostPacket", "RecvReplies"};
    return names[(int)c];
}

const char* FrameKind(const u8* data, int len)
{
    static const u8 cmd[6] = {0x03, 0x09, 0xBF, 0x00, 0x00, 0x00};
    static const u8 rep[6] = {0x03, 0x09, 0xBF, 0x00, 0x00, 0x10};
    static const u8 ack[6] = {0x03, 0x09, 0xBF, 0x00, 0x00, 0x03};
    if (len <= 0) return "no-reply";
    if (len < 12 + 24) return "short";
    const u8* f = data + 12;
    u16 fc = f[0] | (f[1] << 8);
    if (!memcmp(f + 4, cmd, 6)) return "cmd";
    if (!memcmp(f + 4, ack, 6)) return "ack";
    if (!memcmp(f + 4, rep, 6) || !memcmp(f + 16, rep, 6)) return "reply";
    int type = (fc >> 2) & 3, sub = (fc >> 4) & 15;
    if (type == 0)
    {
        static const char* m[16] = {"assoc-req", "assoc-resp", "reassoc-req", "reassoc-resp",
                                    "probe-req", "probe-resp", "mgmt", "mgmt", "beacon", "atim",
                                    "disassoc", "auth", "deauth", "mgmt", "mgmt", "mgmt"};
        return m[sub];
    }
    if (type == 1) return "control";
    return "data";
}

static u64 Hash(const void* p, size_t n) { return XXH64(p, n, 0); }

void WaitStats::Add(u64 v)
{
    count++;
    total += v;
    max = std::max(max, v);
    samples.push_back((u32)std::min<u64>(v, 0xFFFFFFFF));
}

const char* Link::ReasonName(int r)
{
    static const char* n[] = {"order", "frame", "host", "replies"};
    return n[r];
}

Link::Link() = default;
Link::~Link() = default;

void Link::Configure(const Params& p)
{
    P = p;
    if (P.stock)
    {
        Stock = std::make_unique<melonDS::LocalMP>();
        Stock->SetRecvTimeout(P.stockTimeoutMs);
    }
}

void Link::Attach(Console* c) { Ports[c->Id].con = c; }

u64 Link::Clock(int id) { return Ports[id].con->Clock(); }

bool Link::HostGone() const { return LastHost >= 0 && !(Connected & (1 << LastHost)); }

// ---- scheduling ---------------------------------------------------------

// Reads the reply queue without taking from it. `used` is how many entries the
// call consumes if it returns now.
bool Link::RepliesComplete(int id, u64 ts, u16 aidmask, u16 connected, size_t* used, u16* ret, u16* senders) const
{
    u16 mine = 1 << id, got = 0;
    size_t n = 0;
    bool done = false;
    for (const Msg& m : Ports[id].rep)
    {
        n++;
        // same test as LocalMP, wrap-around included
        if (m.sender == id || m.ts < ts - 32) continue;
        if (!m.data.empty()) got |= 1 << m.aid;
        mine |= 1 << m.sender;
        if ((mine & connected) == connected || (got & aidmask) == aidmask) { done = true; break; }
    }
    if (used) *used = n;
    if (ret) *ret = got;
    if (senders) *senders = mine;
    return done;
}

bool Link::Runnable(int j)
{
    Port& p = Ports[j];
    switch (p.st)
    {
    case St::Gone: return false;
    case St::Ready: return true;
    case St::WaitHost:
        if (!p.pkt.empty() || HostGone()) return true;
        for (int k = 0; k < P.consoles; k++)
            if (k != j && Ports[k].st != St::Gone && Ports[k].clock > p.clock + P.hostTimeout) return true;
        return false;
    case St::WaitReplies:
    {
        u16 senders;
        if (RepliesComplete(j, p.waitTs, p.waitMask, p.waitConnected, nullptr, nullptr, &senders)) return true;
        for (int k = 0; k < P.consoles; k++)
        {
            if (k == j || !(p.waitConnected & (1 << k)) || (senders & (1 << k))) continue;
            const Port& o = Ports[k];
            bool silent = !(Connected & (1 << k)) || o.st == St::Gone
                       || (o.st == St::WaitHost && o.pkt.empty())
                       || o.clock > p.waitStart + P.replyDeadline;
            if (!silent) return false;
        }
        return true;
    }
    }
    return false;
}

int Link::Pick()
{
    int best = -1;
    for (int j = 0; j < P.consoles; j++)
        if (Runnable(j) && (best < 0 || Ports[j].clock < Ports[best].clock)) best = j;
    return best;
}

void Link::Gate(std::unique_lock<std::mutex>& l, int id, St st, int reason)
{
    Port& p = Ports[id];
    p.st = st;
    p.clock = Clock(id);
    bool waited = false;
    while (!QuitFlag)
    {
        int next = Pick();
        if (next == id) break;
        if (next < 0)
        {
            // Every console waits for another. The rules above should never get here.
            Deadlocks++;
            fprintf(stderr, "linkcore: deadlock at clock %" PRIu64 ", releasing console %d\n", p.clock, id);
            break;
        }
        waited = true;
        Turn = next;
        Ports[next].cv.notify_all();
        p.cv.wait(l, [&] { return Turn == id || QuitFlag; });
    }
    if (waited && !QuitFlag)
    {
        u64 other = p.clock;
        for (int k = 0; k < P.consoles; k++)
            if (k != id) other = std::max(other, Ports[k].clock);
        p.waits[reason].Add(other - p.clock);
    }
}

void Link::Start()
{
    for (int i = 0; i < P.consoles; i++)
    {
        Ports[i].st = St::Ready;
        Ports[i].clock = Clock(i);
    }
    Turn = Pick();
    for (int i = 0; i < P.consoles; i++)
        if (!Ports[i].replay.empty()) Turn = i;
}

void Link::Enter(int id)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    if (!P.stock)
    {
        p.cv.wait(l, [&] { return Turn == id || QuitFlag; });
        return;
    }
    // Stock transport: the threads run free, but a console being replayed to a
    // pair state finishes that first.
    p.cv.wait(l, [&]
    {
        for (int k = 0; k < P.consoles; k++)
            if (k != id && !Ports[k].replay.empty()) return false;
        return true;
    });
}

void Link::FrameGate(int id)
{
    std::unique_lock<std::mutex> l(M);
    if (P.stock || QuitFlag || !Ports[id].replay.empty()) return;
    Gate(l, id, St::Ready, 1);
}

void Link::Leave(int id)
{
    std::unique_lock<std::mutex> l(M);
    Ports[id].st = St::Gone;
    if (QuitFlag || P.stock) return;
    int next = Pick();
    if (next >= 0) { Turn = next; Ports[next].cv.notify_all(); }
}

void Link::Quit()
{
    std::unique_lock<std::mutex> l(M);
    QuitFlag = true;
    for (auto& p : Ports) p.cv.notify_all();
}

// ---- log, record and replay ---------------------------------------------

void Link::LogCall(int id, Call c, const u8* data, int len, u64 ts, s64 ret, u16 aid, u16 mask)
{
    if (!Log || QuitFlag) return;
    u64 t[kMaxConsoles] = {}, f[kMaxConsoles] = {};
    for (int k = 0; k < P.consoles; k++)
    {
        if (!Ports[k].con) continue;
        // Only the baton holder runs, so both clocks can be read. With the
        // stock transport the other console is running: use its published one.
        t[k] = (k == id || !P.stock) ? Ports[k].con->Clock() : Ports[k].clock;
        f[k] = (k == id || !P.stock) ? Ports[k].con->Frame : 0;
    }
    fprintf(Log, "{\"n\":%" PRIu64 ",\"c\":%d,\"k\":%" PRIu64 ",\"call\":\"%s\",\"t\":[%" PRIu64 ",%" PRIu64
                 "],\"f\":[%" PRIu64 ",%" PRIu64 "]",
            ++LogSeq, id, Ports[id].calls[(int)c], CallName(c), t[0], t[1], f[0], f[1]);
    if (c >= Call::SendPacket)
    {
        fprintf(Log, ",\"us\":%" PRIu64 ",\"len\":%d,\"ret\":%" PRId64, ts, len, ret);
        if (c != Call::RecvReplies)
        {
            // A send of length 0 is an empty reply; a receive of 0 found nothing.
            bool recv = c == Call::RecvPacket || c == Call::RecvHostPacket;
            const char* kind = recv && len <= 0 ? (len < 0 ? "host-gone" : "none") : FrameKind(data, len);
            fprintf(Log, ",\"kind\":\"%s\",\"h\":\"%016" PRIx64 "\"", kind, len > 0 ? Hash(data, len) : 0);
        }
        if (c == Call::SendReply) fprintf(Log, ",\"aid\":%u", aid);
        if (c == Call::RecvReplies)
        {
            fprintf(Log, ",\"mask\":%u,\"replies\":[", mask);
            bool first = true;
            for (int a = 1; a < 16; a++)
            {
                if (!(ret & (1 << a))) continue;
                const u8* r = data + (a - 1) * 1024;
                int rl = 12 + (r[10] | (r[11] << 8));
                rl = std::min(rl, 1024);
                fprintf(Log, "%s{\"aid\":%d,\"len\":%d,\"h\":\"%016" PRIx64 "\"}", first ? "" : ",", a, rl, Hash(r, rl));
                first = false;
            }
            fprintf(Log, "]");
        }
        if (FrameBytes && len > 0 && c != Call::RecvReplies)
        {
            fputs(",\"data\":\"", Log);
            for (int i = 0; i < len; i++) fprintf(Log, "%02x", data[i]);
            fputc('"', Log);
        }
    }
    fputs("}\n", Log);
}

void Link::Record(int id, Call c, s64 ret, u64 ts, u64 sentHash, std::vector<u8> data)
{
    Port& p = Ports[id];
    if (!p.recording) return;
    p.record.push_back({c, ret, ts, sentHash, std::move(data)});
}

// Returns false when there is nothing left to replay.
bool Link::Replay(int id, Call c, Rec& r)
{
    Port& p = Ports[id];
    if (p.replay.empty()) return false;
    r = std::move(p.replay.front());
    p.replay.pop_front();
    if (r.call != c)
    {
        ReplayMismatches++;
        fprintf(stderr, "linkcore: console %d replay expected %s, the core called %s\n", id, CallName(r.call), CallName(c));
    }
    if (p.replay.empty())
        for (auto& q : Ports) q.cv.notify_all();
    return true;
}

void Link::StartRecording(int id)
{
    std::unique_lock<std::mutex> l(M);
    Ports[id].recording = true;
    Ports[id].record.clear();
}

void Link::StopRecording()
{
    std::unique_lock<std::mutex> l(M);
    for (auto& p : Ports) { p.recording = false; p.record.clear(); }
}

// ---- the transport calls ------------------------------------------------

void Link::Begin(int id)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    Rec r;
    if (Replay(id, Call::Begin, r)) return;
    if (p.st != St::Gone && !P.stock) Gate(l, id, St::Ready, 0);
    if (QuitFlag) return;
    p.calls[(int)Call::Begin]++;
    p.pkt.clear();
    p.rep.clear();
    Connected |= 1 << id;
    if (P.stock) Stock->Begin(id);
    LogCall(id, Call::Begin, nullptr, 0, 0, 0, 0, 0);
    Record(id, Call::Begin, 0, 0, 0, {});
}

void Link::End(int id)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    Rec r;
    if (Replay(id, Call::End, r)) return;
    if (p.st != St::Gone && !P.stock) Gate(l, id, St::Ready, 0);
    if (QuitFlag) return;
    p.calls[(int)Call::End]++;
    Connected &= ~(1 << id);
    if (P.stock) Stock->End(id);
    LogCall(id, Call::End, nullptr, 0, 0, 0, 0, 0);
    Record(id, Call::End, 0, 0, 0, {});
}

int Link::Send(int id, Call call, const u8* data, int len, u64 ts, u16 aid)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    Rec r;

    // The core builds acks and default replies in an uninitialised stack buffer
    // and leaves part of the 12-byte header as it found it (Wifi::SendMPAck,
    // Wifi::SendMPDefaultReply). No receiver reads those bytes. Zero them in our
    // copy so that the same run sends the same bytes.
    std::vector<u8> frame(data, data + std::max(len, 0));
    if (call == Call::SendAck && len >= 12) memset(&frame[4], 0, 4);
    if (call == Call::SendReply && len == 40 && frame[12] == 0x58 && frame[13] == 0x01) memset(&frame[0], 0, 8);
    data = frame.data();

    u64 h = len > 0 ? Hash(data, len) : 0;
    if (Replay(id, call, r))
    {
        if (r.sentHash != h || r.ts != ts)
        {
            ReplayMismatches++;
            fprintf(stderr, "linkcore: console %d replay sent a different %s\n", id, CallName(call));
        }
        return (int)r.ret;
    }
    if (!P.stock) Gate(l, id, St::Ready, 0);
    if (QuitFlag) return len;
    p.calls[(int)call]++;

    int ret = len;
    u8 type = call == Call::SendPacket ? 0 : call == Call::SendCmd ? 1 : call == Call::SendReply ? 2 : 3;
    if (len > (int)melonDS::kMaxFrameSize) ret = 0;
    else if (P.stock)
    {
        u8* d = frame.data();
        if (type == 0) Stock->SendPacket(id, d, len, ts);
        else if (type == 1) Stock->SendCmd(id, d, len, ts);
        else if (type == 2) Stock->SendReply(id, d, len, ts, aid);
        else Stock->SendAck(id, d, len, ts);
    }
    else
    {
        Msg m;
        m.seq = ++Seq;
        m.sender = id;
        m.type = type;
        m.aid = aid;
        m.ts = ts;
        if (len > 0) m.data.assign(data, data + len);
        if (type == 1)
        {
            Host = id;
            p.rep.clear();
        }
        if (type == 2)
        {
            if (Host != id) Ports[Host].rep.push_back(std::move(m));
        }
        else
        {
            for (int k = 0; k < P.consoles; k++)
                if (k != id && (Connected & (1 << k))) Ports[k].pkt.push_back(m);
        }
    }
    LogCall(id, call, data, len, ts, ret, aid, 0);
    Record(id, call, ret, ts, h, {});
    return ret;
}

int Link::RecvPacket(int id, u8* data, u64* ts)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    Rec r;
    if (Replay(id, Call::RecvPacket, r))
    {
        if (!r.data.empty()) memcpy(data, r.data.data(), r.data.size());
        if (ts && r.ret > 0) *ts = r.ts;
        return (int)r.ret;
    }
    if (!P.stock) Gate(l, id, St::Ready, 0);
    if (QuitFlag) return 0;
    p.calls[(int)Call::RecvPacket]++;

    int len = 0;
    u64 when = 0;
    if (P.stock) len = Stock->RecvPacket(id, data, &when);
    else if (!p.pkt.empty())
    {
        const Msg& m = p.pkt.front();
        len = m.data.size();
        when = m.ts;
        if (len)
        {
            memcpy(data, m.data.data(), len);
            if (m.type == 1) LastHost = m.sender;
        }
        p.pkt.pop_front();
    }
    if (ts && len > 0) *ts = when;
    LogCall(id, Call::RecvPacket, data, len, when, len, 0, 0);
    Record(id, Call::RecvPacket, len, when, 0, len > 0 ? std::vector<u8>(data, data + len) : std::vector<u8>());
    return len;
}

int Link::RecvHostPacket(int id, u8* data, u64* ts)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    Rec r;
    if (Replay(id, Call::RecvHostPacket, r))
    {
        if (!r.data.empty()) memcpy(data, r.data.data(), r.data.size());
        if (ts && r.ret > 0) *ts = r.ts;
        return (int)r.ret;
    }

    int len = 0;
    u64 when = 0;
    if (P.stock)
    {
        l.unlock();
        len = Stock->RecvHostPacket(id, data, &when);
        l.lock();
        if (QuitFlag) return 0;
        p.clock = Clock(id);
        p.calls[(int)Call::RecvHostPacket]++;
        if (len == 0) HostTimeouts++;
    }
    else
    {
        Gate(l, id, St::Ready, 0);
        if (QuitFlag) return 0;
        bool resumed = p.pending;
        p.pending = false;
        if (!resumed && HostGone()) len = -1;
        else
        {
            if (p.pkt.empty()) Gate(l, id, St::WaitHost, 2);
            p.st = St::Ready;
            if (QuitFlag) return 0;
            if (!p.pkt.empty())
            {
                const Msg& m = p.pkt.front();
                len = m.data.size();
                when = m.ts;
                if (len)
                {
                    memcpy(data, m.data.data(), len);
                    if (m.type == 1) LastHost = m.sender;
                }
                p.pkt.pop_front();
            }
            else if (!HostGone()) HostTimeouts++;
        }
        p.calls[(int)Call::RecvHostPacket]++;
    }
    if (ts && len > 0) *ts = when;
    LogCall(id, Call::RecvHostPacket, data, len, when, len, 0, 0);
    Record(id, Call::RecvHostPacket, len, when, 0, len > 0 ? std::vector<u8>(data, data + len) : std::vector<u8>());
    return len;
}

u16 Link::RecvReplies(int id, u8* data, u64 ts, u16 aidmask)
{
    std::unique_lock<std::mutex> l(M);
    Port& p = Ports[id];
    Rec r;
    if (Replay(id, Call::RecvReplies, r))
    {
        for (size_t i = 0; i + 3 <= r.data.size();)
        {
            int aid = r.data[i];
            size_t n = r.data[i + 1] | (r.data[i + 2] << 8);
            memcpy(data + (aid - 1) * 1024, &r.data[i + 3], n);
            i += 3 + n;
        }
        return (u16)r.ret;
    }

    u16 ret = 0;
    std::vector<u8> kept;
    if (P.stock)
    {
        u8 before[15 * 1024];
        memcpy(before, data, sizeof(before));
        l.unlock();
        ret = Stock->RecvReplies(id, data, ts, aidmask);
        l.lock();
        if (QuitFlag) return 0;
        p.clock = Clock(id);
        p.calls[(int)Call::RecvReplies]++;
        for (int a = 1; a < 16; a++)
        {
            if (!(ret & (1 << a))) continue;
            const u8* f = data + (a - 1) * 1024;
            size_t n = std::min(12 + (f[10] | (f[11] << 8)), 1024);
            kept.push_back(a);
            kept.push_back(n & 0xFF);
            kept.push_back(n >> 8);
            kept.insert(kept.end(), f, f + n);
        }
    }
    else
    {
        Gate(l, id, St::Ready, 0);
        if (QuitFlag) return 0;
        u16 mine = 1 << id;
        bool resumed = p.pending;
        p.pending = false;
        u16 connected = resumed ? p.waitConnected : Connected;
        if (resumed || (mine & connected) != connected)
        {
            if (!resumed) p.waitStart = Clock(id);
            p.waitConnected = connected;
            p.waitTs = ts;
            p.waitMask = aidmask;
            Gate(l, id, St::WaitReplies, 3);
            p.st = St::Ready;
            if (QuitFlag) return 0;
            size_t used = 0;
            bool done = RepliesComplete(id, ts, aidmask, connected, &used, &ret, nullptr);
            if (!done) ReplyTimeouts++;
            for (size_t i = 0; i < used; i++)
            {
                const Msg& m = p.rep.front();
                if (m.sender != id && !(m.ts < ts - 32) && !m.data.empty())
                {
                    size_t n = std::min<size_t>(m.data.size(), 1024);
                    memcpy(data + (m.aid - 1) * 1024, m.data.data(), n);
                    kept.push_back(m.aid);
                    kept.push_back(n & 0xFF);
                    kept.push_back(n >> 8);
                    kept.insert(kept.end(), m.data.begin(), m.data.begin() + n);
                }
                p.rep.pop_front();
            }
        }
        p.calls[(int)Call::RecvReplies]++;
    }
    LogCall(id, Call::RecvReplies, data, 0, ts, ret, 0, aidmask);
    Record(id, Call::RecvReplies, ret, ts, 0, std::move(kept));
    return ret;
}

// ---- pair states --------------------------------------------------------

namespace
{
struct Out
{
    std::vector<u8>& v;
    void Raw(const void* p, size_t n) { v.insert(v.end(), (const u8*)p, (const u8*)p + n); }
    template <typename T> void Num(T x) { Raw(&x, sizeof(x)); }
    void Bytes(const std::vector<u8>& b) { Num<u32>(b.size()); Raw(b.data(), b.size()); }
};

struct In
{
    const u8* p;
    size_t left;
    bool ok = true;
    void Raw(void* d, size_t n)
    {
        if (n > left) { ok = false; memset(d, 0, n); left = 0; return; }
        memcpy(d, p, n);
        p += n;
        left -= n;
    }
    template <typename T> T Num() { T x; Raw(&x, sizeof(x)); return x; }
    std::vector<u8> Bytes()
    {
        u32 n = Num<u32>();
        if (n > left) { ok = false; return {}; }
        std::vector<u8> b(p, p + n);
        p += n;
        left -= n;
        return b;
    }
};

void PutMsgs(Out& o, const std::deque<Msg>& q)
{
    o.Num<u32>(q.size());
    for (const Msg& m : q)
    {
        o.Num(m.seq); o.Num(m.sender); o.Num(m.type); o.Num(m.aid); o.Num(m.ts);
        o.Bytes(m.data);
    }
}

void GetMsgs(In& in, std::deque<Msg>& q)
{
    q.clear();
    for (u32 n = in.Num<u32>(); n && in.ok; n--)
    {
        Msg m;
        m.seq = in.Num<u64>(); m.sender = in.Num<u8>(); m.type = in.Num<u8>();
        m.aid = in.Num<u16>(); m.ts = in.Num<u64>();
        m.data = in.Bytes();
        q.push_back(std::move(m));
    }
}
}

// `holder` is the console that is at a frame boundary and about to gate. The
// other one may be anywhere: its state dates from its own boundary, and the
// calls it completed since then are stored for replay.
void Link::Write(std::vector<u8>& out, int holder)
{
    std::unique_lock<std::mutex> l(M);
    Out o{out};
    o.Num<u32>(P.consoles);
    o.Num(Connected); o.Num(Host); o.Num(LastHost); o.Num(Seq); o.Num(LogSeq);
    for (int i = 0; i < P.consoles; i++)
    {
        Port& p = Ports[i];
        bool waiting = i != holder && (p.st == St::WaitHost || p.st == St::WaitReplies);
        o.Num<u64>(i == holder ? Clock(i) : p.clock);
        o.Num<u8>(waiting);
        o.Num(p.waitStart); o.Num(p.waitConnected);
        for (u64 c : p.calls) o.Num(c);
        PutMsgs(o, p.pkt);
        PutMsgs(o, p.rep);
        o.Num<u32>(p.record.size());
        for (const Rec& r : p.record)
        {
            o.Num(r.call); o.Num(r.ret); o.Num(r.ts); o.Num(r.sentHash);
            o.Bytes(r.data);
        }
    }
}

bool Link::Read(const u8* data, size_t len, std::string& err)
{
    In in{data, len};
    if (in.Num<u32>() != (u32)P.consoles) { err = "pair state has another number of consoles"; return false; }
    Connected = in.Num<u16>(); Host = in.Num<int>(); LastHost = in.Num<int>();
    Seq = in.Num<u64>(); LogSeq = in.Num<u64>();
    for (int i = 0; i < P.consoles && in.ok; i++)
    {
        Port& p = Ports[i];
        p.clock = in.Num<u64>();
        p.pending = in.Num<u8>();
        p.waitStart = in.Num<u64>();
        p.waitConnected = in.Num<u16>();
        for (u64& c : p.calls) c = in.Num<u64>();
        GetMsgs(in, p.pkt);
        GetMsgs(in, p.rep);
        p.replay.clear();
        for (u32 n = in.Num<u32>(); n && in.ok; n--)
        {
            Rec r;
            r.call = in.Num<Call>(); r.ret = in.Num<s64>(); r.ts = in.Num<u64>(); r.sentHash = in.Num<u64>();
            r.data = in.Bytes();
            p.replay.push_back(std::move(r));
        }
    }
    if (!in.ok || in.left) { err = "damaged pair state"; return false; }
    if (P.stock)
    {
        // Hand LocalMP what was still queued, oldest first.
        for (int i = 0; i < P.consoles; i++)
            if (Connected & (1 << i)) Stock->Begin(i);
        std::vector<const Msg*> queued;
        for (int i = 0; i < P.consoles; i++)
        {
            for (const Msg& m : Ports[i].pkt) queued.push_back(&m);
            for (const Msg& m : Ports[i].rep) queued.push_back(&m);
        }
        std::sort(queued.begin(), queued.end(), [](const Msg* a, const Msg* b) { return a->seq < b->seq; });
        u64 last = 0;
        for (const Msg* m : queued)
        {
            if (m->seq == last) continue;
            last = m->seq;
            u8* d = const_cast<u8*>(m->data.data());
            int n = m->data.size();
            if (m->type == 0) Stock->SendPacket(m->sender, d, n, m->ts);
            else if (m->type == 1) Stock->SendCmd(m->sender, d, n, m->ts);
            else if (m->type == 2) Stock->SendReply(m->sender, d, n, m->ts, m->aid);
            else Stock->SendAck(m->sender, d, n, m->ts);
        }
        for (auto& p : Ports) { p.pkt.clear(); p.rep.clear(); }
    }
    return true;
}

}
