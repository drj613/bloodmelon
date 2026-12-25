// SPDX-License-Identifier: GPL-3.0-or-later
// spuvec: vectors for the sound unit from the reference core. See README.md.
#include <cstdio>
#include <cstring>

#include "vectors.h"

int main(int argc, char** argv)
{
    if (argc > 1)
    {
        if (!strcmp(argv[1], "record")) return spuvec::CmdRecord(argc - 2, argv + 2);
        if (!strcmp(argv[1], "cases")) return spuvec::CmdCases(argc - 2, argv + 2);
        if (!strcmp(argv[1], "bench")) return spuvec::CmdBench(argc - 2, argv + 2);
    }
    fprintf(stderr,
            "usage: spuvec record --rom FILE [--save FILE] [--state FILE] [--input FILE] [--frames N] OUT\n"
            "       spuvec cases [--seed N] OUT\n"
            "       spuvec bench FILE...\n");
    return 2;
}
