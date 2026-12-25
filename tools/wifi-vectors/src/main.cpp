// SPDX-License-Identifier: GPL-3.0-or-later
// wifivec: vectors for the Wi-Fi unit from the reference core. Test tooling only.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "rig.h"

int main(int argc, char** argv)
{
    using namespace wifivec;
    std::string command = argc > 1 ? argv[1] : "";
    std::string out = argc > 2 ? argv[2] : "";
    u32 seed = 1;
    std::string only, stream, state;
    for (int i = 3; i + 1 < argc; i += 2)
    {
        std::string a = argv[i];
        if (a == "--seed") seed = (u32)strtoul(argv[i + 1], nullptr, 0);
        else if (a == "--only") only = argv[i + 1];
        else if (a == "--stream") stream = argv[i + 1];
        else if (a == "--state") state = argv[i + 1];
        else
        {
            fprintf(stderr, "wifivec: unknown option %s\n", a.c_str());
            return 2;
        }
    }
    Writer writer;
    if (out.empty() || (command != "cases" && command != "pair" && command != "stream" && command != "benchcases"
                        && command != "bench"))
    {
        fprintf(stderr, "usage: wifivec cases|pair|stream|benchcases OUT [--seed N] [--only CASE] "
                        "[--stream FILE --state FILE]\n       wifivec bench VECTORS\n");
        return 2;
    }
    if (command == "bench")
    {
        Rig rig(writer);
        rig.Bench(out);
        return 0;
    }
    if (!writer.Open(out))
    {
        fprintf(stderr, "wifivec: cannot write %s\n", out.c_str());
        return 1;
    }
    Rig rig(writer);
    if (command == "cases") ConstructedCases(rig, seed, only);
    else if (command == "pair") PairCases(rig, seed, only);
    else if (command == "benchcases") BenchCases(rig);
    else
    {
        std::string error;
        if (!ReplayStream(rig, only.empty() ? "stream" : only, stream, state, error))
        {
            fprintf(stderr, "wifivec: %s\n", error.c_str());
            return 1;
        }
    }
    u64 records = writer.records;
    if (!writer.Close())
    {
        fprintf(stderr, "wifivec: cannot write %s\n", out.c_str());
        return 1;
    }
    fprintf(stderr, "wifivec: %llu records\n", (unsigned long long)records);
    return 0;
}
