// SPDX-License-Identifier: GPL-3.0-or-later
// Observing hooks compiled into the patched core copy (REFCORE_HOOKS=ON only).
// Every hook only reads emulator state. A null pointer means "off".
#pragma once

#ifdef REFCORE_HOOKS
#include <cstdint>

namespace melonDS { class ARM; }

namespace refcore_hooks
{
enum EventKind : uint32_t
{
    Event_IRQSet = 1,   // a = cpu, b = irq number
    Event_IRQTaken,     // a = cpu, b = R15 at entry
    Event_DMAStart,     // a = cpu<<8 | channel, b = source, c = destination (d = control)
    Event_Scheduler,    // a = event id, b = function id, c = parameter
    Event_IOWrite,      // a = cpu<<8 | width in bits, b = address, c = value
};

// Called with the instruction already fetched and not yet executed.
extern void (*Insn)(melonDS::ARM* cpu);
extern void (*Event)(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
extern void (*Audio)(int16_t left, int16_t right);
// The scheduler calls Execute() on a CPU (begin) and returns from it.
extern void (*Turn)(uint32_t cpu, bool begin);
}

#define REFCORE_INSN(cpu) \
    do { if (refcore_hooks::Insn) [[unlikely]] refcore_hooks::Insn(cpu); } while (0)
#define REFCORE_EVENT(kind, a, b, c, d) \
    do { if (refcore_hooks::Event) [[unlikely]] refcore_hooks::Event(refcore_hooks::kind, a, b, c, d); } while (0)
#define REFCORE_AUDIO(l, r) \
    do { if (refcore_hooks::Audio) [[unlikely]] refcore_hooks::Audio(l, r); } while (0)
#define REFCORE_TURN(cpu, begin) \
    do { if (refcore_hooks::Turn) [[unlikely]] refcore_hooks::Turn(cpu, begin); } while (0)
#endif
