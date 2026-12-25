// SPDX-License-Identifier: GPL-3.0-or-later
// What the patched copy of GPU3D.cpp calls. The hooks only read the engine.
#pragma once

#include <cstdint>

namespace melonDS { class GPU3D; }

namespace geometry_hooks
{
enum class Event { Command, FinishWork, VBlank };

// Set when GPU3D.cpp reaches C++ that has no defined result: a clip that divides by
// zero or makes more than 10 vertices. The patch keeps the program running.
inline bool Undefined = false;

// Null unless something records.
inline void (*Before)(melonDS::GPU3D&, Event, uint32_t command, uint32_t param) = nullptr;
inline void (*After)(melonDS::GPU3D&, Event) = nullptr;

struct Scope
{
    melonDS::GPU3D& gpu;
    Event event;
    Scope(melonDS::GPU3D& gpu, Event event, uint32_t command, uint32_t param)
        : gpu(gpu), event(event)
    {
        if (Before) Before(gpu, event, command, param);
    }
    ~Scope()
    {
        if (After) After(gpu, event);
    }
};
}
