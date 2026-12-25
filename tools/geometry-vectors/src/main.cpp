// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdlib>
#include <cstring>

#include "bench.h"
#include "constructed.h"
#include "hooks.h"
#include "machine.h"
#include "record.h"

using namespace g3dvec;

namespace
{
const char kUsage[] =
    "g3dvec gen [--files N] [--seed S] OUT             constructed streams to OUT.<n>.g3d\n"
    "g3dvec dump --rom R [--save S] [--state T] [--input I] [--skip N] --frames N OUT\n"
    "                                                  the commands of N frames of a game\n"
    "g3dvec bench [--repeat N] FILE...                 cost of the reference engine\n";

int Dump(const refcore::Config& config, int skip, int frames, const std::string& out)
{
    refcore::Machine machine;
    std::string error;
    if (!machine.Setup(config, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    for (int i = 0; i < skip; i++) machine.RunFrame();

    std::vector<u32> words;
    geometry_hooks::Undefined = false;
    StartRecording(machine.Nds().GPU.GPU3D, words, false);
    for (int i = 0; i < frames; i++) machine.RunFrame();
    StopRecording();

    const Totals totals = RecordedTotals();
    std::printf("%d frames, %llu commands, %llu polygons, %llu vertices%s\n", frames,
                static_cast<unsigned long long>(totals.commands),
                static_cast<unsigned long long>(totals.polygons),
                static_cast<unsigned long long>(totals.vertices),
                geometry_hooks::Undefined ? ", reaches undefined C++" : "");
    return WriteWords(out, words) ? 0 : 1;
}
}

int main(int argc, char** argv)
{
    const std::string command = argc > 1 ? argv[1] : "";
    std::vector<std::string> names;
    refcore::Config config;
    int files = 36, frames = 0, skip = 0, repeat = 4;
    u64 seed = 1;
    for (int i = 2; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a.rfind("--", 0) != 0)
        {
            names.push_back(a);
            continue;
        }
        if (i + 1 == argc)
        {
            std::fprintf(stderr, "%s needs a value\n", a.c_str());
            return 2;
        }
        const char* value = argv[++i];
        if (a == "--files") files = std::atoi(value);
        else if (a == "--seed") seed = std::strtoull(value, nullptr, 0);
        else if (a == "--frames") frames = std::atoi(value);
        else if (a == "--skip") skip = std::atoi(value);
        else if (a == "--repeat") repeat = std::atoi(value);
        else if (a == "--rom") config.rom = value;
        else if (a == "--save") config.save = value;
        else if (a == "--state") config.state = value;
        else if (a == "--input") config.input = value;
        else
        {
            std::fprintf(stderr, "unknown option %s\n%s", a.c_str(), kUsage);
            return 2;
        }
    }
    if (command == "gen" && names.size() == 1 && files > 0)
        return WriteConstructed(names[0], files, seed) ? 0 : 1;
    if (command == "dump" && names.size() == 1 && frames > 0 && !config.rom.empty())
        return Dump(config, skip, frames, names[0]);
    if (command == "bench" && !names.empty() && repeat > 0) return Bench(names, repeat);
    std::fputs(kUsage, stderr);
    return 2;
}
