// SPDX-License-Identifier: GPL-3.0-or-later
// Two consoles on one clock: a host that associates a client and runs command
// cycles with it, each receiving what the other sends.
#include "script.h"

namespace wifivec
{

namespace
{

struct Plan
{
    const char* name;
    u32 period;         // ticks between commands
    u16 rate;
    u16 clientTime;
    u32 replyLength;
    u16 countdown;      // W_CmdCount
    u32 cycles;         // commands between associations
    u32 joins;
};

void Run(Rig& rig, const Plan& plan, u32 seed)
{
    FirmwareSetup fw;
    fw.seed = seed;
    rig.Begin(plan.name, 2, fw);
    Script host(rig, seed * 3 + 1);
    Script client(rig, seed * 3 + 2);
    host.bssid = host.mine;
    client.mine = {0x00, 0x09, 0xBF, 0x0A, 0x0B, 0x0C};
    client.bssid = host.mine;
    const u16 aid = 1;

    const u32 join = 3 * plan.period + plan.cycles * plan.period + 2 * plan.period;
    rig.StartPair(plan.joins * join);
    rig.RunPair([&](int side, u32 tick)
    {
        Script& s = side ? client : host;
        Rig& r = rig;
        if (tick == 0)
        {
            s.PowerOn();
            s.Tune(1);
            r.W(0x012, 0xFFFF);
            s.Addresses();
            r.W(0x028, side ? aid : 0);
            s.RxBuffer(0x0C00, 0x1F60);
            r.W(0x0D0, 0xFFFF);
            r.W(0x0E8, 1);
            r.W(0x0EE, 1);
            if (!side)
            {
                // beacons every 40 ms
                Bytes beacon = s.Mpdu(0x0080, s.broadcast, s.mine, s.mine, 0, s.Body(20));
                s.PutFrame(0x700, beacon, 0x14);
                r.W(0x080, 0x8380);
                r.W(0x08C, 40);
                r.W(0x11C, 3);
                r.W(0x0EA, 1);
            }
            return;
        }
        u32 at = tick % join;
        u32 cycle = at / plan.period;
        u32 phase = at % plan.period;
        if (!side)
        {
            if (cycle == 1 && phase == 10)
            {
                Bytes body = s.Body(16);
                body[4] = aid;
                body[5] = 0;
                s.PutFrame(0x400, s.Mpdu(0x0010, client.mine, s.mine, s.mine, 0, body), 0x14);
                r.W(0x0AE, 0x0001);
                r.W(0x0A0, 0x8200);
            }
            else if (cycle >= 3 && cycle < 3 + plan.cycles && phase == 10)
            {
                r.W(0x0C4, plan.clientTime);
                r.W(0x118, plan.countdown);
                s.PutCommand(0x200, (u16)(cycle % 5 == 4 ? 6 : 1u << aid), plan.clientTime, 40 + s.Rnd(40), plan.rate);
                r.W(0x0AE, 0x0002);
                r.W(0x090, 0x8100);
            }
            else if (cycle == 3 + plan.cycles && phase == 10)
            {
                s.PutFrame(0x400, s.Mpdu(0x00C0, client.mine, s.mine, s.mine, 0, s.Body(2)), 0x14);
                r.W(0x0A0, 0x8200);
            }
        }
        else if (phase == plan.period / 2 && cycle % 4 != 2)
        {
            s.PutFrame(0x300, s.Mpdu(0x0118, host.mine, s.mine, s.reply, 0, s.Body(plan.replyLength - 24)), 0x14, 0,
                       (int)plan.replyLength);
            r.W(0x094, 0x8180);
        }
        if (phase == plan.period - 20)
        {
            r.R(0x010);
            r.R(0x054);
            r.R(0x0B6);
            r.R(0x118);
            r.R(0x094);
            r.R(0x098);
            r.R(0x1D2);
            r.W(0x010, 0xFFFF);
            r.W(0x05A, r.R(0x054));
            s.Drain(12);
        }
    });
    rig.End();
}

const Plan kPlans[] = {
    {"pair", 1000, 0x14, 400, 40, 200, 30, 3},
    {"pair-slow", 900, 0x0A, 700, 60, 300, 20, 3},
    {"pair-default", 700, 0x14, 120, 60, 100, 20, 2},   // the reply does not fit: the default one goes
    {"pair-tight", 320, 0x14, 200, 30, 60, 30, 2},     // the countdown barely holds a cycle
};

}

void PairCases(Rig& rig, u32 seed, const std::string& only)
{
    for (const Plan& plan : kPlans)
    {
        if (!only.empty() && only != plan.name) continue;
        Run(rig, plan, seed + (u32)(&plan - kPlans));
    }
}

}
