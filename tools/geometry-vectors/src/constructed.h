// SPDX-License-Identifier: GPL-3.0-or-later
// Command streams built for the cases a game may never reach.
#pragma once

#include <string>

#include "vectors.h"

namespace g3dvec
{
// Writes `files` vector files `<prefix>.<n>.g3d`, each recorded from a fresh console.
// Seed and file number decide the commands.
bool WriteConstructed(const std::string& prefix, int files, u64 seed);
}
