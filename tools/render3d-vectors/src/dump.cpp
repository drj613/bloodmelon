// SPDX-License-Identifier: GPL-3.0-or-later
#include "dump.h"

#include <cstring>
#include <map>

#include "GPU.h"
#include "NDS.h"
#include "reference.h"

namespace r3dvec
{
namespace
{
Scene Capture(melonDS::NDS& nds)
{
    melonDS::GPU3D& gpu3d = nds.GPU.GPU3D;
    Scene s;
    s.dispCnt = gpu3d.RenderDispCnt;
    s.alphaRef = gpu3d.RenderAlphaRef;
    std::memcpy(s.toon, gpu3d.RenderToonTable, sizeof s.toon);
    std::memcpy(s.edge, gpu3d.RenderEdgeTable, sizeof s.edge);
    s.fogColor = gpu3d.RenderFogColor;
    s.fogOffset = gpu3d.RenderFogOffset;
    s.fogShift = gpu3d.RenderFogShift;
    std::memcpy(s.fogDensity, gpu3d.RenderFogDensityTable, sizeof s.fogDensity);
    s.clearAttr1 = gpu3d.RenderClearAttr1;
    s.clearAttr2 = gpu3d.RenderClearAttr2;
    s.xPos = gpu3d.GetRenderXPos();

    std::map<const melonDS::Vertex*, u16> seen;
    for (u32 i = 0; i < gpu3d.RenderNumPolygons; i++)
    {
        const melonDS::Polygon& from = *gpu3d.RenderPolygonRAM[i];
        Polygon g;
        g.numVertices = from.NumVertices;
        for (u32 v = 0; v < from.NumVertices; v++)
        {
            const melonDS::Vertex* vertex = from.Vertices[v];
            auto [at, fresh] = seen.try_emplace(vertex, u16(s.vertices.size()));
            if (fresh)
                s.vertices.push_back({vertex->FinalPosition[0], vertex->FinalPosition[1],
                                      vertex->FinalColor[0], vertex->FinalColor[1],
                                      vertex->FinalColor[2], vertex->TexCoords[0],
                                      vertex->TexCoords[1]});
            g.vertices[v] = at->second;
            g.z[v] = from.FinalZ[v];
            g.w[v] = from.FinalW[v];
        }
        g.attr = from.Attr;
        g.texParam = from.TexParam;
        g.texPalette = from.TexPalette;
        if (from.WBuffer) g.flags |= kWBuffer;
        if (from.Degenerate) g.flags |= kDegenerate;
        if (from.FacingView) g.flags |= kFacingView;
        if (from.IsShadowMask) g.flags |= kShadowMask;
        if (from.IsShadow) g.flags |= kShadow;
        g.vTop = from.VTop;
        g.vBottom = from.VBottom;
        g.yTop = from.YTop;
        g.yBottom = from.YBottom;
        s.polygons.push_back(g);
    }
    return s;
}
}

bool DumpFrames(const DumpOptions& options)
{
    refcore::Machine machine;
    std::string err;
    if (!machine.Setup(options.console, err))
    {
        std::fprintf(stderr, "%s\n", err.c_str());
        return false;
    }

    Reference reference;
    VectorWriter writer(options.prefix);
    Picture picture;
    std::vector<u8> texels, palettes;
    u64 polygons = 0;
    int written = 0;
    for (int frame = 0; frame < options.frames; frame++)
    {
        machine.RunFrame();
        if (frame % options.every) continue;

        melonDS::NDS& nds = machine.Nds();
        Scene s = Capture(nds);
        const u8* texelBytes = nds.GPU.VRAMFlat_Texture;
        const u8* paletteBytes = nds.GPU.VRAMFlat_TexPal;
        const std::vector<u8> texelsNow(texelBytes, texelBytes + kTextureBytes);
        const std::vector<u8> palettesNow(paletteBytes, paletteBytes + kTexPalBytes);
        if (writer.StartsFile())
        {
            reference.Reset();
            texels.clear();
        }
        if (texels != texelsNow || palettes != palettesNow)
        {
            texels = texelsNow;
            palettes = palettesNow;
            s.flags |= kFrameHasTextures;
            s.texels = texels;
            s.palettes = palettes;
        }
        reference.Load(s);
        reference.Render();
        reference.Read(picture);
        if (!writer.Write(s, picture)) return false;
        polygons += s.polygons.size();
        written++;
    }
    std::printf("%d frames, %llu polygons\n", written, static_cast<unsigned long long>(polygons));
    return writer.Close();
}
}
