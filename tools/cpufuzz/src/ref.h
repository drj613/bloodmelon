// SPDX-License-Identifier: GPL-3.0-or-later
// The unchanged melonDS interpreter, driven one instruction at a time.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "format.h"

namespace cpufuzz
{
// Handler names in file order: the ARM table's, then the Thumb table's, then A_BLX_IMM.
const std::vector<std::string>& HandlerNames();

class Ref
{
public:
    // Builds the console and a snapshot per profile. Fills in each profile's
    // derived CP15 fields (TCM size and base, exception base) if `derive`,
    // otherwise requires them to match.
    bool Setup(std::vector<Profile>& profiles, bool derive, std::string& err);

    // Fills v.pre's pipeline and fetch timing the way a jump to v.address does.
    // Needs cpu, thumb, profile, address, pre registers and pre_mem.
    // False if the jump left the CPU somewhere else (a prefetch abort).
    bool FillPipeline(Vector& v);

    // Runs the one instruction described by `in` (the fields a vector has before
    // it ran) and writes the whole vector with its results to `out`.
    // False if memory changed in more words than a vector can hold.
    bool Run(const Vector& in, Vector& out);

    // The bus timing tables of a console after reset, as ranges of equal entries.
    // Every cycle count in a vector follows from these and the CP15 state.
    std::string BusTimings() const;

    // Dispatches counted inside the core's own tables, per handler. cpu is 9 or 7.
    const std::vector<u64>& Hits(int cpu) const;

    Ref();
    ~Ref();
    struct Impl;

private:
    std::unique_ptr<Impl> P;
};
}
