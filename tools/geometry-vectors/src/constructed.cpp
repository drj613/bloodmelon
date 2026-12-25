// SPDX-License-Identifier: GPL-3.0-or-later
#include "constructed.h"

#include <algorithm>
#include <memory>

#include "expose.h"
#include "hooks.h"
#include "record.h"

using melonDS::GPU3D;

namespace g3dvec
{
namespace
{
struct Random
{
    u64 state;
    u32 Next()
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return u32(state >> 16);
    }
    u32 Below(u32 n) { return Next() % n; }
    s32 Between(s32 lo, s32 hi) { return lo + s32(Below(u32(hi - lo) + 1)); }
    bool Chance(u32 percent) { return Below(100) < percent; }
};

constexpr u32 kFar = 1u << 12, kOneDot = 1u << 13;

class Stream
{
public:
    Stream(GPU3D& gpu, u64 seed) : Gpu(gpu), Rng{seed * 0x9E3779B97F4A7C15ull + 1} {}

    Random& Rand() { return Rng; }

    void Command(u32 command, u32 param = 0)
    {
        decltype(Gpu.CmdPIPE.Read()) entry{};
        entry.Command = command;
        entry.Param = param;
        Gpu.CmdPIPE.Write(entry);
        Gpu.ExecuteCommand();
    }

    // A command with several parameters, one FIFO entry each. Now and then another
    // command gets between them.
    void Command(u32 command, const std::vector<u32>& params)
    {
        for (u32 p : params)
        {
            if (Rng.Chance(1)) Interrupt();
            Command(command, p);
        }
    }

    // Commands with one parameter or none leave the collected parameters alone. An
    // entry of another long command adds to them.
    void Interrupt()
    {
        switch (Rng.Below(6))
        {
        case 0: Command(0x10, Rng.Below(4)); break;
        case 1: Command(0x20, Rng.Next()); break;
        case 2: Command(0x15); break;
        case 3: Command(0x25, Coordinate() | (Coordinate() << 16)); break;
        case 4: Command(Rng.Below(256), Rng.Next()); break;
        default:
        {
            const u32 ids[] = {0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x23, 0x70, 0x71};
            Command(ids[Rng.Below(10)], Value());
            break;
        }
        }
    }

    // What the scheduler does between commands.
    void Outside()
    {
        switch (Rng.Below(9))
        {
        case 0:
        case 1:
        case 2: Gpu.CycleCount -= Rng.Between(1, 40); break;
        case 3: Idle(Rng.Chance(70) ? Rng.Between(0, 12) : Rng.Between(0, 600)); break;
        case 4: Gpu.Read32(0x04000640 + Rng.Below(16) * 4); break;
        case 5: Gpu.Write16(0x04000600, 0x8000); break;
        case 6: Gpu.Write16(0x04000060, Rng.Next() & 0x7FFF); break;
        case 7: Gpu.Write16(0x04000610, Rng.Chance(50) ? Rng.Below(8) : Rng.Next()); break;
        default:
            Gpu.GXStat = (Gpu.GXStat & ~0xC800C001) | (Rng.Next() & 0x0800C001);
            break;
        }
    }

    void Reset() { RecordReset(Gpu); }

    // DISP_1DOT_DEPTH. Returns the W up to which one-dot polygons are kept.
    u32 OneDotDepth(u32 depth)
    {
        Gpu.Write16(0x04000610, depth);
        return depth * 0x200 + 0x1FF;
    }

    // The FIFO runs dry for this many cycles.
    void Idle(s32 cycles) { (Gpu.*Get(FinishWork{}))(cycles); }

    // A box wide and deep enough that only its top or bottom face reaches the view.
    void Slab()
    {
        for (u32 mode : {0u, 2u})
        {
            Command(0x10, mode);
            Command(0x15);
        }
        Command(0x29, Attributes() | kFar);
        Command(0x40, 0);
        const bool top = Rng.Chance(50);
        const u16 y = top ? u16(-0x2000) : u16(-0x800);
        const u16 height = top ? 0x2000 : 0x1000;
        Command(0x70, std::vector<u32>{0xC000u | (u32(y) << 16), 0xC000u | (0x7FFFu << 16),
                                       u32(height) | (0x7FFFu << 16)});
    }

    // A number for a matrix or a position: mostly small, sometimes anything.
    u32 Value()
    {
        switch (Rng.Below(8))
        {
        case 0: return 0;
        case 1: return Rng.Chance(50) ? 0x1000 : u32(-0x1000);
        case 2:
        case 3:
        case 4: return Rng.Between(-0x2000, 0x2000);
        case 5: return Rng.Between(-0x80000, 0x80000);
        case 6: return Rng.Chance(50) ? 0x7FFFFFFF : 0x80000000;
        default: return Rng.Next();
        }
    }

    u32 Coordinate()
    {
        if (Rng.Chance(3)) return Rng.Chance(50) ? 0x7FFF : 0x8000;
        if (Rng.Chance(5)) return 0;
        return u16(Rng.Between(-Span, Span));
    }

    u32 Ten(s32 lo, s32 hi) { return u32(Rng.Between(lo, hi)) & 0x3FF; }
    u32 Triple() { return Rng.Chance(20) ? Rng.Next() : Ten(-512, 511) | (Ten(-512, 511) << 10) | (Ten(-512, 511) << 20); }

    void Matrix(u32 command)
    {
        const int sizes[] = {16, 12, 16, 12, 9, 3, 3};
        std::vector<u32> params;
        for (int i = 0; i < sizes[command - 0x16]; i++) params.push_back(Value());
        Command(command, params);
    }

    // A matrix near the identity, so that what follows stays on screen.
    void Gentle(u32 command)
    {
        std::vector<u32> m;
        const int columns = command == 0x16 || command == 0x18 ? 4 : command == 0x1A ? 3 : 4;
        const int rows = command == 0x16 || command == 0x18 ? 4 : 3;
        for (int c = 0; c < columns; c++)
            for (int r = 0; r < rows; r++)
                m.push_back((c == r ? 0x1000 : 0) + Rng.Between(-0x300, 0x300));
        Command(command, m);
    }

    void Projection()
    {
        Command(0x10, 0);
        switch (Rng.Below(4))
        {
        case 0: Command(0x15); break;
        case 1: Gentle(0x16); break;
        case 2:
        case 3:
        {
            // perspective: W is -z
            const u32 f = Rng.Between(0x800, 0x3000);
            const s32 near = Rng.Between(1, 0x2000), far = near + Rng.Between(0x100, 0x40000);
            const s32 a = -(s64(far + near) << 12) / (far - near);
            const s32 b = -(2 * s64(far) * near) / (far - near);
            Command(0x16, {f, 0, 0, 0, 0, f, 0, 0, 0, 0, u32(a), u32(-0x1000), 0, 0, u32(b), 0});
            break;
        }
        }
    }

    void ModelView()
    {
        Command(0x10, Rng.Chance(70) ? 2 : 1);
        if (Rng.Chance(70)) Command(0x15);
        if (Rng.Chance(75))
            Command(0x1C, {u32(Rng.Between(-0x800, 0x800)), u32(Rng.Between(-0x800, 0x800)),
                           u32(Rng.Between(-0x8000, 0x800))});
        if (Rng.Chance(40)) Gentle(0x1A);
        if (Rng.Chance(25))
            Command(0x1B, {u32(Rng.Between(-0x2000, 0x2000)), u32(Rng.Between(-0x2000, 0x2000)),
                           u32(Rng.Between(-0x2000, 0x2000))});
    }

    void Viewport()
    {
        if (Rng.Chance(70)) Command(0x60, 0xBFFF0000);
        else Command(0x60, Rng.Next());
    }

    u32 Attributes()
    {
        u32 attr = Rng.Next();
        if (Rng.Chance(75)) attr |= 0xC0;
        if (Rng.Chance(30)) attr |= kFar;
        if (Rng.Chance(30)) attr |= kOneDot;
        if (Rng.Chance(50)) attr = (attr & ~(0x1Fu << 16)) | (31u << 16);
        return attr;
    }

    void Lights()
    {
        for (u32 l = 0; l < 4; l++)
        {
            if (Rng.Chance(75)) Command(0x32, (l << 30) | Triple());
            if (Rng.Chance(60)) Command(0x33, (l << 30) | (Rng.Next() & 0x3FFFFFFF));
        }
        if (Rng.Chance(80)) Command(0x30, Rng.Next());
        if (Rng.Chance(80)) Command(0x31, Rng.Next());
        if (Rng.Chance(30))
        {
            std::vector<u32> table;
            for (int i = 0; i < 32; i++) table.push_back(Rng.Next());
            Command(0x34, table);
        }
    }

    // A vector matrix of twice the identity takes a light or a normal past the 11 bits
    // that lighting keeps. These parameters give a zero divisor for the specular
    // reciprocal, a z whose sign depends on when it is negated, and a specular level
    // whose square needs an 11th bit.
    void Doubled()
    {
        Command(0x10, 2);
        Command(0x17, {0x2000, 0, 0, 0, 0x2000, 0, 0, 0, 0x2000, 0, 0, 0});
        Command(0x32, 0x40000000 | (256u << 20));
        Command(0x32, 0x80000000 | (512u << 20));
        Command(0x32, 768); // x -256
        for (u32 l = 0; l < 3; l++) Command(0x33, (l << 30) | 0x7FFF);
        Command(0x30, 0);
        Command(0x31, 0x7FFF); // specular only, without the table
        Command(0x29, 0x001F00C7);
        Command(0x40, 0);
        for (u32 normal : {256u | (256u << 20), 256u << 20, 512u << 20})
        {
            Command(0x21, normal);
            Vertex();
        }
    }

    void Texture()
    {
        Command(0x2A, Rng.Next());
        Command(0x2B, Rng.Next());
        if (Rng.Chance(60))
        {
            Command(0x10, 3);
            if (Rng.Chance(20)) Matrix(0x16 + Rng.Below(7));
            else Gentle(0x16);
        }
    }

    // One vertex in any of the six formats.
    void Vertex()
    {
        switch (Rng.Below(8))
        {
        case 0:
        case 1: Command(0x23, {Coordinate() | (Coordinate() << 16), Coordinate()}); break;
        case 2:
        {
            const s32 reach = std::min(Span >> 6, 511);
            Command(0x24, Ten(-reach, reach) | (Ten(-reach, reach) << 10) | (Ten(-reach, reach) << 20));
            break;
        }
        case 3: Command(0x25, Coordinate() | (Coordinate() << 16)); break;
        case 4: Command(0x26, Coordinate() | (Coordinate() << 16)); break;
        case 5: Command(0x27, Coordinate() | (Coordinate() << 16)); break;
        default:
        {
            const s32 reach = std::min(Span >> 3, 511);
            Command(0x28, Ten(-reach, reach) | (Ten(-reach, reach) << 10) | (Ten(-reach, reach) << 20));
            break;
        }
        }
    }

    void VertexDetail()
    {
        if (Rng.Chance(30)) Command(0x20, Rng.Next());
        if (Rng.Chance(30)) Command(0x21, Triple());
        if (Rng.Chance(30)) Command(0x22, Rng.Next());
        if (Rng.Chance(2)) Command(0x29, Attributes());
        if (Rng.Chance(2)) Command(0x2A, Rng.Next());
        if (Rng.Chance(1)) Command(0x30, Rng.Next());
    }

    void Polygons(u32 mode, int vertices)
    {
        Command(0x29, Attributes());
        Command(0x40, mode | (Rng.Next() & ~3u));
        for (int i = 0; i < vertices; i++)
        {
            VertexDetail();
            Vertex();
            if (Rng.Chance(3)) Outside();
        }
        if (Rng.Chance(50)) Command(0x41);
    }

    void Swap()
    {
        Command(0x50, Rng.Next());
    }

    // Now and then without a swap before it, or with rendering off.
    void VBlank()
    {
        if (Rng.Chance(85)) Swap();
        if (Rng.Chance(5)) Gpu.SetEnabled(true, false);
        Gpu.VBlank();
        Gpu.SetEnabled(true, true);
        if (Rng.Chance(30)) Idle(Rng.Between(0, 500));
    }

    void SetSpan(s32 span) { Span = span; }

private:
    GPU3D& Gpu;
    Random Rng;
    s32 Span = 0x1800;
};

// Matrix commands in every mode, the stacks past both ends, and the tests.
void Matrices(Stream& s)
{
    Random& rng = s.Rand();
    for (int step = 0; step < 900; step++)
    {
        if (step == 450) s.Reset(); // with matrices, stacks and test results filled
        switch (rng.Below(14))
        {
        case 0: s.Command(0x10, rng.Next()); break;
        case 1: s.Command(0x11); break;
        case 2: s.Command(0x12, rng.Chance(70) ? rng.Below(3) : rng.Next()); break;
        case 3: s.Command(0x13, rng.Chance(80) ? rng.Below(4) : rng.Next()); break;
        case 4: s.Command(0x14, rng.Chance(80) ? rng.Below(4) : rng.Next()); break;
        case 5: s.Command(0x15); break;
        case 6:
        case 7: s.Matrix(0x16 + rng.Below(7)); break;
        case 8: s.Gentle(0x16 + rng.Below(5)); break;
        case 9:
            s.Command(0x71, {s.Coordinate() | (s.Coordinate() << 16), s.Coordinate()});
            break;
        case 10: s.Command(0x72, s.Triple()); break;
        case 11: s.Command(0x40, rng.Next()); s.Vertex(); s.Vertex(); s.Vertex(); break;
        case 12: s.Outside(); break;
        default:
            for (int i = rng.Between(2, 40), command = 0x11 + rng.Below(2); i; i--)
                s.Command(command, 1);
            break;
        }
    }
}

// Every polygon mode through perspective and orthographic views, across every plane.
void Geometry(Stream& s)
{
    Random& rng = s.Rand();
    for (int group = 0; group < 40; group++)
    {
        s.SetSpan(rng.Chance(60) ? 0x1800 : rng.Chance(50) ? 0x7FFF : 0x300);
        if (rng.Chance(40)) s.Projection();
        if (rng.Chance(50)) s.ModelView();
        if (rng.Chance(15)) s.Viewport();
        if (rng.Chance(10)) s.Lights();
        if (rng.Chance(20)) s.Texture();
        s.Polygons(rng.Below(4), rng.Between(2, 24));
        if (rng.Chance(10)) s.Outside();
        if (rng.Chance(6)) s.VBlank();
    }
    s.VBlank();
}

// Four lights, the shininess table and the three texture coordinate sources.
void Lighting(Stream& s)
{
    Random& rng = s.Rand();
    s.SetSpan(0x1000);
    for (int group = 0; group < 60; group++)
    {
        // reset keeps the specular reciprocals, which the next lights then use
        if (rng.Chance(3)) s.Reset();
        if (rng.Chance(10)) s.Doubled();
        s.Command(0x10, rng.Chance(60) ? 2 : 1);
        if (rng.Chance(30)) s.Command(0x15);
        if (rng.Chance(30)) s.Gentle(0x1A);
        if (rng.Chance(10)) s.Matrix(0x1A);
        s.Lights();
        if (rng.Chance(40)) s.Texture();
        s.Command(0x29, s.Attributes() | (rng.Chance(50) ? 0xF : 0));
        s.Command(0x40, rng.Below(4));
        for (int i = rng.Between(3, 30); i; i--)
        {
            s.Command(0x21, s.Triple());
            if (rng.Chance(5)) s.Idle(rng.Between(0, 8)); // while the normal is in flight
            if (rng.Chance(40)) s.Command(0x22, rng.Next());
            s.Vertex();
        }
    }
    s.VBlank();
}

// Long strips that wander in and out of the view, with culling of either side.
void Strips(Stream& s)
{
    Random& rng = s.Rand();
    for (int group = 0; group < 30; group++)
    {
        if (rng.Chance(30)) s.Projection();
        s.ModelView();
        const bool quads = rng.Chance(50);
        u32 attr = s.Attributes();
        if (rng.Chance(60)) attr |= 0xC0;
        else attr = (attr & ~0xC0u) | (rng.Chance(50) ? 0x40 : 0x80);
        s.Command(0x29, attr);
        s.Command(0x40, quads ? 3 : 2);

        s32 at[3] = {rng.Between(-0x1000, 0x1000), rng.Between(-0x1000, 0x1000), rng.Between(-0x800, 0x800)};
        const s32 pace = rng.Between(0x80, 0x900);
        for (int step = rng.Between(2, 30); step; step--)
        {
            for (int side = 0; side < 2; side++)
            {
                const u32 x = u16(at[0] + rng.Between(-pace / 4, pace / 4));
                const u32 y = u16(at[1] + (side ? pace : -pace));
                const u32 z = u16(at[2] + rng.Between(-pace / 2, pace / 2));
                if (rng.Chance(20)) s.Command(0x20, rng.Next());
                if (rng.Chance(8)) s.Vertex();
                else s.Command(0x23, {x | (y << 16), z});
            }
            for (int i = 0; i < 3; i++) at[i] = s16(at[i] + rng.Between(-pace, pace));
        }
        if (rng.Chance(8)) s.VBlank();
    }
    s.VBlank();
}

// W of zero and near it, one-dot polygons, coincident vertices and extreme matrices.
void Degenerate(Stream& s)
{
    Random& rng = s.Rand();
    for (int group = 0; group < 60; group++)
    {
        s.Command(0x10, 0);
        std::vector<u32> m(16, 0);
        switch (rng.Below(7))
        {
        case 0: // W from x, y or z, so it passes through zero
            m[0] = m[5] = m[10] = 0x1000;
            m[rng.Below(3) * 4 + 3] = rng.Chance(50) ? 0x1000 : s.Value();
            break;
        case 1: // a tiny W
            m[0] = m[5] = m[10] = rng.Between(0, 8);
            m[15] = rng.Between(0, 8);
            break;
        case 2: // a huge W, beyond 24 bits, and multiples of 2^24
            m[0] = m[5] = m[10] = 0x1000;
            m[15] = rng.Chance(50) ? 0x01000000u * rng.Between(1, 100) : rng.Next() & 0x7FFFFFFF;
            break;
        case 3: // one dot: a large W shrinks everything to the centre
            m[0] = m[5] = m[10] = 0x100;
            m[15] = rng.Between(0x100000, 0x7FFFFF);
            break;
        case 4: // every vertex at the centre, W at the one-dot limit or 1 above
            m[15] = s.OneDotDepth(rng.Below(0x8000)) + rng.Below(2);
            break;
        case 5: // W on either side of where the viewport division drops a bit
            m[0] = m[5] = m[10] = 0x1000;
            m[15] = 0xFFFF + rng.Below(2);
            break;
        default:
            for (u32& v : m) v = s.Value();
            break;
        }
        s.Command(0x16, m);
        s.Command(0x10, 2);
        s.Command(0x15);
        s.SetSpan(rng.Chance(30) ? 8 : rng.Chance(50) ? 0x1000 : 0x7FFF);
        if (rng.Chance(30)) s.Viewport();
        if (rng.Chance(30)) s.Outside();
        s.Command(0x29, s.Attributes() | 0xC0);
        s.Command(0x40, rng.Below(4));
        for (int i = rng.Between(3, 16); i; i--)
        {
            if (rng.Chance(25)) s.Command(0x28, 0); // the same place again
            else s.Vertex();
        }
        if (rng.Chance(8)) s.VBlank();
    }
    s.VBlank();
}

void BoxTests(Stream& s)
{
    Random& rng = s.Rand();
    for (int group = 0; group < 150; group++)
    {
        if (rng.Chance(20)) s.Projection();
        if (rng.Chance(30)) s.ModelView();
        if (rng.Chance(5)) { s.Command(0x10, rng.Below(4)); s.Matrix(0x16 + rng.Below(7)); }
        if (rng.Chance(30)) s.Command(0x29, s.Attributes()); // in force from the next BEGIN_VTXS
        if (rng.Chance(20)) s.Command(0x40, rng.Below(4));
        if (rng.Chance(20)) s.Vertex();
        if (rng.Chance(8)) s.Slab();
        s.SetSpan(rng.Chance(70) ? 0x2000 : 0x7FFF);
        std::vector<u32> box;
        for (int i = 0; i < 3; i++) box.push_back(s.Coordinate() | (s.Coordinate() << 16));
        s.Command(0x70, box);
        if (rng.Chance(20)) s.Outside();
    }
}

// Fills vertex RAM with quads, or polygon RAM with a strip, and goes past the end.
void FullRam(Stream& s, bool polygons)
{
    Random& rng = s.Rand();
    s.Command(0x10, 0);
    s.Command(0x15);
    s.Command(0x10, 2);
    s.Command(0x15);
    s.Command(0x60, 0xBFFF0000);
    for (int round = 0; round < 2; round++)
    {
        s.Command(0x29, 0x001F30C0);
        s.Command(0x40, polygons ? 2 : 1);
        const int vertices = polygons ? 2150 : 6300;
        for (int i = 0; i < vertices; i++)
        {
            if (rng.Chance(4)) s.Command(0x29, s.Attributes() | 0x30C0);
            if (rng.Chance(4)) s.Command(0x2A, rng.Next());
            if (rng.Chance(2)) s.Command(0x20, rng.Next());
            // a zigzag, so that neighbours make a triangle with some area
            const s32 x = -0xE00 + (i / 2 % 32) * 0xE0 + rng.Between(-40, 40);
            const s32 y = (polygons ? (i & 1) : ((i + 1) / 2 & 1)) * 0x300 - 0x800 + rng.Between(0, 0x900);
            s.Command(0x25, u32(u16(x)) | (u32(u16(y)) << 16));
        }
        s.VBlank();
    }
}

// Any command byte with any parameter, the undefined ones included.
void Soup(Stream& s)
{
    Random& rng = s.Rand();
    s.SetSpan(0x1800);
    for (int step = 0; step < 6000; step++)
    {
        const u32 kind = rng.Below(100);
        if (kind < 3) s.Outside();
        else if (kind < 4) s.VBlank();
        else if (kind < 25) s.Vertex();
        else
        {
            u32 command = rng.Chance(85) ? rng.Below(0x80) : rng.Below(256);
            // mostly one of the defined ones
            if (rng.Chance(70))
            {
                const u32 defined[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19,
                                       0x1A, 0x1B, 0x1C, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x29,
                                       0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x34, 0x40, 0x41, 0x60,
                                       0x70, 0x71, 0x72};
                command = defined[rng.Below(std::size(defined))];
            }
            s.Command(command, rng.Chance(50) ? rng.Next() : s.Value());
        }
    }
}

constexpr int kKinds = 9;

void Compose(Stream& s, int kind)
{
    switch (kind)
    {
    case 0: Matrices(s); break;
    case 1: Geometry(s); break;
    case 2: Lighting(s); break;
    case 3: Strips(s); break;
    case 4: Degenerate(s); break;
    case 5: BoxTests(s); break;
    case 6: FullRam(s, false); break;
    case 7: FullRam(s, true); break;
    case 8: Soup(s); break;
    }
}
}

bool WriteConstructed(const std::string& prefix, int files, u64 seed)
{
    int discarded[kKinds] = {};
    std::vector<u32> words;
    for (int file = 0; file < files; file++)
    {
        const int kind = file % kKinds;
        for (int attempt = 0;; attempt++)
        {
            if (attempt == 200)
            {
                std::fprintf(stderr, "file %d: every attempt reaches undefined C++\n", file);
                return false;
            }
            auto console = std::make_unique<melonDS::NDS>();
            GPU3D& gpu = console->GPU.GPU3D;
            gpu.Reset();
            gpu.SetEnabled(true, true);
            Stream stream(gpu, seed * 1000003 + u64(file) * 997 + attempt);
            words.clear();
            geometry_hooks::Undefined = false;
            StartRecording(gpu, words, true);
            Compose(stream, kind);
            StopRecording();
            if (!geometry_hooks::Undefined) break;
            discarded[kind]++;
        }
        if (!WriteWords(prefix + "." + std::to_string(file) + ".g3d", words)) return false;
    }
    const Totals totals = RecordedTotals();
    std::printf("%d files. Streams redrawn because the reference reached undefined C++, by kind:", files);
    for (int d : discarded) std::printf(" %d", d);
    std::printf("\nrecorded %llu commands, %llu vblanks (redrawn streams included)\n",
                static_cast<unsigned long long>(totals.commands),
                static_cast<unsigned long long>(totals.vblanks));
    return true;
}
}
