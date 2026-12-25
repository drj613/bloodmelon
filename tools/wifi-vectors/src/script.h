// SPDX-License-Identifier: GPL-3.0-or-later
// What the cases say to a console: seeded values, frames and the usual setup.
#pragma once

#include <array>
#include <random>

#include "rig.h"

namespace wifivec
{

using Mac = std::array<u8, 6>;

struct Script
{
    Script(Rig& rig, u32 seed) : r(rig), rng(seed) {}

    Rig& r;
    std::mt19937 rng;

    Mac mine = {0x00, 0x09, 0xBF, 0x11, 0x22, 0x33};
    Mac bssid = {0x00, 0x09, 0xBF, 0x44, 0x55, 0x66};
    Mac other = {0x00, 0x09, 0xBF, 0x77, 0x88, 0x99};
    Mac broadcast = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    Mac cmd = {0x03, 0x09, 0xBF, 0x00, 0x00, 0x00};
    Mac reply = {0x03, 0x09, 0xBF, 0x00, 0x00, 0x10};
    Mac ack = {0x03, 0x09, 0xBF, 0x00, 0x00, 0x03};

    u32 Rnd(u32 n) { return n ? rng() % n : 0; }
    u32 Value();
    Bytes Body(u32 n);

    void PowerOn();
    // Tunes to channel 1..14 through the RF registers. `miss` 1 or 2 flips a
    // bit of the channel's first or second word, so that no channel matches.
    void Tune(int channel, int miss = 0);
    void Addresses();       // writes mine and bssid to the unit
    void RxBuffer(u32 begin, u32 end);
    void PutWord(u32 at, u16 value);
    // A transmit header and frame in RAM. `length` is the header's, -1 for the
    // frame and its checksum.
    void PutFrame(u32 at, const Bytes& mpdu, u16 rate, u8 noSequence = 0, int length = -1);
    void PutCommand(u32 at, u16 clients, u16 clientTime, u32 length, u16 rate);

    Bytes Mpdu(u16 control, const Mac& a1, const Mac& a2, const Mac& a3, u16 sequence, const Bytes& body);
    Bytes DataFrame(u32 size);
    Bytes DataFrameTo(const Mac& to, u32 size);
    // A received packet: the 12 bytes of header and the frame.
    Bytes Packet(const Bytes& mpdu, u16 rate);
    Bytes AnyPacket();
    void Drain(u32 words);      // reads the receive data port
};

}
