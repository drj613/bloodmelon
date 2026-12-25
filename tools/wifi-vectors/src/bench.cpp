// SPDX-License-Identifier: GPL-3.0-or-later
// The two cases speed is counted on, and `bench`: the instructions the
// reference needs for the calls in a vector file.
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstring>

#include "RefcoreHooks.h"
#include "script.h"

namespace wifivec
{

namespace
{

constexpr int kIdleTicks = 200000;
constexpr int kExchanges = 500;

// A unit that is tuned and receiving, with its microsecond counter running.
void Ready(Script& s)
{
    s.PowerOn();
    s.Tune(1);
    s.Addresses();
    s.RxBuffer(0x0C00, 0x1F60);
    s.r.W(0x0D0, 0xFFFF);
    s.r.W(0x0E8, 1);
    s.r.W(0x0EE, 1);
}

struct Step { u8 kind; u16 aux; u32 a, b; u64 ts; Bytes data; };

struct Case { std::string name; std::vector<Step> steps; };

std::vector<Case> ReadCases(const std::string& path)
{
    std::vector<Case> cases;
    FILE* f = fopen(path.c_str(), "rb");
    char magic[8];
    if (!f || fread(magic, 1, 8, f) != 8 || memcmp(magic, "WIFVEC01", 8) != 0)
    {
        fprintf(stderr, "wifivec: %s is not a vector file\n", path.c_str());
        exit(1);
    }
    u8 h[24];
    while (fread(h, 1, sizeof(h), f) == sizeof(h))
    {
        Step step;
        u32 length;
        step.kind = h[0];
        memcpy(&step.aux, h + 2, 2);
        memcpy(&step.a, h + 4, 4);
        memcpy(&step.b, h + 8, 4);
        memcpy(&length, h + 12, 4);
        memcpy(&step.ts, h + 16, 8);
        step.data.resize(length);
        if (length && fread(step.data.data(), 1, length, f) != length) break;
        if (step.kind == K_Case) cases.push_back({std::string(step.data.begin(), step.data.end()), {}});
        else if (!cases.empty()) cases.back().steps.push_back(std::move(step));
    }
    fclose(f);
    return cases;
}

int InstructionCounter()
{
    perf_event_attr attr = {};
    attr.type = PERF_TYPE_HARDWARE;
    attr.size = sizeof(attr);
    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    return (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
}

u64 ReadCounter(int fd)
{
    u64 value = 0;
    if (read(fd, &value, sizeof(value)) != sizeof(value)) return 0;
    return value;
}

}

void BenchCases(Rig& rig)
{
    {
        Script s(rig, 1);
        rig.Begin("idle");
        Ready(s);
        rig.Tick(kIdleTicks);
        rig.End();
    }
    {
        // a command to one client, its reply and the acknowledgement
        Script s(rig, 2);
        rig.Begin("exchange");
        Ready(s);
        Bytes reply = s.Packet(s.Mpdu(0x0118, s.bssid, s.other, s.reply, 1, s.Body(40)), 0x14);
        for (int i = 0; i < kExchanges; i++)
        {
            s.PutCommand(0x200, 0x0002, 100, 40, 0x14);
            rig.W(0x118, 2000);
            rig.W(0x0AE, 0x0002);
            rig.W(0x090, 0x8100);
            rig.SendReply(1, reply, rig.UsTimestamp() + 1000);
            rig.TickUntil([&] { return !rig.Io(0x0B6); }, 4000);
            rig.W(0x010, 0xFFFF);
            rig.W(0x05A, rig.R(0x054));
        }
        rig.End();
    }
}

// Each case's calls into the reference, less the loop's own instructions.
void Rig::Bench(const std::string& path)
{
    std::vector<Case> cases = ReadCases(path);
    int counter = InstructionCounter();
    if (counter < 0)
    {
        fprintf(stderr, "wifivec: no instruction counter (perf_event_open)\n");
        exit(1);
    }
    for (const Case& k : cases)
    {
        u64 spent[2] = {};
        u64 ticks = 0, commands = 0;
        for (int live = 0; live < 2; live++)
        {
            refcore_hooks::Enter = nullptr;
            c[0] = Console();
            Start(c[0], {});
            Console& con = c[0];
            WifiNDS& nds = *con.nds;
            ticks = commands = 0;
            u64 before = ReadCounter(counter);
            for (const Step& step : k.steps)
            {
                switch (step.kind)
                {
                case K_PowCnt:
                    if (live) nds.ARM7Write16(kPowCnt2, (u16)step.a);
                    break;
                case K_Read:
                    if (!live) break;
                    if (step.aux == 8) nds.ARM7Read8(step.a);
                    else if (step.aux == 16) nds.ARM7Read16(step.a);
                    else nds.ARM7Read32(step.a);
                    break;
                case K_Write:
                    if (!live) break;
                    if (step.aux == 8) nds.ARM7Write8(step.a, (u8)step.b);
                    else if (step.aux == 16) nds.ARM7Write16(step.a, (u16)step.b);
                    else nds.ARM7Write32(step.a, step.b);
                    break;
                case K_Tick:
                    ticks += step.a;
                    if (live)
                        for (u32 i = 0; i < step.a; i++) nds.Fire();
                    break;
                case K_Frame:
                    con.frames.push_back({step.ts, step.data});
                    break;
                case K_Reply:
                    con.replies.push_back({(u16)step.a, step.ts, step.data});
                    break;
                }
                if (!con.effects.empty())
                {
                    for (const Effect& e : con.effects)
                        if (e.kind == K_Send && e.aux == S_Cmd) commands++;
                    con.effects.clear();
                }
            }
            spent[live] = ReadCounter(counter) - before;
        }
        printf("%s: %llu ticks, %llu commands, %llu instructions\n", k.name.c_str(), (unsigned long long)ticks,
               (unsigned long long)commands, (unsigned long long)(spent[1] - spent[0]));
    }
    close(counter);
}

}
