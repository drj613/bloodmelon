// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GPU3D.h"

// Private members of the reference that the tool calls. Naming a private member in an
// explicit template instantiation is allowed, and hands out its member pointer.
namespace g3dvec
{
template <typename Tag, typename Tag::type Member> struct Expose
{
    friend typename Tag::type Get(Tag) { return Member; }
};

using Entry = decltype(std::declval<melonDS::GPU3D&>().CmdPIPE.Read());
struct FifoRead
{
    using type = Entry (melonDS::GPU3D::*)() noexcept;
    friend type Get(FifoRead);
};
template struct Expose<FifoRead, &melonDS::GPU3D::CmdFIFORead>;

struct FinishWork
{
    using type = void (melonDS::GPU3D::*)(melonDS::s32) noexcept;
    friend type Get(FinishWork);
};
template struct Expose<FinishWork, &melonDS::GPU3D::FinishWork>;
}
