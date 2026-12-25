// SPDX-License-Identifier: GPL-3.0-or-later
// Oracle log: everything a core with only the two CPUs, their memories and
// timing cannot work out for itself. Format and rules are in README.md.
#pragma once

#include <memory>
#include <string>

#include "machine.h"

namespace melonDS { struct NDSArgs; }

namespace refcore
{
struct Options;

// Main, shared and ARM7 work RAM and the BIOS: what a CPU can access without
// leaving its own memories. (The TCMs never reach the bus.)
inline bool LocalAccess(int cpu, u32 addr, bool write)
{
    u32 top = addr >> 24;
    if (top == 0x02 || top == 0x03) return true;
    if (write) return false;
    return cpu ? addr < 0x4000 : (addr & 0xFFFFF000) == 0xFFFF0000;
}

// A console that can log (hooks build only, else null). Recording is off until
// StartOracle.
std::unique_ptr<melonDS::NDS> MakeRecordConsole(melonDS::NDSArgs&& args);

// Starts logging into `path`; `frame` is the number of the next frame.
bool StartOracle(melonDS::NDS& nds, const std::string& path, u64 frame);
void OracleEndFrame(melonDS::NDS& nds, u64 frame);
// Closes the log. False if any write failed.
bool FinishOracle();

int CmdReplay(const Options&);
}
