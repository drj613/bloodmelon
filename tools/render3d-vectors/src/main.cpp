// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "constructed.h"
#include "dump.h"
#include "reference.h"

using namespace r3dvec;

namespace
{
const char kUsage[] =
    "r3dvec gen [--frames N] [--seed S] OUT            constructed scenes to OUT.<n>.r3d\n"
    "r3dvec dump --rom R [--save S] [--state T] [--input I] --frames N [--every K] OUT\n"
    "r3dvec bench [--repeat N] FILE...                 cost of the reference renderer\n";

int Counter(u64 event, int group)
{
    perf_event_attr attr {};
    attr.size = sizeof attr;
    attr.type = PERF_TYPE_HARDWARE;
    attr.config = event;
    attr.disabled = group < 0;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    attr.read_format = PERF_FORMAT_GROUP;
    return syscall(SYS_perf_event_open, &attr, 0, -1, group, 0);
}

// Instructions and cycles spent in Render alone, over every frame of the files.
int Bench(const std::vector<std::string>& files, int repeat)
{
    const int instructions = Counter(PERF_COUNT_HW_INSTRUCTIONS, -1);
    const int cycles = instructions < 0 ? -1 : Counter(PERF_COUNT_HW_CPU_CYCLES, instructions);
    if (cycles < 0)
    {
        std::perror("perf_event_open");
        return 1;
    }
    Reference reference;
    u64 frames = 0;
    for (const std::string& file : files)
    {
        std::vector<Scene> scenes;
        if (!ReadVectors(file, scenes)) return 1;
        for (int round = 0; round < repeat; round++)
        {
            reference.Reset();
            for (const Scene& s : scenes)
            {
                reference.Load(s); // a skipped frame can bring new textures
                if (s.flags & kFrameSkipped) continue;
                ioctl(instructions, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
                reference.Render();
                ioctl(instructions, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
                frames++;
            }
        }
    }
    u64 values[3] {};
    if (read(instructions, values, sizeof values) != sizeof values || !frames) return 1;
    std::printf("frames %llu instructions %llu cycles %llu\n",
                static_cast<unsigned long long>(frames),
                static_cast<unsigned long long>(values[1] / frames),
                static_cast<unsigned long long>(values[2] / frames));
    return 0;
}
}

int main(int argc, char** argv)
{
    const std::string command = argc > 1 ? argv[1] : "";
    std::vector<std::string> names;
    DumpOptions dump;
    int frames = 512, repeat = 1;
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
        if (a == "--frames") frames = std::atoi(value);
        else if (a == "--seed") seed = std::strtoull(value, nullptr, 0);
        else if (a == "--repeat") repeat = std::atoi(value);
        else if (a == "--every") dump.every = std::atoi(value);
        else if (a == "--rom") dump.console.rom = value;
        else if (a == "--save") dump.console.save = value;
        else if (a == "--state") dump.console.state = value;
        else if (a == "--input") dump.console.input = value;
        else
        {
            std::fprintf(stderr, "unknown option %s\n%s", a.c_str(), kUsage);
            return 2;
        }
    }
    if (command == "gen" && names.size() == 1 && frames > 0)
        return WriteConstructed(names[0], frames, seed) ? 0 : 1;
    if (command == "dump" && names.size() == 1 && frames > 0 && dump.every > 0
        && !dump.console.rom.empty())
    {
        dump.frames = frames;
        dump.prefix = names[0];
        return DumpFrames(dump) ? 0 : 1;
    }
    if (command == "bench" && !names.empty() && repeat > 0) return Bench(names, repeat);
    std::fputs(kUsage, stderr);
    return 2;
}
