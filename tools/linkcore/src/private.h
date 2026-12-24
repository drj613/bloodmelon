// SPDX-License-Identifier: GPL-3.0-or-later
// Core state that the core neither exposes nor saves, reached without patching
// it. An explicit template instantiation is allowed to name private members.
#pragma once

#include <cstring>
#include <vector>

#include "GPU3D.h"
#include "GPU3D_Soft.h"
#include "NDS.h"
#include "SPU.h"
#include "Wifi.h"
#include "WifiAP.h"

namespace lk
{
template <auto Member, typename Tag> struct Expose { friend auto PrivateMember(Tag) { return Member; } };
struct CmdFifoTag { friend auto PrivateMember(CmdFifoTag); };
struct CmdPipeTag { friend auto PrivateMember(CmdPipeTag); };
struct CmdStallTag { friend auto PrivateMember(CmdStallTag); };
struct WifiApTag { friend auto PrivateMember(WifiApTag); };
struct WifiRamTag { friend auto PrivateMember(WifiRamTag); };
struct WifiIoTag { friend auto PrivateMember(WifiIoTag); };
struct BlipLeftTag { friend auto PrivateMember(BlipLeftTag); };
struct BlipRightTag { friend auto PrivateMember(BlipRightTag); };
struct BlipTimerTag { friend auto PrivateMember(BlipTimerTag); };
struct LastSamplesTag { friend auto PrivateMember(LastSamplesTag); };
struct ColorBufferTag { friend auto PrivateMember(ColorBufferTag); };
template struct Expose<&melonDS::GPU3D::CmdFIFO, CmdFifoTag>;
template struct Expose<&melonDS::GPU3D::CmdPIPE, CmdPipeTag>;
template struct Expose<&melonDS::GPU3D::CmdStallQueue, CmdStallTag>;
template struct Expose<&melonDS::Wifi::WifiAP, WifiApTag>;
template struct Expose<&melonDS::Wifi::RAM, WifiRamTag>;
template struct Expose<&melonDS::Wifi::IO, WifiIoTag>;
template struct Expose<&melonDS::SPU::BlipLeft, BlipLeftTag>;
template struct Expose<&melonDS::SPU::BlipRight, BlipRightTag>;
template struct Expose<&melonDS::SPU::BlipTimer, BlipTimerTag>;
template struct Expose<&melonDS::SPU::OutputLastSamples, LastSamplesTag>;
template struct Expose<&melonDS::SoftRenderer3D::ColorBuffer, ColorBufferTag>;

// Renderer::Rend3D is protected; a derived class may name it.
struct RendererPeek : melonDS::Renderer
{
    static constexpr auto Rend3DMember() { return &RendererPeek::Rend3D; }
};

struct NdsPeek : melonDS::NDS
{
    // The registers NDS::Reset() and the savestate both leave alone.
    static std::vector<std::pair<void*, size_t>> Unsaved(melonDS::NDS& n)
    {
        return {
            {&(n.*(&NdsPeek::DivNumerator))[0], 8}, {&(n.*(&NdsPeek::DivDenominator))[0], 8},
            {&(n.*(&NdsPeek::DivQuotient))[0], 8},  {&(n.*(&NdsPeek::DivRemainder))[0], 8},
            {&(n.*(&NdsPeek::SqrtVal))[0], 8},      {&(n.*(&NdsPeek::SqrtRes)), 4},
            {&(n.*(&NdsPeek::KeyInput)), 4},
        };
    }
};

inline void ZeroMathRegisters(melonDS::NDS& n)
{
    auto regs = NdsPeek::Unsaved(n);
    for (size_t i = 0; i + 1 < regs.size(); i++) memset(regs[i].first, 0, regs[i].second);
}

// Each 3D command FIFO entry has three bytes of padding that carry whatever was
// on the stack, and savestates copy them raw. They are never read.
template <typename Fifo> void ZeroPadding(Fifo& fifo, int entries)
{
    auto* bytes = reinterpret_cast<melonDS::u8*>(&fifo); // Entries is FIFO's first member
    for (int i = 0; i < entries; i++) memset(bytes + i * 8 + 5, 0, 3);
}

inline void ZeroFifoPadding(melonDS::NDS& n)
{
    melonDS::GPU3D& g = n.GPU.GPU3D;
    ZeroPadding(g.*PrivateMember(CmdFifoTag{}), 256);
    ZeroPadding(g.*PrivateMember(CmdPipeTag{}), 4);
    ZeroPadding(g.*PrivateMember(CmdStallTag{}), 64);
}

// Wi-Fi RAM and registers, for hashing.
inline std::pair<std::pair<const void*, size_t>, std::pair<const void*, size_t>> WifiMemory(melonDS::NDS& n)
{
    auto& ram = n.Wifi.*PrivateMember(WifiRamTag{});
    auto& io = n.Wifi.*PrivateMember(WifiIoTag{});
    return {{ram, sizeof(ram)}, {io, sizeof(io)}};
}

// The emulated access point's counters are plain members after two pointers
// (its Wi-Fi and user data), which must not be copied.
inline std::pair<melonDS::u8*, size_t> AccessPoint(melonDS::NDS& n)
{
    auto* ap = n.Wifi.*PrivateMember(WifiApTag{});
    constexpr size_t skip = 2 * sizeof(void*);
    return {reinterpret_cast<melonDS::u8*>(ap) + skip, sizeof(melonDS::WifiAP) - skip};
}

// The audio resampler: two opaque blip_buf objects, each a header followed by
// its samples, plus the sample clock and the held output. Layout of blip_buf's
// header: two 64-bit fixed-point fields, then avail, size, integrator.
struct BlipHeader { unsigned long factor, offset; int avail, size, integrator; };
constexpr int kBlipExtraSamples = 18; // blip_buf's buf_extra

inline std::vector<std::pair<void*, size_t>> Resampler(melonDS::NDS& n)
{
    melonDS::SPU& s = n.SPU;
    auto blip = [](void* p)
    {
        size_t bytes = sizeof(BlipHeader) + (static_cast<BlipHeader*>(p)->size + kBlipExtraSamples) * sizeof(int);
        return std::pair<void*, size_t>{p, bytes};
    };
    return {blip(s.*PrivateMember(BlipLeftTag{})), blip(s.*PrivateMember(BlipRightTag{})),
            {&(s.*PrivateMember(BlipTimerTag{})), sizeof(int)},
            {&(s.*PrivateMember(LastSamplesTag{}))[0], 2 * sizeof(melonDS::s16)}};
}

// The software rasteriser draws the next frame's 3D layer before the frame
// boundary, and the savestate does not carry it.
inline std::pair<void*, size_t> Picture3D(melonDS::NDS& n)
{
    auto& three = static_cast<melonDS::SoftRenderer3D&>(*(n.GPU.GetRenderer().*RendererPeek::Rend3DMember()));
    auto& buffer = three.*PrivateMember(ColorBufferTag{});
    return {buffer, sizeof(buffer)};
}

inline void SaveExtras(melonDS::NDS& n, std::vector<melonDS::u8>& out)
{
    auto add = [&](const void* p, size_t len)
    { out.insert(out.end(), (const melonDS::u8*)p, (const melonDS::u8*)p + len); };
    for (auto& r : NdsPeek::Unsaved(n)) add(r.first, r.second);
    for (auto& r : Resampler(n)) add(r.first, r.second);
    auto picture = Picture3D(n);
    add(picture.first, picture.second);
    auto ap = AccessPoint(n);
    add(ap.first, ap.second);
}

inline bool LoadExtras(melonDS::NDS& n, const melonDS::u8* data, size_t len)
{
    auto regs = NdsPeek::Unsaved(n);
    for (auto& r : Resampler(n)) regs.push_back(r);
    regs.push_back(Picture3D(n));
    auto ap = AccessPoint(n);
    size_t want = ap.second;
    for (auto& r : regs) want += r.second;
    if (want != len) return false;
    for (auto& r : regs) { memcpy(r.first, data, r.second); data += r.second; }
    memcpy(ap.first, data, ap.second);
    return true;
}
}
