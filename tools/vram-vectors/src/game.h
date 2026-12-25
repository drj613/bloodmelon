// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

#include "machine.h"

namespace vramvec
{
// Records `frames` frames of the ROM in `cfg` to `path`; returns the exit status.
int Game(refcore::Config cfg, unsigned long frames, const std::string& path);
}
