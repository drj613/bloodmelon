// SPDX-License-Identifier: GPL-3.0-or-later
// `bench`: instructions the reference's sound unit needs for the calls in a
// vector file. Bus reads outside the unit are answered from the file, writes
// outside it are dropped, and the loop's own instructions are subtracted.
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "Args.h"
#include "NDS.h"
#include "machine.h"
#include "vectors.h"

using namespace melonDS;
using namespace refcore_hooks;
using refcore::StreamRec;

namespace spuvec
{
namespace
{

bool SoundRegister(u32 addr) { return (addr & ~3u) >= 0x04000400 && (addr & ~3u) < 0x04000520; }

class BenchNDS : public NDS
{
public:
    using NDS::NDS;

    const u32* reads = nullptr;

    u32 ARM7Read32(u32 addr) override
    {
        // Null while the console resets, which reads through the same function.
        if (!reads || SoundRegister(addr)) return NDS::ARM7Read32(addr);
        return *reads++;
    }

    void ARM7Write32(u32 addr, u32 val) override
    {
        if (SoundRegister(addr) || (addr & ~3u) == 0x04000304) NDS::ARM7Write32(addr, val);
    }

    void Unschedule() { SchedListMask &= ~(1 << Event_SPU); }
};

struct Step
{
    enum Op { Read, Write, Power, Fire, Frame, Reset, Bias } op;
    u32 addr, width, value;
    size_t reads;   // where this step's answers start
};

struct Script
{
    std::string name;
    std::vector<u8> state;
    std::vector<Step> steps;
    std::vector<u32> reads;
    u64 frames = 0, mixes = 0;
};

// The cases of a vector file, as the calls the unit gets.
std::vector<Script> Load(const char* path)
{
    FILE* f = fopen(path, "rb");
    char magic[8];
    if (!f || fread(magic, 8, 1, f) != 1 || memcmp(magic, "SPUVEC01", 8) != 0)
    {
        fprintf(stderr, "spuvec bench: %s is not a vector file\n", path);
        exit(1);
    }
    std::vector<Script> scripts;
    char tag[4];
    u32 length;
    std::vector<u8> data;
    bool first = false;
    while (fread(tag, 4, 1, f) == 1)
    {
        if (fread(&length, 4, 1, f) != 1) break;
        data.resize(length);
        if (length && fread(data.data(), length, 1, f) != 1)
        {
            fprintf(stderr, "spuvec bench: %s is cut short\n", path);
            exit(1);
        }
        if (!memcmp(tag, "CASE", 4)) { scripts.push_back({std::string(data.begin(), data.end())}); first = true; continue; }
        Script& s = scripts.back();
        if (!memcmp(tag, "STAT", 4) && first) { s.state = data; first = false; }
        else if (!memcmp(tag, "RSET", 4)) s.steps.push_back({Step::Reset, 0, 0, 0, 0});
        else if (!memcmp(tag, "BIAS", 4)) s.steps.push_back({Step::Bias, 0, 0, (u32)(data[0] | data[1] << 8), 0});
        else if (!memcmp(tag, "RECS", 4))
        {
            const StreamRec* r = reinterpret_cast<const StreamRec*>(data.data());
            int fire = -1;   // depth of the mix the records are inside
            for (size_t i = 0; i < length / sizeof(StreamRec); i++, r++)
            {
                // only the unit's own calls sit one level under the mix
                if (fire >= 0 && r->depth > fire && !(r->depth == fire + 1 && r->from != Tag_SPU))
                {
                    if (r->kind == Kind_Read && r->from == Tag_SPU && !SoundRegister(r->a)) s.reads.push_back(r->d);
                    continue;
                }
                fire = -1;
                if (r->kind == Kind_Frame) { s.steps.push_back({Step::Frame, 0, 0, 0, 0}); s.frames++; }
                if (r->to != Tag_SPU) continue;
                if (r->kind == Kind_Read) s.steps.push_back({Step::Read, r->a, r->b, 0, 0});
                if (r->kind == Kind_Write) s.steps.push_back({Step::Write, r->a, r->b, r->d, 0});
                if (r->kind == Kind_SPUPower) s.steps.push_back({Step::Power, 0, 0, r->a, 0});
                if (r->kind == Kind_Fire)
                {
                    s.steps.push_back({Step::Fire, 0, 0, r->c, s.reads.size()});
                    s.mixes++;
                    fire = r->depth;
                }
            }
        }
    }
    fclose(f);
    return scripts;
}

template <bool Live> void Replay(BenchNDS& nds, const Script& script)
{
    static s16 audio[2 * 4096];
    volatile u32 sink = 0;
    for (const Step& s : script.steps)
    {
        switch (s.op)
        {
        case Step::Read:
            if (!Live) break;
            if (s.width == 8) sink = nds.SPU.Read8(s.addr);
            else if (s.width == 16) sink = nds.SPU.Read16(s.addr);
            else sink = nds.SPU.Read32(s.addr);
            break;
        case Step::Write:
            if (!Live) break;
            if (s.width == 8) nds.SPU.Write8(s.addr, s.value);
            else if (s.width == 16) nds.SPU.Write16(s.addr, s.value);
            else nds.SPU.Write32(s.addr, s.value);
            break;
        case Step::Power:
            if (Live) nds.SPU.SetPowerCnt(s.value);
            break;
        case Step::Fire:
            nds.reads = script.reads.data() + s.reads;
            nds.Unschedule();
            if (Live) nds.SPU.Mix(s.value);
            break;
        case Step::Frame:
            if (!Live) break;
            nds.SPU.BufferAudio();
            sink = nds.SPU.ReadOutput(audio, nds.SPU.GetOutputSize());
            break;
        case Step::Reset:
            if (Live) nds.SPU.Reset();
            break;
        case Step::Bias:
            if (Live) nds.SPU.SetBias(s.value);
            break;
        }
    }
    (void)sink;
}

int OpenCounter()
{
    perf_event_attr attr {};
    attr.type = PERF_TYPE_HARDWARE;
    attr.size = sizeof(attr);
    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    attr.disabled = 1;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    return syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
}

template <bool Live> u64 Count(int fd, BenchNDS& nds, const Script& script)
{
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    Replay<Live>(nds, script);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    u64 value = 0;
    if (read(fd, &value, sizeof(value)) != sizeof(value)) { fprintf(stderr, "spuvec bench: cannot read the counter\n"); exit(1); }
    return value;
}

}

int CmdBench(int argc, char** argv)
{
    int fd = OpenCounter();
    if (fd < 0) { fprintf(stderr, "spuvec bench: cannot count instructions (perf_event_open)\n"); return 1; }
    printf("%-44s %7s %9s %14s %10s\n", "case", "frames", "mixes", "instr/frame", "instr/mix");
    for (int i = 0; i < argc; i++)
    {
        for (const Script& script : Load(argv[i]))
        {
            NDSArgs args;
            args.JIT = std::nullopt;
            auto nds = std::make_unique<BenchNDS>(std::move(args));
            NDS::Current = nds.get();
            nds->Reset();
            LoadSoundState(*nds, script.state);
            const u64 dry = Count<false>(fd, *nds, script);
            const u64 live = Count<true>(fd, *nds, script);
            const u64 spent = live > dry ? live - dry : 0;
            printf("%-44s %7llu %9llu %14llu %10llu\n", script.name.c_str(), (unsigned long long)script.frames,
                   (unsigned long long)script.mixes,
                   (unsigned long long)(script.frames ? spent / script.frames : 0),
                   (unsigned long long)(script.mixes ? spent / script.mixes : 0));
        }
    }
    close(fd);
    return 0;
}

}
