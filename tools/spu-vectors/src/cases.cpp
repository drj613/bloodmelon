// SPDX-License-Identifier: GPL-3.0-or-later
// `cases`: seeded register sequences on a freshly reset console, for what
// recordings of games do not reach. The sound unit runs by its own event; no
// CPU runs. Coverage is counted from the reference's state around each mix.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <utility>

#include "Args.h"
#include "NDS.h"
#include "machine.h"
#include "vectors.h"

using namespace melonDS;
using namespace refcore_hooks;

namespace spuvec
{
namespace
{

struct Channel
{
    u32 cnt, src;
    u16 reload;
    u32 loop, len;
    u8 volume, shift, pan, keyon;
    u32 timer;
    s32 pos;
    s16 prev[3], cur;
    u16 noise;
    s32 adpcmVal, adpcmIndex, adpcmValLoop, adpcmIndexLoop;
    u8 adpcmByte;
    u32 readPos, writePos, readOffset, level, fifo[8];
};

struct Capture
{
    u8 cnt;
    u32 dst;
    u16 reload;
    u32 len, timer;
    s32 pos;
    u32 readPos, writePos, writeOffset, level, fifo[4];
};

struct Unit
{
    u16 cnt;
    u8 masterVolume;
    u16 bias;
    s16 last[2];
    u32 mixInterval, mute;
    Channel ch[16];
    Capture cap[2];
};

// The fields of the savestate section, in the order SPU::DoSavestate writes them.
template <typename F> void Fields(Unit& u, F field)
{
    field(u.cnt); field(u.masterVolume); field(u.bias); field(u.last); field(u.mixInterval); field(u.mute);
    for (Channel& c : u.ch)
    {
        field(c.cnt); field(c.src); field(c.reload); field(c.loop); field(c.len);
        field(c.volume); field(c.shift); field(c.pan); field(c.keyon);
        field(c.timer); field(c.pos); field(c.prev); field(c.cur); field(c.noise);
        field(c.adpcmVal); field(c.adpcmIndex); field(c.adpcmValLoop); field(c.adpcmIndexLoop); field(c.adpcmByte);
        field(c.readPos); field(c.writePos); field(c.readOffset); field(c.level); field(c.fifo);
    }
    for (Capture& c : u.cap)
    {
        field(c.cnt); field(c.dst); field(c.reload); field(c.len); field(c.timer); field(c.pos);
        field(c.readPos); field(c.writePos); field(c.writeOffset); field(c.level); field(c.fifo);
    }
}

Unit Parse(const std::vector<u8>& state)
{
    Unit u {};
    size_t at = 0;
    Fields(u, [&](auto& v) { memcpy(&v, &state[at], sizeof(v)); at += sizeof(v); });
    if (at != state.size()) { fprintf(stderr, "spuvec: the sound section holds %zu bytes, not %zu\n", state.size(), at); exit(1); }
    return u;
}

std::vector<u8> Pack(Unit u)
{
    std::vector<u8> state;
    Fields(u, [&](auto& v) { state.insert(state.end(), (const u8*)&v, (const u8*)&v + sizeof(v)); });
    return state;
}

const char* kFormats[] = {"PCM8", "PCM16", "ADPCM", "PSG", "noise"};

int Format(const Channel& c, int num)
{
    int f = (c.cnt >> 29) & 3;
    if (f < 3) return f;
    return num >= 14 ? 4 : num >= 8 ? 3 : -1;
}

constexpr u32 kChannel = 0x04000400, kRegistersEnd = 0x04000520;
constexpr u32 kCnt = 0x04000500, kBias = 0x04000504, kCapCnt = 0x04000508;
constexpr u32 kCapDst = 0x04000510, kCapLen = 0x04000514;
constexpr u32 kPowCnt2 = 0x04000304;

struct Coverage
{
    std::map<std::string, u64> counts;

    Coverage()
    {
        for (int f = 0; f < 5; f++)
        {
            std::string n = kFormats[f];
            for (int mode = 0; mode < 4; mode++) counts["sample " + n + " repeat " + std::to_string(mode)];
            counts["key-on " + n];
            counts["several samples in a mix " + n];
        }
        for (int f = 0; f < 3; f++)
        {
            std::string n = kFormats[f];
            counts["loop wrap " + n];
            counts["one-shot end " + n];
            counts["past the end in manual mode " + n];
            counts["too short, not run " + n];
            counts["total length exactly 16 " + n];
            counts["FIFO refill " + n];
        }
        for (const char* n : {"format 3 on channel 0-7", "ADPCM header", "ADPCM loop state taken", "ADPCM loop restored",
                              "ADPCM index at 0", "ADPCM index at 88", "ADPCM value at +7FFF", "ADPCM value at -7FFF",
                              "noise high", "noise low", "volume 128", "volume 0", "pan 128", "pan 0", "hold bit",
                              "divider 0", "divider 1", "divider 2", "divider 3", "timer reload 0", "timer reload FFFF",
                              "loop point 0", "loop point 3FFFC", "length 0 with a loop", "source in sound registers",
                              "source below 0x4000", "FIFO read past the FIFO", "restart while playing",
                              "stopped by a write", "master off", "muted", "master volume 128", "bias 0", "bias 3FF",
                              "sample at +7FFF", "sample at -8000", "capture into memory a channel plays",
                              "capture into sound registers", "capture FIFO spill", "capture FIFO spill moves the read position",
                              "audio ring full"})
            counts[n];
        for (int d = 0; d < 8; d++) counts["PSG duty " + std::to_string(d)];
        for (int i = 0; i < 4; i++)
        {
            counts["left output select " + std::to_string(i)];
            counts["right output select " + std::to_string(i)];
            counts["channel 1/3 routed out, bits 12-13 " + std::to_string(i)];
        }
        for (int u = 0; u < 2; u++)
        {
            std::string n = "capture " + std::to_string(u) + " ";
            for (const char* k : {"8-bit loop", "8-bit one-shot", "16-bit loop", "16-bit one-shot", "add bit", "source bit",
                                  "one-shot stop", "wrap", "memory write", "length 4", "started", "timer set by a channel"})
                counts[n + k];
        }
        for (const char* w : {"8", "16", "32"}) counts[std::string("register read ") + w + " bits"];
    }

    void Hit(const std::string& name)
    {
        auto it = counts.find(name);
        if (it == counts.end()) { fprintf(stderr, "spuvec: no counter named %s\n", name.c_str()); exit(1); }
        it->second++;
    }

    void Mix(const Unit& a, const Unit& b)
    {
        if (!(a.cnt & 0x8000)) { Hit("master off"); return; }
        if (a.mute) Hit("muted");
        if (b.masterVolume == 128) Hit("master volume 128");
        if (b.bias == 0) Hit("bias 0");
        if (b.bias == 0x3FF) Hit("bias 3FF");
        if (!b.mute && (b.last[0] == 32767 || b.last[1] == 32767)) Hit("sample at +7FFF");
        if (!b.mute && (b.last[0] == -32768 || b.last[1] == -32768)) Hit("sample at -8000");
        Hit("left output select " + std::to_string((b.cnt >> 8) & 3));
        Hit("right output select " + std::to_string((b.cnt >> 10) & 3));
        Hit("channel 1/3 routed out, bits 12-13 " + std::to_string((a.cnt >> 12) & 3));

        for (int n = 0; n < 16; n++)
        {
            const Channel& x = a.ch[n];
            const Channel& y = b.ch[n];
            if (!(x.cnt & (1u << 31))) continue;
            int f = Format(x, n);
            if (f < 0) { Hit("format 3 on channel 0-7"); continue; }
            std::string name = kFormats[f];
            if (f < 3 && x.len + x.loop < 16) { Hit("too short, not run " + name); continue; }
            if (x.volume == 128) Hit("volume 128");
            if (x.volume == 0) Hit("volume 0");
            if (x.pan == 128) Hit("pan 128");
            if (x.pan == 0) Hit("pan 0");
            if (x.cnt & 0x8000) Hit("hold bit");
            const int divider = (x.cnt >> 8) & 3;
            Hit("divider " + std::to_string(divider));
            if (x.reload == 0) Hit("timer reload 0");
            if (x.reload == 0xFFFF) Hit("timer reload FFFF");

            s32 pos = x.pos;
            u32 readOffset = x.readOffset;
            if (x.keyon)
            {
                Hit("key-on " + name);
                pos = f >= 3 ? -1 : -3;
                readOffset = 0;
            }
            const bool stopped = !(y.cnt & (1u << 31));
            const int mode = (x.cnt >> 27) & 3;
            const s64 end = f == 0 ? x.loop + x.len : f == 1 ? (x.loop + x.len) / 2 : (s64)(x.loop + x.len) * 2;
            const bool fetched = y.pos != pos || (f >= 3 && y.cur != x.cur);
            if (fetched) Hit("sample " + name + " repeat " + std::to_string(mode));
            // 512 timer ticks a mix: the overflow and one more period beyond it.
            if ((x.keyon ? x.reload : x.timer) + 512 >= 0x20000 - x.reload) Hit("several samples in a mix " + name);
            if (f == 3) Hit("PSG duty " + std::to_string((x.cnt >> 24) & 7));
            if (f == 4 && fetched) Hit(y.cur < 0 ? "noise low" : "noise high");
            if (f >= 3) continue;

            if (x.len + x.loop == 16) Hit("total length exactly 16 " + name);
            if (x.loop == 0) Hit("loop point 0");
            if (x.loop == 0x3FFFC) Hit("loop point 3FFFC");
            if (x.len == 0) Hit("length 0 with a loop");
            if (x.src >= kChannel && x.src < kRegistersEnd) Hit("source in sound registers");
            if (x.src < 0x4000) Hit("source below 0x4000");
            if (stopped) Hit("one-shot end " + name);
            else if (y.pos < pos) Hit("loop wrap " + name);
            if (mode == 0 && y.pos >= end) Hit("past the end in manual mode " + name);
            if (y.readOffset != readOffset) Hit("FIFO refill " + name);
            if (f == 1 && x.readPos + 2 > 32 && y.readPos != x.readPos) Hit("FIFO read past the FIFO");
            if (f == 2)
            {
                if (pos < 0 && y.pos >= 0) Hit("ADPCM header");
                if (pos < (s32)(x.loop * 2) && y.pos >= (s32)(x.loop * 2) && x.loop) Hit("ADPCM loop state taken");
                if (y.pos < pos && !stopped) Hit("ADPCM loop restored");
                if (y.adpcmIndex == 0) Hit("ADPCM index at 0");
                if (y.adpcmIndex == 88) Hit("ADPCM index at 88");
                if (y.adpcmVal == 0x7FFF) Hit("ADPCM value at +7FFF");
                if (y.adpcmVal == -0x7FFF) Hit("ADPCM value at -7FFF");
            }
        }

        for (int u = 0; u < 2; u++)
        {
            const Capture& x = a.cap[u];
            const Capture& y = b.cap[u];
            if (!(x.cnt & 0x80)) continue;
            std::string name = "capture " + std::to_string(u) + " ";
            Hit(name + (x.cnt & 8 ? "8-bit " : "16-bit ") + (x.cnt & 4 ? "one-shot" : "loop"));
            if (x.cnt & 1) Hit(name + "add bit");
            if (x.cnt & 2) Hit(name + "source bit");
            if (!(y.cnt & 0x80)) Hit(name + "one-shot stop");
            else if (y.pos < x.pos) Hit(name + "wrap");
            if (y.writeOffset != x.writeOffset || y.readPos != x.readPos) Hit(name + "memory write");
            if (x.len == 4) Hit(name + "length 4");
            if (!(x.cnt & 8) && (x.writePos & 1) && y.writePos < x.writePos)
            {
                Hit("capture FIFO spill");
                if (y.readPos != x.readPos) Hit("capture FIFO spill moves the read position");
            }
            if (x.dst >= kChannel && x.dst < kRegistersEnd) Hit("capture into sound registers");
            for (const Channel& c : a.ch)
                if ((c.cnt & (1u << 31)) && x.dst < c.src + c.loop + c.len && c.src < x.dst + x.len)
                {
                    Hit("capture into memory a channel plays");
                    break;
                }
        }
    }
};

class CaseNDS : public refcore::StreamNDS
{
public:
    using StreamNDS::StreamNDS;

    void Write(u32 addr, u32 val, int width)
    {
        CurCPU = 1;
        Stack.inTurn = true;
        if (width == 8) ARM7Write8(addr, val);
        else if (width == 16) ARM7Write16(addr, val);
        else ARM7Write32(addr, val);
        Stack.inTurn = false;
    }

    void Read(u32 addr, int width)
    {
        CurCPU = 1;
        Stack.inTurn = true;
        if (width == 8) ARM7Read8(addr);
        else if (width == 16) ARM7Read16(addr);
        else ARM7Read32(addr);
        Stack.inTurn = false;
    }

    // What RunSystem does for the sound event when it is due.
    void Fire()
    {
        SchedListMask &= ~(1 << Event_SPU);
        SchedEvent& evt = SchedList[Event_SPU];
        CurCPU = 1;
        Call call(Kind_Fire, Tag_SPU, Event_SPU, evt.FuncID, evt.Param);
        evt.Funcs[evt.FuncID](evt.That, evt.Param);
    }

    u8* Ram() { return MainRAM; }
    u8* Wram() { return ARM7WRAM; }
};

struct Generator
{
    Writer& writer;
    Coverage& coverage;
    std::mt19937_64 rng;
    std::unique_ptr<CaseNDS> nds;
    Recorder recorder;
    std::vector<s16> audio;
    u64 frame = 0;
    int mixes = 0;
    // Set by the one case that wants the capture FIFO to spill.
    bool spill = false;

    u32 Random(u32 n) { return rng() % n; }
    template <typename T> T Pick(std::initializer_list<T> list) { return *(list.begin() + Random(list.size())); }

    void Begin(const std::string& name, u64 seed, void (*load)(NDS&))
    {
        rng.seed(seed);
        NDSArgs args;
        args.JIT = std::nullopt;
        nds = std::make_unique<CaseNDS>(std::move(args));
        NDS::Current = nds.get();
        refcore::ClockSource = nds.get();
        nds->Reset();
        for (u32 i = 0; i < 0x400000; i += 8) { u64 v = rng(); memcpy(nds->Ram() + i, &v, 8); }
        for (u32 i = 0; i < 0x10000; i += 8) { u64 v = rng(); memcpy(nds->Wram() + i, &v, 8); }
        if (load) load(*nds);
        writer.Case(name);
        writer.State(*nds);
        frame = 0;
        mixes = 0;
        spill = false;
        recorder.Attach(*nds);
        Write(kPowCnt2, 1, 16);
        Write(kCnt, 0x807F, 16);
        Write(kBias, 0x200, 16);
    }

    void End()
    {
        Frame();
        recorder.Detach();
        nds.reset();
    }

    void Write(u32 addr, u32 val, int width = 32) { nds->Write(addr, val, width); }

    void Read(u32 addr, int width)
    {
        nds->Read(addr, width);
        coverage.Hit("register read " + std::to_string(width) + " bits");
    }

    // Ends a frame: the reference resamples what is buffered, and the host takes it.
    void Frame()
    {
        nds->SPU.BufferAudio();
        audio.resize(nds->SPU.GetOutputSize() * 2);
        if (audio.size() / 2 >= 2047) coverage.Hit("audio ring full");
        if (!audio.empty()) audio.resize(nds->SPU.ReadOutput(audio.data(), audio.size() / 2) * 2);
        recorder.EndFrame(frame++);
        writer.Records(recorder.kept);
        writer.Audio(audio);
        writer.State(*nds);
    }

    // A channel in mode 0 whose length drops below what it has read makes the
    // reference read 2^30 words, which only the "shortened" case does. A 16-bit
    // capture FIFO at an odd position reads words chosen by its sample, some of
    // them host pointers. Both are stopped before they get there, and so is a
    // capture that can write the capture registers while a position is odd,
    // since it can turn the other unit into that case between two mixes.
    void Guard(const Unit& u)
    {
        for (int n = 0; n < 16; n++)
        {
            const Channel& c = u.ch[n];
            if ((c.cnt & (1u << 31)) && !c.keyon && Format(c, n) >= 0 && Format(c, n) < 3
                && ((c.cnt >> 27) & 3) == 0 && c.readOffset > c.loop + c.len)
                Write(kChannel + n * 16 + 3, 0, 8);
        }
        bool oddPosition = false;
        for (const Capture& c : u.cap) oddPosition |= (c.cnt & 0x80) && (c.writePos & 1);
        for (int i = 0; i < 2; i++)
        {
            const Capture& c = u.cap[i];
            if (!(c.cnt & 0x80)) continue;
            const bool odd = !(c.cnt & 8) && (c.writePos & 1) && !spill;
            const bool intoCapture = c.dst >= kChannel && c.dst < kRegistersEnd && c.dst + c.len > kCapCnt;
            if (odd || (intoCapture && oddPosition)) Write(kCapCnt + i, 0, 8);
        }
    }

    void Mix(int count = 1)
    {
        for (int i = 0; i < count; i++)
        {
            Guard(Parse(SoundState(*nds)));
            Unit before = Parse(SoundState(*nds));
            nds->Fire();
            coverage.Mix(before, Parse(SoundState(*nds)));
            if (++mixes % 16 == 0)
            {
                writer.Records(recorder.kept);
                writer.State(*nds);
            }
            if (mixes % 547 == 0) Frame();
        }
    }

    u32 RamAddr() { return 0x02000000 + Random(0x3F0000 / 4) * 4; }

    // A source for samples: mostly RAM, sometimes anything else.
    u32 Source()
    {
        switch (Random(16))
        {
        case 0: return 0x03800000 + Random(0x3000) * 4;
        case 1: return kChannel + Random(64) * 4;
        case 2: return Pick<u32>({0, 0x100, 0x3FF0, 0x4000});
        case 3: return Pick<u32>({0x01000000, 0x05000000, 0x06000000, 0x08000000, 0x07FFFFF0});
        default: return RamAddr() + Random(4);
        }
    }

    u32 Reload()
    {
        switch (Random(8))
        {
        case 0: return Pick<u32>({0, 1, 0x8000, 0xFFFE, 0xFFFF});
        case 1: return 0xFE00;                       // one sample a mix
        case 2: return 0xFF00 + Random(0x100);       // several
        case 3: return Random(0x10000);
        default: return 0xF800 + Random(0x800);
        }
    }

    u32 Control(int format, int repeat)
    {
        u32 volume = Random(4) == 0 ? Pick<u32>({0, 126, 127}) : Random(128);
        u32 pan = Random(4) == 0 ? Pick<u32>({0, 64, 127}) : Random(128);
        return volume | Random(4) << 8 | (Random(4) == 0) << 15 | pan << 16 | Random(8) << 24
               | (u32)repeat << 27 | (u32)format << 29 | 1u << 31;
    }

    void Play(int n, u32 cnt, u32 src, u32 reload, u32 loopWords, u32 lengthWords)
    {
        u32 base = kChannel + n * 16;
        Write(base + 4, src);
        Write(base + 8, reload | loopWords << 16);
        Write(base + 12, lengthWords);
        Write(base, cnt);
    }

    void RandomChannel(int n, int format, int repeat)
    {
        u32 loop = Random(4) == 0 ? 0 : Random(12);
        u32 length = Random(4) == 0 ? Random(5) : Random(20);
        Play(n, Control(format, repeat), RamAddr(), Reload(), loop, length);
    }

    void Stop(int n) { Write(kChannel + n * 16 + 3, 0, 8); coverage.Hit("stopped by a write"); }

    void CaptureStart(int u, u32 control, u32 dst, u32 words, u32 reload)
    {
        const int source = u ? 3 : 1;
        Write(kChannel + source * 16 + 8, reload, 16);
        coverage.Hit("capture " + std::to_string(u) + " timer set by a channel");
        Write(kCapDst + u * 8, dst);
        Write(kCapLen + u * 8, words, Random(2) ? 16 : 32);
        Write(kCapCnt + u, 0, 8);
        Write(kCapCnt + u, control | 0x80, 8);
        coverage.Hit("capture " + std::to_string(u) + " started");
    }

    // One register write of a random width, value and place, within what the
    // reference survives.
    void Scribble()
    {
        const int width = Pick<int>({8, 16, 32});
        u32 addr = kChannel + (Random(8) ? Random(0x100) : 0x100 + Random(0x20));
        addr &= ~(width / 8 - 1u);
        u32 val = rng();
        const u32 channelReg = addr & 0xF;
        if (addr < kCnt)
        {
            if (channelReg == 4) val = Source();
            else if (channelReg == 8 && width == 32) val = Reload() | Random(12) << 16;
            else if (channelReg == 8) val = Reload();
            else if (channelReg == 12 && width == 32) val = Random(24);
            else if (channelReg == 12 && width == 16) val = Random(24);
            else if (channelReg == 14) val = Random(8) ? 0 : Random(3);
        }
        else if ((addr & ~7u) == kCapDst || (addr & ~7u) == kCapDst + 8)
        {
            if ((addr & 7) == 0) val = Random(8) ? RamAddr() : Random(2) ? 0x01000000 : kChannel + Random(32) * 4;
            else val = Random(16);
        }
        if (width == 8) val &= 0xFF;
        if (width == 16) val &= 0xFFFF;
        Write(addr, val, width);
    }
};

void Formats(Generator& g)
{
    for (int round = 0; round < 24; round++)
    {
        const int repeat = round % 4;
        for (int n = 0; n < 8; n++) g.RandomChannel(n, (n + round / 4) % 3, repeat);
        for (int n = 8; n < 16; n++) g.RandomChannel(n, 3, repeat);
        g.RandomChannel(g.Random(8), 3, repeat);
        g.Mix(60);
        for (int i = 0; i < 6; i++) { g.Stop(g.Random(16)); g.Mix(2); }
    }
}

void Lengths(Generator& g)
{
    // Loop point and length in words, with the channel running long enough to
    // reach the end several times.
    const u32 pairs[][2] = {{0, 0}, {0, 3}, {3, 0}, {1, 2}, {0, 4}, {4, 0}, {2, 2}, {0, 5}, {1, 3}, {5, 0}, {4, 1},
                            {0, 8}, {7, 1}, {1, 7}, {8, 0}, {0, 9}, {3, 6}, {0, 12}};
    int i = 0;
    for (const auto& p : pairs)
        for (int repeat = 0; repeat < 4; repeat++, i++)
        {
            for (int format = 0; format < 3; format++)
                g.Play(format, g.Control(format, repeat), g.RamAddr(), 0xFF40 + g.Random(0x80), p[0], p[1]);
            g.Mix(24);
        }
    // The longest loop point and length the registers hold.
    for (int format = 0; format < 3; format++)
        g.Play(format, g.Control(format, 1), 0x02000000, 0, 0xFFFF, 0);
    for (int format = 0; format < 3; format++)
        g.Play(4 + format, g.Control(format, 2), 0x02000000, 0xFF00, 0, 0x1FFFFF);
    g.Play(7, g.Control(1, 1), 0x02000000, 0xFC00, 0xFFFF, 0);
    // Each half of the length by itself. The register holds 21 bits.
    g.Write(kChannel + 7 * 16 + 12, 0x1234, 16);
    g.Write(kChannel + 7 * 16 + 14, 0xFFFF, 16);
    g.Mix(400);
}

void Starts(Generator& g)
{
    for (int k = 0; k < 120; k++)
    {
        const int format = k % 3, n = g.Random(8);
        const u32 reload = k % 2 ? 0xFE00 : 0xFFC0 + g.Random(0x40);
        g.Play(n, g.Control(format, k % 4), g.RamAddr() + k % 4, reload, k % 5, 4 + k % 7);
        g.Mix(1 + k % 40);
        switch (k % 6)
        {
        case 0: g.Stop(n); g.Mix(2); g.Write(kChannel + n * 16 + 3, 0x80 | format << 5, 8); break;
        case 1: g.Stop(n); g.coverage.Hit("restart while playing"); g.Write(kChannel + n * 16, g.Control(format, k % 4)); break;
        case 2: g.Write(kChannel + n * 16 + 2, 0, 16); g.Write(kChannel + n * 16 + 2, 0x8800 | format << 13, 16); break;
        case 3: g.Stop(n); break;
        // Key-on latches until the channel next runs, so a stop before that keeps it.
        case 4: g.Stop(n); g.Write(kChannel + n * 16, g.Control(format, k % 4)); g.Stop(n); g.Mix(3); break;
        default: break;
        }
        g.Mix(1 + g.Random(8));
    }
}

void Mixing(Generator& g)
{
    for (int n = 0; n < 16; n++) g.RandomChannel(n, n < 8 ? n % 3 : 3, 1);
    for (int i = 0; i < 2000; i++)
    {
        const int n = g.Random(16);
        u32 base = kChannel + n * 16;
        switch (g.Random(4))
        {
        case 0: g.Write(base, g.rng() & 0xFF, 8); break;
        case 1: g.Write(base + 1, g.rng() & 0xFF, 8); break;
        case 2: g.Write(base + 2, g.rng() & 0xFF, 8); break;
        default: g.Write(base, g.rng() & 0xFFFF, 16); break;
        }
        if (i % 97 == 0) g.RandomChannel(n, n < 8 ? g.Random(3) : 3, 1);
        g.Mix();
    }
    // Every channel at full scale the same way, to clamp the output.
    for (int i = 0; i < 16; i++)
        g.Play(i, 127 | 64 << 16 | 3u << 29 | 7 << 24 | 1u << 31, 0, 0xFF00, 0, 0);
    for (int n = 8; n < 14; n++) g.Write(kChannel + n * 16, 127 | 64 << 16 | 3u << 29 | 6 << 24 | 1u << 31);
    g.Mix(40);
    for (int n = 8; n < 14; n++) g.Write(kChannel + n * 16 + 3, 0x60, 8), g.Write(kChannel + n * 16 + 3, 0xE0, 8);
    g.Mix(40);
}

void Timers(Generator& g)
{
    const u32 reloads[] = {0, 1, 0x7FFF, 0x8000, 0xF000, 0xFDFF, 0xFE00, 0xFE01, 0xFFF0, 0xFFFE, 0xFFFF};
    for (u32 reload : reloads)
    {
        for (int format = 0; format < 3; format++)
            g.Play(format, g.Control(format, 1), g.RamAddr(), reload, 2, 8);
        g.Play(9, g.Control(3, 1), 0, reload, 0, 0);
        g.Play(15, g.Control(3, 1), 0, reload, 0, 0);
        g.Mix(reload == 0 ? 300 : 40);
        for (int i = 0; i < 20; i++)
        {
            const int n = g.Pick<int>({0, 1, 2, 9, 15});
            if (i % 2) g.Write(kChannel + n * 16 + 8, g.Reload(), 16);
            else g.Write(kChannel + n * 16 + 8, g.Reload() | g.Random(8) << 16);
            g.Write(kChannel + n * 16 + 8, g.rng() & 0xFF, 8);   // ignored
            g.Mix(3);
        }
    }
}

void Captures(Generator& g)
{
    for (int i = 0; i < 4; i++) g.RandomChannel(i, i % 3, 1);
    for (int n = 4; n < 8; n++) g.RandomChannel(n, n % 3, 1);
    const u32 lengths[] = {0, 1, 2, 3, 4, 5, 8, 16, 33};
    for (int i = 0; i < 400; i++)
    {
        const int u = i % 2;
        const u32 control = i / 2 % 16;
        const u32 words = i % 7 == 0 ? g.Random(200) : lengths[g.Random(9)];
        const u32 dst = i % 11 == 0 ? 0x01000000 : g.RamAddr() + g.Random(4);
        g.CaptureStart(u, control, dst, words, g.Pick<u32>({0xFE00, 0xFF00, 0xFFC0, 0xFFF0, 0xF800}));
        g.Mix(2 + g.Random(60));
        switch (g.Random(8))
        {
        case 0: g.Write(kCapLen + u * 8, lengths[g.Random(9)], 16); break;
        case 1: g.Write(kCapCnt + u, 0, 8); break;
        case 2: g.Write(kCapCnt + u, 0x80 | g.Random(16), 8); break;
        case 3: g.Write(kCapCnt, g.rng() & 0x8F8F, 16); break;
        case 4: g.Write(kCapCnt, g.rng() & 0x8F8F); break;
        case 5: g.Write(kCapDst + u * 8, g.RamAddr()); break;
        case 6: g.RandomChannel(g.Random(4), g.Random(3), 1); break;
        default: break;
        }
        g.Mix(1 + g.Random(8));
    }
}

void Routing(Generator& g)
{
    for (int i = 0; i < 256; i++)
    {
        if (i % 16 == 0)
            for (int n = 0; n < 4; n++) g.RandomChannel(n, (n + i / 16) % 3, 1);
        for (int n = 4; i % 64 == 0 && n < 8; n++) g.RandomChannel(n, n % 3, 1);
        g.Write(kCnt, 0x8000 | i << 8 | g.Random(128), 16);
        g.CaptureStart(i % 2, i / 2 % 2 ? 8 : 0, g.RamAddr(), 8, 0xFF00);
        g.Mix(4);
        g.Write(kChannel + 16 + 2, g.Random(128), 8);
        g.Write(kChannel + 48 + 2, g.Random(128), 8);
        g.Mix(2);
    }
}

// Channel 0 plays `words` at full volume, hard left, one sample a mix, and
// capture 0 records the left mix. A 16-bit capture started two mixes later at
// the same rate records `words` unchanged. So a flush writes chosen values to
// chosen places.
void CaptureWords(Generator& g, u32 control, u32 dst, u32 length, const std::vector<u32>& words, u32 reload = 0xFE00)
{
    const u32 source = 0x023F8000;
    g.Write(kCapCnt, 0, 16);
    g.Write(kChannel + 3, 0, 8);
    memcpy(g.nds->Ram() + (source - 0x02000000), words.data(), words.size() * 4);
    g.Play(0, 127 | 1u << 27 | 1u << 29 | 1u << 31, source, 0xFE00, 0, words.size());
    g.Mix(2);
    g.CaptureStart(0, control, dst, length, reload);
}

// Captures that write the sound unit's own registers and POWCNT2. A flush reads
// its unit's fields again after each word, and the mixer reads what captures
// write in the same mix.
void CaptureIntoRegisters(Generator& g)
{
    for (int n = 0; n < 16; n++) g.Write(kChannel + n * 16, 0);
    g.Write(kCnt, 0x807F, 16);
    g.Write(kCapDst + 8, 0x02380000);
    g.Write(kCapLen + 8, 8, 16);

    // A flush that shortens its own length.
    CaptureWords(g, 0, kCapLen, 16, {1, 0x11111111, 0x22222222, 0x33333333});
    g.Mix(8);
    g.Frame();
    // A flush that stops and restarts its own unit: word 0 stops it, word 2 is
    // a destination that brings word 3 back to the control register.
    CaptureWords(g, 0, kCapCnt, 16, {0, 0, kCapCnt - 12, 0x80});
    g.Mix(8);
    g.Frame();

    // The format bit written in the middle of a mix. The mix's sample and its
    // size stay as they were.
    CaptureWords(g, 0, kCapCnt, 1, std::vector<u32>(4, 0x00880088), 0xFFE0);
    g.Mix(3);
    g.Frame();

    // Capture 0 starts and stops capture 1 in the mix that would run it.
    g.Write(kCapCnt, 0, 16);
    g.Write(kChannel + 48 + 8, 0xFE00, 16);
    CaptureWords(g, 0, kCapCnt, 1, {0x8080, 0x0080, 0x8080, 0x0080});
    g.Mix(24);
    g.Frame();

    // The pan of channels 1 and 3, written while the output takes them.
    for (u32 target : {1u, 3u})
    {
        const u32 cnt = 127 | 1u << 27 | 1u << 29 | 1u << 31;
        g.Play(1, cnt | 64 << 16, g.RamAddr(), 0xFE00, 0, 64);
        g.Play(3, cnt | 64 << 16, g.RamAddr(), 0xFE00, 0, 64);
        g.Write(kCnt, 0x807F | 1 << 8 | 2 << 10 | 1 << 12 | 1 << 13, 16);
        CaptureWords(g, 0, kChannel + target * 16, 1, {cnt, cnt | 100 << 16, cnt | 30 << 16, cnt | 127 << 16});
        g.Mix(24);
        g.Frame();
    }

    // Master power, written while the right side plays.
    g.Write(kCnt, 0x807F, 16);
    g.Play(8, 127 | 127 << 16 | 6u << 24 | 3u << 29 | 1u << 31, 0, 0xFF00, 0, 0);
    CaptureWords(g, 0, kPowCnt2, 1, {1, 0, 1, 0});
    g.Mix(24);
    g.Write(kCapCnt, 0, 16);
    g.Write(kPowCnt2, 1, 16);
}

void Overlap(Generator& g)
{
    for (int i = 0; i < 80; i++)
    {
        const u32 buffer = g.RamAddr() & ~0xFFu;
        const u32 words = 4 + g.Random(12);
        const u32 reload = g.Pick<u32>({0xFE00, 0xFF00, 0xFFE0});
        const int u = i % 2;
        // A tone for the mixer, and a channel that plays what capture writes.
        g.Play(4, 127 | 64 << 16 | 3u << 29 | 1u << 31, 0, 0xFF80, 0, 0);
        g.RandomChannel(5, i % 3, 1);
        g.Play(u ? 2 : 0, g.Control(i / 2 % 3, i / 8 % 4), buffer, reload, g.Random(4), words);
        g.CaptureStart(u, (i / 4 % 2 ? 8 : 0) | (i % 13 == 0 ? 4 : 0), buffer, words, reload);
        g.Mix(40 + g.Random(100));
    }
    // Capture into the sound registers themselves: what the mixer writes there
    // changes channels in the same mix.
    for (int i = 0; i < 80; i++)
    {
        for (int n = 0; n < 4; n++) g.RandomChannel(n, n % 3, 1);
        g.RandomChannel(9, 3, 1);
        const u32 dst = g.Pick<u32>({kChannel, kChannel + 0x20, kChannel + 0xF0, kChannel + 0x40, kCnt, kBias});
        const u32 words = dst == kCnt || dst == kBias ? 1 : 1 + g.Random(16);
        g.Write(kCnt, 0x807F, 16);
        g.CaptureStart(i % 2, i % 3 ? 0 : 8, dst, words, g.Pick<u32>({0xFE00, 0xFFC0}));
        g.Mix(20);
        g.Write(kCapCnt, 0, 16);
        g.Write(kCnt, 0x807F, 16);
        g.Write(kPowCnt2, 1, 16);
    }
    CaptureIntoRegisters(g);
}

void Power(Generator& g)
{
    for (int n = 0; n < 16; n++) g.RandomChannel(n, n < 8 ? n % 3 : 3, 1);
    g.CaptureStart(0, 0, g.RamAddr(), 16, 0xFF00);
    g.CaptureStart(1, 8, g.RamAddr(), 16, 0xFF00);
    const u32 biases[] = {0, 1, 0x1FF, 0x200, 0x201, 0x3FE, 0x3FF, 0xFFFF};
    for (int i = 0; i < 300; i++)
    {
        switch (g.Random(8))
        {
        case 0: g.Write(kBias, biases[g.Random(8)], g.Random(2) ? 16 : 32); break;
        case 1: g.Write(kCnt, g.rng() & 0xFFFF, 16); break;
        case 2: g.Write(kCnt, g.rng() & 0xFFFFFFFF); break;
        case 3: g.Write(kCnt, g.rng() & 0xFF, 8); break;
        case 4: g.Write(kCnt + 1, g.rng() & 0xFF, 8); break;
        case 5: g.Write(kPowCnt2, g.Random(4), 16); break;
        case 6: g.Write(kPowCnt2, g.Random(4)); break;
        default: g.Write(kCnt, 0x807F, 16); g.Write(kPowCnt2, 1, 16); break;
        }
        g.Mix(1 + g.Random(6));
        if (i % 50 == 0) g.Write(kCnt, 0x807F | 0x0F00, 16), g.Mix(3);
    }
    g.Write(kPowCnt2, 1, 16);
    g.Write(kCnt, 0x807F, 16);
    g.Write(kBias, 0, 16);
    g.Mix(20);
    g.Write(kBias, 0x3FF, 16);
    g.Mix(20);
}

// Reads of every width at every sound register address, after writes of every
// width to every address.
void Registers(Generator& g)
{
    for (int pass = 0; pass < 4; pass++)
    {
        for (int width : {8, 16, 32})
            for (u32 addr = kChannel; addr < kRegistersEnd; addr += width / 8)
            {
                u32 val = pass == 0 ? 0xFFFFFFFF : pass == 1 ? 0 : (u32)g.rng();
                if ((addr & 0xF) >= 4 && addr < kCnt && (addr & 0xF) < 8) val = g.Source();
                if (width < 32) val &= (1u << width) - 1;
                g.Write(addr, val, width);
                if (addr % 64 == 0) g.Write(kCapCnt, 0, 16);
            }
        g.Write(kCapCnt, 0x8D8A, 16);
        for (int width : {8, 16, 32})
            for (u32 addr = kChannel; addr < kRegistersEnd; addr += width / 8)
                g.Read(addr, width);
        g.Write(kCnt, 0x807F, 16);
    }
}

void Sources(Generator& g)
{
    const u32 sources[] = {0, 0x100, 0x3FE0, 0x3FF0, 0x3FFC, 0x4000, 0x01000000, 0x03000000, 0x037F8000, 0x03800000,
                           0x0380FFF0, 0x05000000, 0x06000000, 0x07000000, 0x08000000, 0x0A000000, 0x07FFFFFC,
                           kChannel, kChannel + 0x100, kCnt, 0x023FFFF0, 0xFFFFFFFF};
    for (u32 source : sources)
        for (int format = 0; format < 3; format++)
        {
            g.Play(format + 4, g.Control(format, 1), source, 0xFF00, 1, 6);
            g.RandomChannel(0, format, 1);
            g.Mix(20);
        }
}

// What the reference does where C++ leaves it undefined: unaligned and out of
// range reads of the FIFOs after a format change.
void Formatchange(Generator& g)
{
    for (int i = 0; i < 200; i++)
    {
        const int n = g.Random(8);
        g.Play(n, 127 | 64 << 16 | 1u << 27 | 1u << 31, g.RamAddr(), 0xFF00 + g.Random(0x80), g.Random(4), 8 + g.Random(8));
        g.Mix(1 + g.Random(40));
        // PCM8 to PCM16 or ADPCM, leaving the read position odd.
        g.Write(kChannel + n * 16 + 3, 0x80 | 1 << 3 | (1 + g.Random(2)) << 5, 8);
        g.Mix(1 + g.Random(40));
        g.Write(kChannel + n * 16 + 3, 0x80 | 1 << 3, 8);
        g.Mix(1 + g.Random(10));
        g.Write(kChannel + n * 16 + 3, 0x80 | 1 << 3 | 1 << 5, 8);
        g.Mix(1 + g.Random(40));
        g.Stop(n);
    }
    // The capture FIFO spills into its read position. The word it then writes
    // comes from the index the sample's high byte gives, which stays in the
    // unit for samples 0 to 7FF.
    g.spill = true;
    for (int n = 0; n < 16; n++) g.Write(kChannel + n * 16, 0);
    // Capture 1 with a value in each field, then stopped. Capture 0 reads them
    // as its words 11 to 25. Capture 1's word 13 is in the microphone's input
    // buffer, which is silent here.
    g.Write(kCnt, 0x807F, 16);
    g.Play(2, 127 | 127 << 16 | 1u << 27 | 1u << 29 | 1u << 31, g.RamAddr(), 0xFE00, 0, 16);
    g.CaptureStart(1, 0, g.RamAddr(), 9, 0xFE10);
    g.Mix(29);
    g.Write(kCapCnt + 1, 0x0E, 8);
    g.Stop(2);
    std::vector<std::pair<int, u32>> spills;
    for (u32 word = 11; word <= 25; word++) spills.push_back({0, word});
    for (int i = 0; i < 16; i++) spills.push_back({i % 2, i % 8});
    spills.push_back({1, 13});
    for (const auto& [u, level] : spills)
    {
        g.Write(kCnt, 0x807F, 16);
        g.CaptureStart(u, 8, g.RamAddr(), 64, 0xFE00);
        // Eleven bytes, then four more while the square wave rises: the next
        // sample goes to byte 15.
        g.Mix(11);
        // At volume V and divider 0 the high byte of a high sample is V - 1.
        g.Play(8, (level + 1) | (u ? 127 : 0) << 16 | 6u << 24 | 3u << 29 | 1u << 31, 0, 0xFE00, 0, 0);
        g.Mix(4);
        g.Write(kCapCnt + u, 0x80, 8);
        g.Mix();
        g.Write(kCapCnt + u, 0, 8);
        g.Stop(8);
    }
}

void Overflow(Generator& g)
{
    for (int n = 8; n < 14; n++) g.RandomChannel(n, 3, 1);
    // Frames far longer than the console's, so the output ring drops samples.
    for (int frame = 0; frame < 3; frame++)
    {
        for (int i = 0; i < 2000; i++)
        {
            g.nds->Fire();
            if (i % 64 == 0) g.RandomChannel(8 + g.Random(6), 3, 1);
        }
        g.writer.Records(g.recorder.kept);
        g.Frame();
    }
}

void Reset(Generator& g)
{
    for (int i = 0; i < 20; i++)
    {
        for (int n = 0; n < 16; n++) g.RandomChannel(n, n < 8 ? n % 3 : 3, 1);
        g.CaptureStart(0, 0, g.RamAddr(), 16, 0xFF00);
        g.CaptureStart(1, 8, g.RamAddr(), 16, 0xFF00);
        g.Mix(1 + g.Random(40));
        g.writer.Records(g.recorder.kept);
        g.recorder.Detach();
        g.nds->SPU.Reset();
        g.nds->SPU.SetBias(0x200);
        g.recorder.Attach(*g.nds);
        g.writer.Reset();
        g.writer.Bias(0x200);
        g.writer.State(*g.nds);
        g.Write(kCnt, 0x807F, 16);
        g.Write(kPowCnt2, 1, 16);
        g.Mix(3);
    }
}

void Fuzz(Generator& g)
{
    for (int round = 0; round < 40; round++)
    {
        for (int n = 0; n < 16; n++) g.RandomChannel(n, n < 8 ? g.Random(3) : 3, g.Random(4));
        for (int i = 0; i < 300; i++)
        {
            g.Scribble();
            if (g.Random(4) == 0) g.Mix(1 + g.Random(4));
        }
        g.Write(kCnt, 0x807F, 16);
        g.Write(kPowCnt2, 1, 16);
        g.Mix(100);
        g.Write(kCapCnt, 0, 16);
    }
}

// Nothing playing, and everything playing: the two ends of the cost.
void Idle(Generator& g) { g.Mix(20 * 547); }

void Busy(Generator& g)
{
    for (int n = 0; n < 16; n++)
    {
        const u32 cnt = 100 | (n % 2 ? 40u : 90u) << 16 | 6u << 24 | 1u << 27 | (u32)(n < 8 ? n % 3 : 3) << 29 | 1u << 31;
        g.Play(n, cnt, 0x02000000 + n * 0x10000, 0xFE00 - n * 16, 16, 2048);
    }
    g.CaptureStart(0, 0, 0x02200000, 512, 0xFE00);
    g.CaptureStart(1, 0, 0x02210000, 512, 0xFE00);
    g.Mix(20 * 547);
}

// Savestate fields that this console does not reach from reset: 47 kHz mixing,
// the sample history of interpolation, and an ADPCM channel about to read its
// header from byte 30 of the FIFO.
void LoadedState(NDS& nds)
{
    Unit u = Parse(SoundState(nds));
    u.mixInterval = 704;
    for (Channel& c : u.ch) c.prev[0] = 100, c.prev[1] = -200, c.prev[2] = 300;
    Channel& c = u.ch[4];
    c.cnt = 127 | 64 << 16 | 1u << 27 | 2u << 29 | 1u << 31;
    c.src = 0x02000000;
    c.reload = 0xFE00;
    c.len = 64;
    c.volume = 128;
    c.shift = 4;
    c.pan = 64;
    c.timer = 0xFFFF;
    c.pos = -1;
    c.readPos = 30;
    c.level = c.readOffset = 32;
    for (u32 i = 0; i < 8; i++) c.fifo[i] = 0x01020304 * (i + 1);
    LoadSoundState(nds, Pack(u));
}

void Loaded(Generator& g)
{
    g.Mix(20);
    for (int n = 0; n < 8; n += 2) g.RandomChannel(n, n % 3, 1);
    g.Mix(200);
}

// A channel in mode 0 whose length drops below what it has read. The next refill
// takes 2^30 words and ends at the new length. Below 0x4000 none of them is read
// from the bus.
void Shortened(Generator& g)
{
    g.Play(0, 127 | 64 << 16 | 1u << 31, 0x100, 0xFE00, 0, 32);
    g.Mix(60);
    g.Write(kChannel + 12, 4);
    for (int i = 0; i < 20; i++) g.nds->Fire();
    g.writer.Records(g.recorder.kept);
}

const struct { const char* name; void (*run)(Generator&); void (*load)(NDS&) = nullptr; } kCases[] = {
    {"formats", Formats}, {"lengths", Lengths}, {"starts", Starts}, {"mixing", Mixing}, {"timers", Timers},
    {"captures", Captures}, {"routing", Routing}, {"overlap", Overlap}, {"power", Power}, {"registers", Registers},
    {"sources", Sources}, {"format-change", Formatchange}, {"overflow", Overflow}, {"reset", Reset}, {"fuzz", Fuzz},
    {"idle", Idle}, {"busy", Busy}, {"loaded", Loaded, LoadedState}, {"shortened", Shortened},
};

}

int CmdCases(int argc, char** argv)
{
    u64 seed = 1;
    std::string out;
    for (int i = 0; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = strtoull(argv[++i], nullptr, 10);
        else if (a[0] != '-' && out.empty()) out = a;
        else
        {
            fprintf(stderr, "spuvec cases: unexpected argument %s\n", a.c_str());
            return 2;
        }
    }
    if (out.empty()) { fprintf(stderr, "spuvec cases: needs OUT\n"); return 2; }

    Writer writer;
    if (!writer.Open(out)) { fprintf(stderr, "spuvec cases: cannot write %s\n", out.c_str()); return 1; }
    Coverage coverage;
    Generator g {writer, coverage};
    u64 index = 0;
    for (const auto& c : kCases)
    {
        index++;
        g.Begin(c.name, seed * 100 + index, c.load);
        c.run(g);
        g.End();
    }
    if (!writer.Close()) { fprintf(stderr, "spuvec cases: cannot write %s\n", out.c_str()); return 1; }

    int missing = 0;
    for (const auto& [name, count] : coverage.counts)
    {
        printf("%10llu  %s\n", (unsigned long long)count, name.c_str());
        missing += count == 0;
    }
    if (missing)
    {
        fprintf(stderr, "spuvec cases: %d paths were not reached\n", missing);
        return 1;
    }
    return 0;
}

}
