// SPDX-License-Identifier: GPL-3.0-or-later
// spirtcvec --out FILE --counts FILE [--seed N] [--sessions N]
// spirtcvec --bench STATE STREAM
//
// Writes the vector file and the number of times each path was taken. Fails if
// a path was not taken. With --bench it counts the reference's instructions for
// the calls of a recorded stream.
#include <cstdlib>
#include <cstring>
#include <string>

#include "rig.h"

int main(int argc, char** argv)
{
    if (argc == 4 && !strcmp(argv[1], "--bench")) return spirtc::Bench(argv[2], argv[3]);
    std::string out, counts;
    unsigned long long seed = 1;
    unsigned sessions = 40;
    for (int i = 1; i + 1 < argc; i += 2)
    {
        if (!strcmp(argv[i], "--out")) out = argv[i + 1];
        else if (!strcmp(argv[i], "--counts")) counts = argv[i + 1];
        else if (!strcmp(argv[i], "--seed")) seed = strtoull(argv[i + 1], nullptr, 0);
        else if (!strcmp(argv[i], "--sessions")) sessions = strtoul(argv[i + 1], nullptr, 0);
        else { fprintf(stderr, "spirtcvec: unknown argument %s\n", argv[i]); return 1; }
    }
    if (out.empty() || counts.empty())
    {
        fprintf(stderr, "usage: spirtcvec --out FILE --counts FILE [--seed N] [--sessions N]\n");
        return 1;
    }

    spirtc::Rig rig(out);
    spirtc::RunCases(rig, seed, sessions);

    FILE* f = fopen(counts.c_str(), "w");
    if (!f) { fprintf(stderr, "spirtcvec: cannot write %s\n", counts.c_str()); return 1; }
    int missed = 0;
    for (auto& [name, n] : rig.Counts)
    {
        fprintf(f, "%llu\t%s\n", (unsigned long long)n, name.c_str());
        if (!n) { fprintf(stderr, "spirtcvec: not reached: %s\n", name.c_str()); missed++; }
    }
    fclose(f);
    printf("%u cases, %llu operations, %zu paths, %d not reached\n",
           rig.Cases, (unsigned long long)rig.Ops, rig.Counts.size(), missed);
    return missed ? 2 : 0;
}
