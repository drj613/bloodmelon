// SPDX-License-Identifier: GPL-3.0-or-later
// The software renderer, writing what each of its calls reads and produces.
#pragma once

#include <array>
#include <memory>

#include "GPU_Soft.h"
#include "NDS.h"
#include "stream.h"

namespace r2dvec
{
class Recorder final : public melonDS::SoftRenderer
{
public:
    Recorder(melonDS::NDS& nds, Writer& out);

    bool Recording = false;
    void Frame() { Out.Frame(); }

    void DrawScanline(u32 line) override;

    // Replaces the 3D renderer by one that returns Source3d.
    void UseFixedLines();
    std::array<u32, 256> Source3d {};

    // Apply a register step or read to `engine` and record it.
    void Step(melonDS::GPU2D& engine, StepOp op, u32 addr, u32 value);
    void Read(melonDS::GPU2D& engine, u8 width, u32 addr);
    // Records the state of `engine`, which the caller has just reset.
    void Fresh(melonDS::GPU2D& engine);
    // Records the LCDC banks as they are now and their hash: nothing outside the
    // captures may have written them.
    void HashLcdc();

private:
    class Tap;

    void CopyLcdc();
    // Keeps the VRAM dirty bits aside, so the ones capture sets can be told apart.
    void HideDirtyBits();
    u32 TakeCaptureBlock();

    melonDS::NDS& Nds;
    Writer& Out;
    std::array<melonDS::NonStupidBitField<128*1024/melonDS::VRAMDirtyGranularity>, 9> Hidden {};
    bool DirtyHidden = false;
    std::vector<u8> LcdcCopy;
};
}
