// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

#include "format.h"
#include "ref.h"

namespace cpufuzz
{
std::vector<Profile> BuiltinProfiles();

// The two fields of a vector that the reference does not report: which post
// registers are not defined (ignore_mask) and which compiler-dependent code the
// result rests on (ub_mask). Both follow from a vector that has been run.
// False: the result cannot be recorded at all (the PC would be undefined).
bool Marks(const Vector& ran, u32& ignore_mask, u32& ub_mask);

// Runs every request on the reference and returns the vectors. `scale`
// multiplies the number of random vectors; the directed sets do not change.
bool Generate(Ref& ref, const std::vector<Profile>& profiles, u64 seed, u32 scale,
              std::vector<Vector>& out, std::string& err);
}
