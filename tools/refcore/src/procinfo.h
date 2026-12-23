// SPDX-License-Identifier: GPL-3.0-or-later
// Process memory figures and machine load from /proc.
#pragma once

#include <cstdio>
#include <string>

#include "types.h"

namespace refcore
{
struct MemoryUse { melonDS::u64 rssKb = 0, pssKb = 0, peakRssKb = 0; };

inline melonDS::u64 ProcField(const char* path, const char* key)
{
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    unsigned long long v = 0;
    std::string k(key);
    while (fgets(line, sizeof(line), f))
        if (std::string(line).rfind(k, 0) == 0) { sscanf(line + k.size(), "%llu", &v); break; }
    fclose(f);
    return v;
}

inline MemoryUse ReadMemoryUse()
{
    MemoryUse m;
    m.rssKb = ProcField("/proc/self/smaps_rollup", "Rss:");
    m.pssKb = ProcField("/proc/self/smaps_rollup", "Pss:");
    m.peakRssKb = ProcField("/proc/self/status", "VmHWM:");
    return m;
}

// "1min,5min,15min"
inline std::string LoadAverage()
{
    double a = 0, b = 0, c = 0;
    if (FILE* f = fopen("/proc/loadavg", "r"))
    {
        if (fscanf(f, "%lf %lf %lf", &a, &b, &c) != 3) a = b = c = 0;
        fclose(f);
    }
    char s[64];
    snprintf(s, sizeof(s), "%.2f,%.2f,%.2f", a, b, c);
    return s;
}
}
