// SPDX-License-Identifier: GPL-3.0-or-later
// Scenes taken from a running console.
#pragma once

#include <string>

#include "machine.h"

namespace r3dvec
{
struct DumpOptions
{
    refcore::Config console;
    int frames = 0;
    int every = 1;
    std::string prefix;
};

// Runs the console and, every `every` frames, writes what the renderer would read along
// with the reference's picture of it.
bool DumpFrames(const DumpOptions& options);
}
