// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

#include "stream.h"

namespace vramvec
{
// Records the constructed scene groups, or only the group named `only`; false if there
// is none of that name.
bool RecordScenes(melonDS::NDS& nds, Writer& out, const std::string& only);
}
