// SPDX-License-Identifier: GPL-3.0-or-later
// Reading a vector file back: on the reference renderer, or for statistics.
#pragma once

#include <string>

namespace r2dvec
{
// Runs every call in the file on the reference renderer again and compares.
// This checks that a record holds every input of its call. Prints user-space
// instructions and cycles per frame for each kind of call, over `rounds` passes.
int Replay(const std::string& path, int rounds);

// How often the inputs of a line are the ones of the frame before.
int Stats(const std::string& path);
}
