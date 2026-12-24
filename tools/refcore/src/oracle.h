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
