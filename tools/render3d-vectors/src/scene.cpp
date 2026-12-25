// SPDX-License-Identifier: GPL-3.0-or-later
#include "scene.h"

#include <cstring>

namespace r3dvec
{
namespace
{
const char kMagic[8] = {'R', '3', 'D', 'V', 'E', 'C', '1', 0};
constexpr long kPictureBytes = 7L * kScreenPixels * 4;

template <typename T> void Put(std::FILE* f, const T& value)
{
    std::fwrite(&value, sizeof value, 1, f);
}
void PutWords(std::FILE* f, const std::vector<u32>& v) { std::fwrite(v.data(), 4, v.size(), f); }
template <typename T> bool Get(std::FILE* f, T& value)
{
    return std::fread(&value, sizeof value, 1, f) == 1;
}
}

bool VectorWriter::Write(const Scene& s, const Picture& p)
{
    if (!File)
    {
        std::string path = Prefix + "." + std::to_string(Index++) + ".r3d";
        File = std::fopen(path.c_str(), "wb");
        if (!File)
        {
            std::fprintf(stderr, "cannot create %s\n", path.c_str());
            return false;
        }
        Frames = 0;
        std::fwrite(kMagic, 1, 8, File);
        Put(File, Frames); // patched by Close
        Put(File, u32(0));
    }

    for (u32 v : {s.flags, s.dispCnt, s.alphaRef, s.fogColor, s.fogOffset, s.fogShift,
                  s.clearAttr1, s.clearAttr2, s.xPos})
        Put(File, v);
    Put(File, s.toon);
    Put(File, s.edge);
    Put(File, s.fogDensity);
    Put(File, u16(0));
    Put(File, u32(s.vertices.size()));
    Put(File, u32(s.polygons.size()));
    for (const Vertex& v : s.vertices)
    {
        Put(File, v.x); Put(File, v.y); Put(File, v.r); Put(File, v.g); Put(File, v.b);
        Put(File, v.s); Put(File, v.t);
    }
    for (const Polygon& g : s.polygons)
    {
        Put(File, g.numVertices); Put(File, g.vertices); Put(File, g.z); Put(File, g.w);
        Put(File, g.attr); Put(File, g.texParam); Put(File, g.texPalette); Put(File, g.flags);
        Put(File, g.vTop); Put(File, g.vBottom); Put(File, g.yTop); Put(File, g.yBottom);
    }
    if (s.flags & kFrameHasTextures)
    {
        std::fwrite(s.texels.data(), 1, kTextureBytes, File);
        std::fwrite(s.palettes.data(), 1, kTexPalBytes, File);
    }
    for (int layer = 0; layer < 2; layer++) PutWords(File, p.color[layer]);
    for (int layer = 0; layer < 2; layer++) PutWords(File, p.depth[layer]);
    for (int layer = 0; layer < 2; layer++) PutWords(File, p.attr[layer]);
    PutWords(File, p.lines);

    if (++Frames == kFramesPerFile) return Close();
    return !std::ferror(File);
}

bool VectorWriter::Close()
{
    if (!File) return true;
    std::fseek(File, 8, SEEK_SET);
    Put(File, Frames);
    bool ok = !std::ferror(File);
    ok = std::fclose(File) == 0 && ok;
    File = nullptr;
    if (!ok) std::fprintf(stderr, "error writing %s.%d.r3d\n", Prefix.c_str(), Index - 1);
    return ok;
}

bool ReadVectors(const std::string& path, std::vector<Scene>& scenes)
{
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f)
    {
        std::fprintf(stderr, "cannot open %s\n", path.c_str());
        return false;
    }
    char magic[8] {};
    u32 frames = 0, pad = 0;
    bool ok = Get(f, magic) && !std::memcmp(magic, kMagic, 8) && Get(f, frames) && Get(f, pad);
    for (u32 i = 0; ok && i < frames; i++)
    {
        Scene s;
        u32 head[9] {};
        u16 pad2 = 0;
        u32 numVertices = 0, numPolygons = 0;
        ok = Get(f, head) && Get(f, s.toon) && Get(f, s.edge) && Get(f, s.fogDensity)
             && Get(f, pad2) && Get(f, numVertices) && Get(f, numPolygons)
             && numVertices <= 6144 && numPolygons <= 2048;
        if (!ok) break;
        s.flags = head[0]; s.dispCnt = head[1]; s.alphaRef = head[2]; s.fogColor = head[3];
        s.fogOffset = head[4]; s.fogShift = head[5]; s.clearAttr1 = head[6]; s.clearAttr2 = head[7];
        s.xPos = head[8];
        s.vertices.resize(numVertices);
        s.polygons.resize(numPolygons);
        for (Vertex& v : s.vertices)
            ok = ok && Get(f, v.x) && Get(f, v.y) && Get(f, v.r) && Get(f, v.g) && Get(f, v.b)
                 && Get(f, v.s) && Get(f, v.t);
        for (Polygon& g : s.polygons)
            ok = ok && Get(f, g.numVertices) && Get(f, g.vertices) && Get(f, g.z) && Get(f, g.w)
                 && Get(f, g.attr) && Get(f, g.texParam) && Get(f, g.texPalette) && Get(f, g.flags)
                 && Get(f, g.vTop) && Get(f, g.vBottom) && Get(f, g.yTop) && Get(f, g.yBottom);
        if (s.flags & kFrameHasTextures)
        {
            s.texels.resize(kTextureBytes);
            s.palettes.resize(kTexPalBytes);
            ok = ok && std::fread(s.texels.data(), 1, kTextureBytes, f) == kTextureBytes
                 && std::fread(s.palettes.data(), 1, kTexPalBytes, f) == kTexPalBytes;
        }
        ok = ok && std::fseek(f, kPictureBytes, SEEK_CUR) == 0;
        scenes.push_back(std::move(s));
    }
    std::fclose(f);
    if (!ok) std::fprintf(stderr, "%s: not a vector file, or truncated\n", path.c_str());
    return ok;
}
}
