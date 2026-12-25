// SPDX-License-Identifier: GPL-3.0-or-later
// Constructed frames that drive the renderer through its modes. No CPU runs:
// registers and memory are written directly and the per-line steps are called
// in the order GPU::StartScanline and GPU::StartHBlank call them.
#pragma once

#include <string>

#include "record.h"

namespace r2dvec
{
// Records every scene, or only the one named `only`. False if no scene matches.
bool RecordScenes(melonDS::NDS& nds, Recorder& recorder, Writer& out, const std::string& only);
}
