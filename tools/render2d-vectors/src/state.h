// SPDX-License-Identifier: GPL-3.0-or-later
// The reference core's 2D state as it appears in a vector file.
#pragma once

#include "GPU2D_Soft.h"
#include "NDS.h"
#include "stream.h"

namespace r2dvec
{
void PutState(Blob& out, const melonDS::GPU2D& engine);
void GetState(Reader& in, melonDS::GPU2D& engine);
void PutSprites(Blob& out, melonDS::SoftRenderer2D& renderer);
void GetSprites(Reader& in, melonDS::SoftRenderer2D& renderer);

// Where the core holds `region` at `offset`, good for one 512-byte block.
// Line3d is not core memory.
u8* Memory(melonDS::GPU& gpu, Region region, u32 offset);

// One register write, window step or per-line register update on `engine`.
void Apply(melonDS::GPU& gpu, melonDS::GPU2D& engine, StepOp op, u32 addr, u32 value);
}
