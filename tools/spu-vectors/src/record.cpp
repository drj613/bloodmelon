// SPDX-License-Identifier: GPL-3.0-or-later
// `record`: the sound unit's side of a run of a ROM, from a savestate or from
// direct boot. The file holds the game's samples: keep it out of repositories.
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "NDS.h"
#include "machine.h"
#include "vectors.h"

using namespace melonDS;

namespace spuvec
{

int CmdRecord(int argc, char** argv)
{
    refcore::Config cfg;
    u64 frames = 60;
    std::string out;
    for (int i = 0; i < argc; i++)
    {
        std::string a = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (a == "--rom" && value) cfg.rom = argv[++i];
        else if (a == "--save" && value) cfg.save = argv[++i];
        else if (a == "--state" && value) cfg.state = argv[++i];
        else if (a == "--input" && value) cfg.input = argv[++i];
        else if (a == "--frames" && value) frames = strtoull(argv[++i], nullptr, 10);
        else if (a[0] != '-' && out.empty()) out = a;
        else
        {
            fprintf(stderr, "spuvec record: unexpected argument %s\n", a.c_str());
            return 2;
        }
    }
    if (cfg.rom.empty() || out.empty()) { fprintf(stderr, "spuvec record: needs --rom FILE and OUT\n"); return 2; }

    cfg.makeConsole = refcore::MakeStreamConsole;
    refcore::Machine machine;
    std::string err;
    if (!machine.Setup(cfg, err)) { fprintf(stderr, "spuvec record: %s\n", err.c_str()); return 1; }
    auto& nds = static_cast<refcore::StreamNDS&>(machine.Nds());

    Writer writer;
    if (!writer.Open(out)) { fprintf(stderr, "spuvec record: cannot write %s\n", out.c_str()); return 1; }
    size_t slash = out.find_last_of('/');
    writer.Case(out.substr(slash == std::string::npos ? 0 : slash + 1));
    writer.State(nds);

    Recorder recorder;
    for (u64 frame = 0; frame < frames; frame++)
    {
        recorder.Attach(nds);
        machine.RunFrame();
        recorder.Detach();
        recorder.EndFrame(frame);
        writer.Records(recorder.kept);
        writer.Audio(machine.Audio);
        writer.State(nds);
    }
    if (!writer.Close()) { fprintf(stderr, "spuvec record: cannot write %s\n", out.c_str()); return 1; }
    return 0;
}

}
