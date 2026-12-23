// SPDX-License-Identifier: GPL-3.0-or-later
// Reads protected core members without patching the core.
#pragma once

#include <cinttypes>
#include <cstdio>
#include <string>

#include "NDS.h"
#include "xxhash/xxhash.h"

namespace refcore
{
struct NdsPeek : melonDS::NDS
{
    static melonDS::u64 Sys(const melonDS::NDS& n) { return n.*(&NdsPeek::SysTimestamp); }

    // NDS::Reset() leaves the divider and square-root operand and result
    // registers untouched and savestates do not store them. Games read them
    // back (the values end up in main RAM), so they are pinned to zero even
    // when the heap is not.
    static void ClearMathRegisters(melonDS::NDS& n)
    {
        for (auto* reg : {&(n.*(&NdsPeek::DivNumerator))[0], &(n.*(&NdsPeek::DivDenominator))[0],
                          &(n.*(&NdsPeek::DivQuotient))[0], &(n.*(&NdsPeek::DivRemainder))[0],
                          &(n.*(&NdsPeek::SqrtVal))[0]})
            reg[0] = reg[1] = 0;
        n.*(&NdsPeek::SqrtRes) = 0;
    }

    // The same registers as raw bytes: DIV numerator, denominator, quotient,
    // remainder, SQRT value (u32[2] each), SQRT result, key input (u32 each)
    // and the specular reciprocal table (s32[4]).
    static void HashMathRegisters(melonDS::NDS& n, XXH64_state_t* st)
    {
        XXH64_update(st, n.*(&NdsPeek::DivNumerator), 8);
        XXH64_update(st, n.*(&NdsPeek::DivDenominator), 8);
        XXH64_update(st, n.*(&NdsPeek::DivQuotient), 8);
        XXH64_update(st, n.*(&NdsPeek::DivRemainder), 8);
        XXH64_update(st, n.*(&NdsPeek::SqrtVal), 8);
        XXH64_update(st, &(n.*(&NdsPeek::SqrtRes)), 4);
        XXH64_update(st, &(n.*(&NdsPeek::KeyInput)), 4);
        XXH64_update(st, n.GPU.GPU3D.SpecRecip, sizeof(n.GPU.GPU3D.SpecRecip));
    }

    // State that savestates do not carry, as it stands after a load into a
    // fresh console. Another core has to start from these values to match.
    static std::string Unsaved(melonDS::NDS& n)
    {
        auto u64of = [](const melonDS::u32 (&r)[2]) { return (melonDS::u64)r[1] << 32 | r[0]; };
        const auto& spec = n.GPU.GPU3D.SpecRecip;
        char buf[512];
        snprintf(buf, sizeof(buf),
                 "div_numer=%016" PRIx64 " div_denom=%016" PRIx64 " div_quot=%016" PRIx64 " div_rem=%016" PRIx64
                 " sqrt_val=%016" PRIx64 " sqrt_res=%08x key_input=%08x spec_recip=%d,%d,%d,%d",
                 u64of(n.*(&NdsPeek::DivNumerator)), u64of(n.*(&NdsPeek::DivDenominator)),
                 u64of(n.*(&NdsPeek::DivQuotient)), u64of(n.*(&NdsPeek::DivRemainder)),
                 u64of(n.*(&NdsPeek::SqrtVal)), n.*(&NdsPeek::SqrtRes), n.*(&NdsPeek::KeyInput),
                 spec[0], spec[1], spec[2], spec[3]);
        return buf;
    }
};

inline melonDS::u64 PeekSysTimestamp(const melonDS::NDS& n) { return NdsPeek::Sys(n); }
}
