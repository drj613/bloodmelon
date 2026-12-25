// SPDX-License-Identifier: GPL-3.0-or-later
// Reaches the private members of the software renderer without patching the
// core: access checking does not apply to the arguments of an explicit
// template instantiation.
#pragma once

#include "GPU2D_Soft.h"
#include "GPU_Soft.h"

namespace r2dvec::peek
{
using melonDS::SoftRenderer;
using melonDS::SoftRenderer2D;
using melonDS::u32;
using melonDS::u8;

template <typename Tag, typename Tag::type Member>
struct Expose
{
    friend typename Tag::type Access(Tag) { return Member; }
};

#define R2DVEC_EXPOSE(Name, Class, Member, ...)                  \
    struct Name                                                  \
    {                                                            \
        using type = __VA_ARGS__;                                \
        friend type Access(Name);                                \
    };                                                           \
    template struct Expose<Name, &Class::Member>;

R2DVEC_EXPOSE(Output2D, SoftRenderer, Output2D, u32 (SoftRenderer::*)[2][256])
R2DVEC_EXPOSE(Output3D, SoftRenderer, Output3D, u32* SoftRenderer::*)
R2DVEC_EXPOSE(DrawScanlineA, SoftRenderer, DrawScanlineA, void (SoftRenderer::*)(u32, u32*))
R2DVEC_EXPOSE(DrawScanlineB, SoftRenderer, DrawScanlineB, void (SoftRenderer::*)(u32, u32*))
R2DVEC_EXPOSE(DoCapture, SoftRenderer, DoCapture, void (SoftRenderer::*)(u32))
R2DVEC_EXPOSE(ExpandColor, SoftRenderer, ExpandColor, void (SoftRenderer::*)(u32*))
R2DVEC_EXPOSE(ObjLine, SoftRenderer2D, OBJLine, u32 (SoftRenderer2D::*)[256])
R2DVEC_EXPOSE(ObjWindow, SoftRenderer2D, OBJWindow, u8 (SoftRenderer2D::*)[256])
R2DVEC_EXPOSE(NumSprites, SoftRenderer2D, NumSprites, u32 SoftRenderer2D::*)

#undef R2DVEC_EXPOSE
}
