// SPDX-License-Identifier: GPL-3.0-or-later
#include "record.h"

#include "hooks.h"

using melonDS::GPU3D;
using geometry_hooks::Event;

namespace g3dvec
{
namespace
{
struct Recording
{
    std::vector<u32>* out = nullptr;
    u32 fields[kFields] = {};
    bool clipDirty = false;
    u32 command = 0, param = 0;
    u32 vertices = 0, polygons = 0, bank = 0;
    bool geometry = false;
    Totals totals;
} rec;

void Remember(GPU3D& g)
{
    for (u32 f = 0; f < kFields; f++) rec.fields[f] = ReadField(g, static_cast<Field>(f));
    rec.clipDirty = g.ClipMatrixDirty;
}

// Records what changed since the last record without the engine running.
void Changes(GPU3D& g)
{
    std::vector<u32>& out = *rec.out;
    for (u32 f = 0; f < kFields; f++)
    {
        const u32 value = ReadField(g, static_cast<Field>(f));
        if (value != rec.fields[f]) out.insert(out.end(), {kPoke, f, value});
    }
    if (rec.clipDirty && !g.ClipMatrixDirty)
    {
        out.push_back(kClipRead);
        SaveExpected(g, g.NumVertices, g.NumPolygons, out);
    }
}

void Before(GPU3D& g, Event event, u32 command, u32 param)
{
    Changes(g);
    rec.command = command;
    rec.param = param;
    rec.vertices = g.NumVertices;
    rec.polygons = g.NumPolygons;
    rec.bank = g.CurRAMBank;
    rec.geometry = g.GeometryEnabled;
}

void SaveStateHash(GPU3D& g, std::vector<u32>& out)
{
    static std::vector<u32> state;
    state.clear();
    SaveState(g, state);
    out.push_back(Hash(state.data(), state.size()));
}

void Lists(GPU3D& g, std::vector<u32>& out)
{
    out.push_back(g.RenderNumPolygons);
    for (u32 i = 0; i < g.RenderNumPolygons; i++)
        out.push_back(PolygonIndex(g, g.RenderPolygonRAM[i]));
    const u32 first = rec.bank ? 6144 : 0;
    out.push_back(rec.vertices);
    for (u32 i = 0; i < rec.vertices; i++) SaveVertex(g.VertexRAM[first + i], out);
    const u32 firstPolygon = rec.bank ? 2048 : 0;
    out.push_back(rec.polygons);
    for (u32 i = 0; i < rec.polygons; i++) SavePolygon(g, g.PolygonRAM[firstPolygon + i], out);
    SaveStateHash(g, out);
}

void After(GPU3D& g, Event event)
{
    std::vector<u32>& out = *rec.out;
    switch (event)
    {
    case Event::Command:
        out.insert(out.end(), {kCommand, rec.command, rec.param});
        SaveExpected(g, rec.vertices, rec.polygons, out);
        rec.totals.commands++;
        break;
    case Event::FinishWork:
        out.insert(out.end(), {kFinishWork, rec.param});
        SaveExpected(g, rec.vertices, rec.polygons, out);
        break;
    case Event::VBlank:
        // with the engine off, VBlank does nothing
        if (!rec.geometry) break;
        out.insert(out.end(), {kVBlank, rec.param});
        SaveExpected(g, g.NumVertices, g.NumPolygons, out);
        Lists(g, out);
        rec.totals.vblanks++;
        rec.totals.vertices += rec.vertices;
        rec.totals.polygons += rec.polygons;
        break;
    }
    Remember(g);
}
}

void StartRecording(GPU3D& g, std::vector<u32>& out, bool powerOn)
{
    rec.out = &out;
    out.insert(out.end(), {kMagic[0], kMagic[1]});
    if (powerOn) out.push_back(kPowerOn);
    out.insert(out.end(), {kSnapshot, 0});
    const size_t at = out.size();
    SaveState(g, out);
    out[at - 1] = out.size() - at;
    Remember(g);
    geometry_hooks::Before = Before;
    geometry_hooks::After = After;
}

void StopRecording()
{
    geometry_hooks::Before = nullptr;
    geometry_hooks::After = nullptr;
}

void RecordReset(GPU3D& g)
{
    Changes(g);
    g.Reset();
    g.SetEnabled(true, true);
    std::vector<u32>& out = *rec.out;
    out.push_back(kReset);
    SaveExpected(g, 0, 0, out);
    SaveStateHash(g, out);
    Remember(g);
}

Totals RecordedTotals() { return rec.totals; }
}
