// SPDX-License-Identifier: GPL-3.0-or-later
// Scenes built for the cases a game may never reach.
#pragma once

#include "scene.h"

namespace r3dvec
{
// Writes `frames` scenes and the reference's pictures of them.
bool WriteConstructed(const std::string& prefix, int frames, u64 seed);
}
