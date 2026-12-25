// SPDX-License-Identifier: GPL-3.0-or-later
// vramvec: test vectors for the VRAM mapping and views from the reference core.
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "Args.h"
#include "game.h"
#include "replay.h"
#include "scenes.h"

using namespace vramvec;

namespace
{
const char* const kUsage =
    "usage: vramvec scenes [--scene NAME] OUT\n"
    "       vramvec game --rom FILE [--save FILE] [--state FILE] [--input FILE]\n"
    "                    [--frames N] OUT\n"
    "       vramvec replay FILE\n";

[[noreturn]] void Usage()
{
    fputs(kUsage, stderr);
    exit(2);
}

int Scenes(const std::string& only, const std::string& path)
{
    auto nds = std::make_unique<melonDS::NDS>(melonDS::NDSArgs {}, nullptr);
    nds->Reset();
    Writer out(path, *nds);
    if (!RecordScenes(*nds, out, only))
    {
        fprintf(stderr, "vramvec: there is no scene group named %s\n", only.c_str());
        return 1;
    }
    if (!out.Ok())
    {
        fprintf(stderr, "vramvec: writing %s failed\n", path.c_str());
        return 1;
    }
    return 0;
}
}

int main(int argc, char** argv)
{
    if (argc < 3) Usage();
    const std::string command = argv[1];
    refcore::Config cfg;
    std::string scene, file;
    unsigned long frames = 1;

    for (int i = 2; i < argc; i++)
    {
        const std::string a = argv[i];
        auto value = [&]() -> std::string
        {
            if (++i >= argc) Usage();
            return argv[i];
        };
        if (a == "--scene") scene = value();
        else if (a == "--rom") cfg.rom = value();
        else if (a == "--save") cfg.save = value();
        else if (a == "--state") cfg.state = value();
        else if (a == "--input") cfg.input = value();
        else if (a == "--frames")
        {
            const std::string s = value();
            char* end;
            frames = strtoul(s.c_str(), &end, 10);
            if (*end || s.empty() || s[0] == '-') Usage();
        }
        else if (a.rfind("--", 0) == 0 || !file.empty()) Usage();
        else file = a;
    }
    if (file.empty()) Usage();

    if (command == "scenes") return Scenes(scene, file);
    if (command == "game" && !cfg.rom.empty() && frames > 0) return Game(cfg, frames, file);
    if (command == "replay") return Replay(file);
    Usage();
}
