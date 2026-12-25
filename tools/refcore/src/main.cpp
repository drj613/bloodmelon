// SPDX-License-Identifier: GPL-3.0-or-later
// refcore: the melonDS core, headless and deterministic.
#include <cstdlib>
#include <cstring>

#include "commands.h"
#include "oracle.h"
#include "stream.h"

namespace refcore { double ProcessStartMs = 0; }

using namespace refcore;

static const char* const kUsage =
    "usage: refcore <run|bench|profile|mem|dumpstate|trace|replay|join|quirks|cases|pictures> --rom FILE [options]\n"
    "common:    --save FILE  --state FILE  --input SCRIPT  --frames N  --out FILE\n"
    "           --threaded-3d  --rtc 'YYYY-MM-DD hh:mm:ss'  --audio-rate HZ  --audio-bits 16|10  --verbose\n"
    "run:       --hash all|none|cpu,mainram,swram,wram7,itcm,dtcm,vram,palette,oam,io,fb,audio,audioraw,state,unsaved,events,insns\n"
    "           --final-state-hash  --final-state FILE\n"
    "           --oracle LOG  --oracle-from FRAME  --oracle-start FILE\n"
    "           --stream FILE  --stream-from FRAME  --stream-start FILE\n"
    "           --no-picture-records  (with --stream)\n"
    "replay:    --oracle LOG  --no-check\n"
    "join:      --stream FILE  --state START  --device timers|dma|sound\n"
    "quirks:    --dir DIR\n"
    "cases:     --dir DIR\n"
    "pictures:  --dir DIR\n"
    "bench:     --warmup N\n"
    "profile:   --warmup N  --cycles-per-sample N\n"
    "dumpstate: --at N  --dir DIR\n"
    "trace:     --from A --to B  --unit insn|cycle|frame  --cpu 9|7|both  --text  --events FILE\n";

int main(int argc, char** argv)
{
    ProcessStartMs = NowMs();
    if (argc < 2) { fputs(kUsage, stderr); return 2; }
    std::string cmd = argv[1];
    Options o;

    for (int i = 2; i < argc; i++)
    {
        std::string a = argv[i];
        auto value = [&]() -> const char*
        {
            if (i + 1 >= argc) { fprintf(stderr, "refcore: %s needs a value\n", a.c_str()); exit(2); }
            return argv[++i];
        };
        auto number = [&]() -> u64
        {
            const char* s = value();
            char* end;
            u64 v = strtoull(s, &end, 0);
            if (*end || end == s || *s == '-') { fprintf(stderr, "refcore: bad number for %s: %s\n", a.c_str(), s); exit(2); }
            return v;
        };
        if (a == "--rom") o.cfg.rom = value();
        else if (a == "--save") o.cfg.save = value();
        else if (a == "--state") o.cfg.state = value();
        else if (a == "--input") o.cfg.input = value();
        else if (a == "--frames") o.frames = number();
        else if (a == "--warmup") o.warmup = number();
        else if (a == "--out") o.out = value();
        else if (a == "--hash") o.hash = value();
        else if (a == "--final-state-hash") o.finalStateHash = true;
        else if (a == "--final-state") o.finalState = value();
        else if (a == "--threaded-3d") o.cfg.threaded3d = true;
        else if (a == "--rtc") o.cfg.rtc = value();
        else if (a == "--audio-rate") o.cfg.audioRate = number();
        else if (a == "--verbose") o.cfg.verbose = true;
        else if (a == "--audio-bits")
        {
            u64 bits = number();
            if (bits != 10 && bits != 16) { fputs(kUsage, stderr); return 2; }
            o.cfg.audio10bit = bits == 10;
        }
        else if (a == "--at") o.at = number();
        else if (a == "--dir") o.dir = value();
        else if (a == "--from") o.from = number();
        else if (a == "--to") o.to = number();
        else if (a == "--unit")
        {
            std::string u = value();
            if (u != "insn" && u != "cycle" && u != "frame") { fputs(kUsage, stderr); return 2; }
            o.unitCycles = u == "cycle";
            o.unitFrames = u == "frame";
        }
        else if (a == "--cpu")
        {
            std::string c = value();
            if (c == "9") o.cpuMask = 1;
            else if (c == "7") o.cpuMask = 2;
            else if (c == "both") o.cpuMask = 3;
            else { fputs(kUsage, stderr); return 2; }
        }
        else if (a == "--text") o.traceText = true;
        else if (a == "--events") o.events = value();
        else if (a == "--cycles-per-sample") o.samplePeriod = number();
        else if (a == "--oracle") o.oracle = value();
        else if (a == "--oracle-from") o.oracleFrom = number();
        else if (a == "--oracle-start") o.oracleStart = value();
        else if (a == "--no-check") o.oracleNoCheck = true;
        else if (a == "--stream") o.stream = value();
        else if (a == "--stream-from") o.streamFrom = number();
        else if (a == "--stream-start") o.streamStart = value();
        else if (a == "--no-picture-records") o.pictures = false;
        else if (a == "--device") o.device = value();
        else { fprintf(stderr, "refcore: unknown option %s\n%s", a.c_str(), kUsage); return 2; }
    }
    if (o.cfg.rom.empty()) { fputs(kUsage, stderr); return 2; }

    if (cmd == "run") return CmdRun(o);
    if (cmd == "bench") return CmdBench(o);
    if (cmd == "profile") return CmdProfile(o);
    if (cmd == "mem") return CmdMemory(o);
    if (cmd == "dumpstate") return CmdDumpState(o);
    if (cmd == "trace") return CmdTrace(o);
    if (cmd == "replay") return CmdReplay(o);
    if (cmd == "join") return CmdJoin(o);
    if (cmd == "quirks") return CmdQuirks(o);
    if (cmd == "cases") return CmdCases(o);
    if (cmd == "pictures") return CmdPictures(o);
    fputs(kUsage, stderr);
    return 2;
}
