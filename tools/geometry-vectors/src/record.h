// SPDX-License-Identifier: GPL-3.0-or-later
// Turns what the hooks see into records.
#pragma once

#include "vectors.h"

namespace g3dvec
{
// Writes the magic and a snapshot of `gpu` to `out`, then records every command,
// FinishWork and VBlank until Stop. `powerOn` says nothing has run on the console.
void StartRecording(melonDS::GPU3D& gpu, std::vector<u32>& out, bool powerOn);
void StopRecording();
// Resets the console's geometry engine, powers it again and records that.
void RecordReset(melonDS::GPU3D& gpu);

struct Totals
{
    u64 commands = 0, vblanks = 0, vertices = 0, polygons = 0;
};
Totals RecordedTotals();
}
