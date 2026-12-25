// SPDX-License-Identifier: GPL-3.0-or-later
// `--bench`: instructions the reference's SPI bus and clock need for the calls
// of a recorded stream, to set beside the checker's `bench`. The loop's own
// instructions are subtracted.
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "Args.h"
#include "NDS.h"
#include "SPI.h"
#include "Savestate.h"
#include "machine.h"
#include "rig.h"
#include "stream.h"

using namespace melonDS;
using namespace refcore_hooks;
using refcore::StreamRec;

namespace spirtc
{
namespace
{

constexpr int kRounds = 5;
constexpr size_t kRcntInNdsg = 0x1018338;

struct Step
{
    enum Op : u8 { Read, Write, Fire, Touch } op;
    u32 width, addr, value;
};

bool Mine(u32 addr) { return (addr >= 0x04000138 && addr < 0x0400013C) || (addr >= 0x040001C0 && addr < 0x040001C4); }

bool LoadSteps(const char* path, std::vector<Step>& steps, u64& frames)
{
    FILE* f = fopen(path, "rb");
    u8 head[24];
    if (!f || fread(head, sizeof(head), 1, f) != 1 || memcmp(head, "RCSTRM01", 8) != 0) return false;
    u32 names;
    memcpy(&names, &head[12], 4);
    if (fseek(f, names, SEEK_CUR) != 0) return false;
    std::vector<StreamRec> buffer(1 << 14);
    size_t n;
    while ((n = fread(buffer.data(), sizeof(StreamRec), buffer.size(), f)) > 0)
    {
        for (size_t i = 0; i < n; i++)
        {
            const StreamRec& r = buffer[i];
            if (r.from == Tag_SPI || r.from == Tag_RTC) continue;   // the units' own calls
            if (r.kind == Kind_Frame) frames++;
            else if (r.kind == Kind_Read && r.c == 1 && Mine(r.a)) steps.push_back({Step::Read, r.b, r.a, 0});
            else if (r.kind == Kind_Write && r.c == 1 && (Mine(r.a) || (r.a & ~1u) == 0x04000134))
                steps.push_back({Step::Write, r.b, r.a, r.d});
            else if (r.kind == Kind_Fire && (r.a == Event_RTC || r.a == Event_SPITransfer))
                steps.push_back({Step::Fire, 0, r.a, 0});
            else if (r.kind == Kind_Touch) steps.push_back({Step::Touch, r.c, r.a, r.b});
        }
    }
    fclose(f);
    return true;
}

bool LoadState(NDS& nds, std::vector<u8>& state)
{
    Savestate load(state.data(), state.size(), false);
    if (load.Error) return false;
    nds.SPI.DoSavestate(&load);
    nds.Mic.DoSavestate(&load);
    nds.RTC.DoSavestate(&load);
    for (size_t at = 16; at + 16 <= state.size();)
    {
        u32 size;
        memcpy(&size, &state[at + 4], 4);
        if (!memcmp(&state[at], "NDSG", 4) && at + 16 + kRcntInNdsg + 2 <= state.size())
        {
            memcpy(&nds.RCnt, &state[at + 16 + kRcntInNdsg], 2);
            return !load.Error;
        }
        if (size < 16) break;
        at += size;
    }
    return false;
}

template <bool Live> void Replay(NDS& nds, const std::vector<Step>& steps)
{
    volatile u32 sink = 0;
    for (const Step& s : steps)
    {
        switch (s.op)
        {
        case Step::Read:
            if (!Live) { sink = s.addr; break; }
            if (s.addr == 0x04000138) sink = nds.RTC.Read();
            else if (s.addr == 0x040001C2) sink = nds.SPI.ReadData();
            else if (s.addr == 0x040001C0)
            {
                sink = nds.SPI.ReadCnt();
                if (s.width == 32) sink = nds.SPI.ReadData();
            }
            break;
        case Step::Write:
            if (!Live) { sink = s.addr; break; }
            if (s.addr == 0x04000134)
                nds.RCnt = s.width == 8 ? (nds.RCnt & 0xFF00) | (s.value & 0xFF) : s.value;
            else if (s.addr == 0x04000135) nds.RCnt = (nds.RCnt & 0x00FF) | (s.value << 8);
            else if (s.addr == 0x04000138) nds.RTC.Write(s.value, s.width == 8);
            else if (s.addr == 0x040001C2) nds.SPI.WriteData(s.value);
            else if (s.addr == 0x040001C0)
            {
                nds.SPI.WriteCnt(s.value);
                if (s.width == 32) nds.SPI.WriteData(s.value >> 16);
            }
            break;
        case Step::Fire:
            nds.CancelEvent(s.addr);
            if (!Live) break;
            if (s.addr == Event_RTC) nds.RTC.ClockTimer(0);
            else nds.SPI.TransferDone(0);
            break;
        case Step::Touch:
            if (!Live) { sink = s.addr; break; }
            if (s.width) nds.SPI.GetTSC()->SetTouchCoords(s.addr, s.value);
            else nds.SPI.GetTSC()->SetTouchCoords(0, 0xFFF);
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

template <bool Live> u64 Count(int fd, NDS& nds, const std::vector<Step>& steps)
{
    u64 n = 0;
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    Replay<Live>(nds, steps);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    if (read(fd, &n, sizeof(n)) != sizeof(n)) n = 0;
    return n;
}

}

int Bench(const char* statePath, const char* streamPath)
{
    std::vector<u8> state;
    if (!refcore::ReadWholeFile(statePath, state))
    {
        fprintf(stderr, "spirtcvec: cannot read %s\n", statePath);
        return 1;
    }
    std::vector<Step> steps;
    u64 frames = 0;
    if (!LoadSteps(streamPath, steps, frames))
    {
        fprintf(stderr, "spirtcvec: %s is not a boundary stream\n", streamPath);
        return 1;
    }
    NDSArgs args;
    args.JIT = std::nullopt;
    auto nds = std::make_unique<NDS>(std::move(args), nullptr);
    refcore::ClockSource = nds.get();
    int fd = OpenCounter();
    if (fd < 0)
    {
        printf("no hardware counters\n");
        return 0;
    }
    u64 spent = 0;
    for (int round = 0; round < kRounds; round++)
    {
        for (bool live : {false, true})
        {
            nds->Reset();
            if (!LoadState(*nds, state))
            {
                fprintf(stderr, "spirtcvec: %s is not an uncompressed savestate of this format\n", statePath);
                return 1;
            }
            if (live) spent += Count<true>(fd, *nds, steps);
            else spent -= Count<false>(fd, *nds, steps);
        }
    }
    close(fd);
    printf("reference: %zu calls, %llu frames: %llu instructions a frame\n", steps.size(),
           (unsigned long long)frames, (unsigned long long)(spent / kRounds / (frames ? frames : 1)));
    return 0;
}

}
