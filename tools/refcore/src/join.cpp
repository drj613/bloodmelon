// SPDX-License-Identifier: GPL-3.0-or-later
// `join`: runs one device of the core from a boundary stream alone and requires
// the calls it makes, and the values it returns, to be the recorded ones. No
// CPU runs and the other devices are not called.
//
// Calls into the device are made from the stream. Its calls to the conductor
// (scheduler and interrupts) run for real; its calls to anything else are
// answered from the stream. Of the calls between others, only those that move
// the conductor state the device reads are repeated (see Environment).
#include "stream.h"

#include <cinttypes>
#include <cstring>

#include "commands.h"

#ifdef REFCORE_HOOKS
#include "Args.h"
#include "NDS.h"
#endif

using namespace melonDS;

namespace refcore
{

#ifndef REFCORE_HOOKS

int CmdJoin(const Options&)
{
    fprintf(stderr, "refcore: join needs a REFCORE_HOOKS=ON build\n");
    return 2;
}

#else

using namespace refcore_hooks;

namespace
{

class JoinNDS;

struct Frame
{
    bool own;           // a call by or into the device
    bool skip;          // told not to run
    StreamRec want;     // its record in the stream, if own
};

struct Joiner
{
    FILE* file = nullptr;
    StreamRec next;            // the record after the last one taken, if `have`
    bool have = false;
    u64 taken = 0;             // records taken
    u64 frame = 0;
    std::vector<std::string> kinds, tags;
    JoinNDS* nds = nullptr;
    Tag device = Tag_Other;
    std::vector<Frame> frames; // the open calls that came through OnEnter
    int running = 0;           // open calls that are executing device code
    bool driving = false;      // the next OnEnter is a call made from the stream
    u32 answer = 0;            // what a call that did not run returns
    u64 in = 0, out = 0;       // records matched: calls into and by the device

    // The next record without taking it; null at the end of the stream. A joined
    // device makes no picture record, so they are passed over here.
    const StreamRec* Peek()
    {
        while (!have && fread(&next, sizeof(next), 1, file) == 1)
        {
            if (IsPicture(next.kind)) taken++;
            else have = true;
        }
        return have ? &next : nullptr;
    }
    StreamRec Take()
    {
        StreamRec r = *Peek();
        have = false;
        taken++;
        return r;
    }
} J;

std::string Describe(const StreamRec& r)
{
    auto name = [](const std::vector<std::string>& v, u8 i) { return i < v.size() ? v[i] : std::to_string(i); };
    char b[200];
    // The line format of scripts/streamdiff.py.
    snprintf(b, sizeof(b), "%s %s %s %u %u %" PRIu64 " %" PRIu64 " %X %X %X %X",
             name(J.kinds, r.kind).c_str(), name(J.tags, r.from).c_str(), name(J.tags, r.to).c_str(),
             r.depth, r.cpu, r.ts9, r.ts7, r.a, r.b, r.c, r.d);
    return b;
}

[[noreturn]] void Differ(const char* what, const StreamRec* want, const StreamRec* got)
{
    fflush(stdout);
    fprintf(stderr, "refcore: join differs at record %" PRIu64 " (frame %" PRIu64 "): %s\n",
            J.taken ? J.taken - 1 : 0, J.frame, what);
    if (want) fprintf(stderr, "  stream: %s\n", Describe(*want).c_str());
    if (got) fprintf(stderr, "  device: %s\n", Describe(*got).c_str());
    exit(4);
}

bool Own(const StreamRec& r) { return r.from == J.device || r.to == J.device; }

// The value of these kinds is known only when the call returns.
bool Returns(u8 kind) { return kind == Kind_Read || kind == Kind_DMAInMode; }

class JoinNDS : public StreamNDS
{
public:
    using StreamNDS::StreamNDS;

    // Fills state the device must not depend on with junk.
    void Poison(Tag device)
    {
        memset(MainRAM, 0xA5, (size_t)MainRAMMask + 1);
        memset(SharedWRAM, 0xA5, SharedWRAMSize);
        memset(ARM7WRAM, 0xA5, ARM7WRAMSize);
        for (int c = 0; c < 2; c++) { IF[c] = IE[c] = 0xDEADBEEF; IME[c] = 0; }
        if (device != Tag_Timer) memset(Timers, 0x5A, sizeof(Timers));
        KeyInput = 0;
    }

    // Makes the call that `r` records.
    void Drive(const StreamRec& r)
    {
        switch (r.kind)
        {
        case Kind_Read:
            switch (r.c << 8 | r.b)
            {
            case 0 << 8 | 8: ARM9Read8(r.a); return;
            case 0 << 8 | 16: ARM9Read16(r.a); return;
            case 0 << 8 | 32: ARM9Read32(r.a); return;
            case 1 << 8 | 8: ARM7Read8(r.a); return;
            case 1 << 8 | 16: ARM7Read16(r.a); return;
            case 1 << 8 | 32: ARM7Read32(r.a); return;
            }
            break;
        case Kind_Write: BusWrite(r); return;
        case Kind_Fire:
        {
            // What RunSystem does for one event of its pass.
            SchedListMask &= ~(1 << r.a);
            SchedEvent& evt = SchedList[r.a];
            Call call(Kind_Fire, EventTag(r.a), r.a, evt.FuncID, evt.Param);
            evt.Funcs[evt.FuncID](evt.That, evt.Param);
            return;
        }
        case Kind_DMACheck: CheckDMAs(r.a, r.b); return;
        case Kind_DMAStopMode: StopDMAs(r.a, r.b); return;
        case Kind_DMAInMode: DMAsInMode(r.a, r.b); return;
        case Kind_DMARun: DMAs[r.a].Run(); return;
        case Kind_DMAStall: DMAs[r.a].StallIfRunning(); return;
        case Kind_Timers: RunTimers(r.a); return;
        case Kind_SPUPower: SPU.SetPowerCnt(r.a); return;
        }
        Differ("join cannot make this call", &r, nullptr);
    }

    // A call that does not involve the device: repeat what it does to the
    // conductor state the device can read. Nothing here is recorded.
    void Environment(const StreamRec& r)
    {
        auto* enter = refcore_hooks::Enter;
        refcore_hooks::Enter = nullptr;
        u64 wide = (u64)r.d << 32 | r.c;
        if (J.running == 0) SetClocks(r);
        switch (r.kind)
        {
        case Kind_Frame:
            // The sound unit's end-of-frame work, which empties its resampling buffer.
            SPU.BufferAudio();
            SPU.DrainOutput();
            J.frame++;
            break;
        case Kind_Turn:
            (r.cpu ? ARM7Target : ARM9Target) = wide;
            break;
        case Kind_Schedule:
            // Replayed because an event can end a running DMA's turn early.
            ScheduleEvent(r.a & 0xFF, (r.a >> 16) & 1, r.c, (r.a >> 8) & 0xFF, r.b);
            if (!(r.a & 1 << 17) && (u32)SchedList[r.a & 0xFF].Timestamp != r.d)
                Differ("the join's scheduler put this event at another time", &r, nullptr);
            break;
        case Kind_Cancel:
            CancelEvent(r.a);
            break;
        case Kind_Fire:
            SchedListMask &= ~(1 << r.a);
            break;
        case Kind_Pass:
            SysTimestamp = wide;
            // In sleep mode the loop moves the timers along without running them.
            if (r.b) TimerTimestamp[0] = TimerTimestamp[1] = wide;
            break;
        case Kind_Write:
            // Bus timings and the RAM mapping.
            if (r.to == Tag_MemCtl) BusWrite(r);
            break;
        }
        refcore_hooks::Enter = enter;
    }

    void SetClocks(const StreamRec& r)
    {
        ARM9Timestamp = r.ts9;
        ARM7Timestamp = r.ts7;
        CurCPU = r.cpu;
    }

protected:
    u32 Answer() const override { return J.answer; }

private:
    void BusWrite(const StreamRec& r)
    {
        switch (r.c << 8 | r.b)
        {
        case 0 << 8 | 8: ARM9Write8(r.a, r.d); return;
        case 0 << 8 | 16: ARM9Write16(r.a, r.d); return;
        case 0 << 8 | 32: ARM9Write32(r.a, r.d); return;
        case 1 << 8 | 8: ARM7Write8(r.a, r.d); return;
        case 1 << 8 | 16: ARM7Write16(r.a, r.d); return;
        case 1 << 8 | 32: ARM7Write32(r.a, r.d); return;
        }
        Differ("bad bus access record", &r, nullptr);
    }
};

// Takes the records from here on that are at `depth` or deeper.
void Follow(int depth)
{
    while (const StreamRec* r = J.Peek())
    {
        if (r->depth < depth) return;
        if (r->from == J.device && r->to != J.device) Differ("the device did not make this call", r, nullptr);
        if (r->to != J.device)
        {
            J.nds->Environment(J.Take());
            continue;
        }
        // A call into the device, from the stream.
        StreamRec call = *r;
        std::vector<u8>& open = J.nds->Stack.open;
        std::vector<u8> before = open;
        open.resize(call.depth, call.from);
        if (J.running == 0) J.nds->SetClocks(call);
        J.driving = true;
        J.nds->Drive(call);
        if (J.driving) Differ("the call made no record", &call, nullptr);
        open = before;
        // What else happened inside it: everything by or into the device has
        // been matched already.
        while (J.Peek() && J.next.depth > call.depth && !Own(J.next)) J.Take();
    }
}

bool OnEnter(Kind kind, Tag to, u32 a, u32 b, u32 c, u32 d)
{
    CallStack& stack = J.nds->Stack;
    StreamRec got = stack.Record(*J.nds, kind, to, a, b, c, d);
    stack.open.push_back(to);

    Frame f {Own(got), false, {}};
    bool driven = J.driving;
    J.driving = false;
    if (f.own)
    {
        // Records of the conductor's own calls come from running it.
        while (J.Peek() && !Own(J.next)) J.Take();
        if (!J.Peek()) Differ("the stream ends here", nullptr, &got);
        StreamRec want = J.Take();
        f.want = want;
        if (driven) got.from = want.from;   // the caller is not in the join
        if (Returns(got.kind)) got.d = want.d;
        if (memcmp(&want, &got, sizeof(got))) Differ("another call, or other arguments", &want, &got);
        J.answer = want.d;
        (got.to == J.device ? J.in : J.out)++;
        f.skip = got.to != J.device && got.to != Tag_Sched && got.to != Tag_IRQ && got.to != Tag_CPU;
        if (!f.skip) J.running++;
    }
    J.frames.push_back(f);
    return f.skip;
}

void OnLeave()
{
    Frame f = J.frames.back();
    CallStack& stack = J.nds->Stack;
    if (f.own && !f.skip) J.running--;
    // What the call that did not run caused, including calls back in.
    if (f.skip) Follow(f.want.depth + 1);
    J.frames.pop_back();
    stack.open.pop_back();
}

void OnResult(u32 value)
{
    const Frame& f = J.frames.back();
    if (f.own && value != f.want.d)
    {
        StreamRec got = f.want;
        got.d = value;
        Differ("another value returned", &f.want, &got);
    }
}

bool Open(const std::string& path, std::string& err)
{
    J.file = fopen(path.c_str(), "rb");
    if (!J.file) { err = "cannot read stream " + path; return false; }
    static char iobuf[1 << 20];
    setvbuf(J.file, iobuf, _IOFBF, sizeof(iobuf));
    long size = fseek(J.file, 0, SEEK_END) ? -1 : ftell(J.file);
    rewind(J.file);
    std::string names = StreamNames();
    StreamHeader h;
    std::string found(names.size(), 0);
    if (fread(&h, sizeof(h), 1, J.file) != 1 || memcmp(h.magic, "RCSTRM01", 8) || h.recordSize != sizeof(StreamRec) ||
        h.namesSize != names.size() || fread(&found[0], 1, found.size(), J.file) != found.size() || found != names ||
        (size - sizeof(h) - names.size()) % sizeof(StreamRec))
    {
        err = "not a stream from this build, or cut short: " + path;
        return false;
    }
    J.frame = h.frame;
    std::vector<std::string>* list = &J.kinds;
    std::string word;
    for (char c : names)
    {
        if (c != ' ' && c != '\n') { word += c; continue; }
        list->push_back(word);
        word.clear();
        if (c == '\n') list = &J.tags;
    }
    return true;
}

} // namespace

int CmdJoin(const Options& o)
{
    Tag device;
    if (o.device == "timers") device = Tag_Timer;
    else if (o.device == "dma") device = Tag_DMA;
    else if (o.device == "sound") device = Tag_SPU;
    else { fprintf(stderr, "refcore: join needs --device timers, dma or sound\n"); return 2; }
    if (o.stream.empty()) { fprintf(stderr, "refcore: join needs --stream FILE\n"); return 2; }
    std::string err;
    if (!Open(o.stream, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }

    Config cfg = o.cfg;
    cfg.makeConsole = [](NDSArgs&& args) -> std::unique_ptr<NDS> { return std::make_unique<JoinNDS>(std::move(args)); };
    Machine m;
    if (!m.Setup(cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
    J.nds = static_cast<JoinNDS*>(&m.Nds());
    J.device = device;
    J.nds->Poison(device);
    NDS::Current = J.nds;

    refcore_hooks::Enter = OnEnter;
    refcore_hooks::Leave = OnLeave;
    refcore_hooks::Result = OnResult;
    u64 first = J.frame;
    Follow(0);
    refcore_hooks::Enter = nullptr;

    if (ferror(J.file) || !feof(J.file)) { fprintf(stderr, "refcore: cannot read all of %s\n", o.stream.c_str()); return 1; }
    printf("join %s: %" PRIu64 " frames, %" PRIu64 " records, ", o.device.c_str(), J.frame - first, J.taken);
    printf("%" PRIu64 " calls into the device and %" PRIu64 " by it as recorded\n", J.in, J.out);
    return 0;
}

#endif
}
