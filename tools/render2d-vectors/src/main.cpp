// SPDX-License-Identifier: GPL-3.0-or-later
// r2dvec: test vectors for the 2D renderer from the reference core.
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "Args.h"
#include "machine.h"
#include "record.h"
#include "replay.h"
#include "scenes.h"

using namespace r2dvec;

namespace
{
const char* const kUsage =
    "usage: r2dvec scenes [--scene NAME] OUT\n"
    "       r2dvec game --rom FILE [--save FILE] [--state FILE] [--input FILE]\n"
    "                   [--warmup N] [--frames N] OUT\n"
    "       r2dvec replay [--rounds N] FILE\n"
    "       r2dvec stats FILE\n";

[[noreturn]] void Usage()
{
    fputs(kUsage, stderr);
    exit(2);
}

int Scenes(const std::string& only, const std::string& path)
{
    Writer out(path);
    auto nds = std::make_unique<melonDS::NDS>(melonDS::NDSArgs {}, nullptr);
    nds->Reset();
    auto recorder = std::make_unique<Recorder>(*nds, out);
    Recorder* rec = recorder.get();
    nds->GPU.SetRenderer(std::move(recorder));
    rec->UseFixedLines();
    if (!RecordScenes(*nds, *rec, out, only))
    {
        fprintf(stderr, "r2dvec: there is no scene named %s\n", only.c_str());
        return 1;
    }
    if (!out.Ok())
    {
        fprintf(stderr, "r2dvec: writing %s failed\n", path.c_str());
        return 1;
    }
    return 0;
}

int Game(const refcore::Config& cfg, unsigned long warmup, unsigned long frames, const std::string& path)
{
    refcore::Machine machine;
    std::string err;
    if (!machine.Setup(cfg, err))
    {
        fprintf(stderr, "r2dvec: %s\n", err.c_str());
        return 1;
    }
    Writer out(path);
    auto recorder = std::make_unique<Recorder>(machine.Nds(), out);
    Recorder* rec = recorder.get();
    machine.Nds().GPU.SetRenderer(std::move(recorder));
    melonDS::RendererSettings settings {};
    settings.ScaleFactor = 1;
    rec->SetRenderSettings(settings);

    // The new renderer has no 3D frame and no sprite line until it has run one.
    for (unsigned long i = 0; i < warmup; i++)
        machine.RunFrame();
    rec->Recording = true;
    out.Scene("game");
    for (unsigned long i = 0; i < frames; i++)
    {
        out.Frame();
        machine.RunFrame();
    }
    rec->HashLcdc();
    if (!out.Ok())
    {
        fprintf(stderr, "r2dvec: writing %s failed\n", path.c_str());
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
    unsigned long warmup = 2, frames = 1, rounds = 1;

    for (int i = 2; i < argc; i++)
    {
        const std::string a = argv[i];
        auto value = [&]() -> std::string
        {
            if (++i >= argc) Usage();
            return argv[i];
        };
        auto number = [&]() -> unsigned long
        {
            const std::string s = value();
            char* end;
            const unsigned long v = strtoul(s.c_str(), &end, 0);
            if (*end || s.empty() || s[0] == '-') Usage();
            return v;
        };
        if (a == "--scene") scene = value();
        else if (a == "--rom") cfg.rom = value();
        else if (a == "--save") cfg.save = value();
        else if (a == "--state") cfg.state = value();
        else if (a == "--input") cfg.input = value();
        else if (a == "--warmup") warmup = number();
        else if (a == "--frames") frames = number();
        else if (a == "--rounds") rounds = number();
        else if (a.rfind("--", 0) == 0 || !file.empty()) Usage();
        else file = a;
    }
    if (file.empty()) Usage();

    if (command == "scenes") return Scenes(scene, file);
    if (command == "game" && !cfg.rom.empty() && warmup > 0 && frames > 0) return Game(cfg, warmup, frames, file);
    if (command == "replay" && rounds > 0) return Replay(file, rounds);
    if (command == "stats") return Stats(file);
    Usage();
}
