// SPDX-License-Identifier: GPL-3.0-or-later
#include "script.h"

#include <algorithm>

#include "SPI.h"

namespace wifivec
{

u32 Script::Value()
{
    switch (Rnd(6))
    {
    case 0: return 0;
    case 1: return 0xFFFF;
    case 2: return 1u << Rnd(16);
    case 3: return Rnd(16);
    default: return Rnd(0x10000);
    }
}

Bytes Script::Body(u32 n)
{
    Bytes b(n);
    for (u8& v : b) v = (u8)rng();
    return b;
}

void Script::PowerOn()
{
    r.PowCnt(2);
    r.W(0x036, 0);
    // without this the transceiver is held off, and whatever wakes it (a command
    // does) puts it to sleep instead
    r.W(0x004, 1);
    r.W(0x048, 2);
    r.TickUntil([&] { return !(r.Io(0x03C) & 0x200); }, 1000);
    r.W(0x048, 0);
}

void Script::Tune(int channel, int miss)
{
    const u8* fw = r.c[r.side].nds->SPI.GetFirmware().Buffer();
    size_t i = channel - 1;
    if (r.firmware.rfChipType == 3)
    {
        u8 index[2] = {fw[278], fw[293]};
        u8 data[2] = {fw[279 + i], fw[294 + i]};
        for (int k = 0; k < 2; k++)
        {
            r.W(0x17E, (u16)(index[k] << 8 | (u8)(data[k] ^ (miss == k + 1 ? 0x10 : 0))));
            r.W(0x17C, 5);
        }
        return;
    }
    for (int k = 0; k < 2; k++)
    {
        const u8* e = fw + 242 + 6 * i + 3 * k;
        u32 value = e[0] | e[1] << 8 | (e[2] & 3) << 16;
        u32 index = fw[242 + 3 * k + 2] >> 2;
        if (miss == k + 1) value ^= 0x10;
        r.W(0x17E, (u16)value);
        r.W(0x17C, (u16)(index << 2 | value >> 16));
    }
}

void Script::Addresses()
{
    for (int i = 0; i < 3; i++)
    {
        r.W(0x018 + 2 * i, (u16)(mine[2 * i] | mine[2 * i + 1] << 8));
        r.W(0x020 + 2 * i, (u16)(bssid[2 * i] | bssid[2 * i + 1] << 8));
    }
}

void Script::RxBuffer(u32 begin, u32 end)
{
    r.W(0x050, (u16)(0x4000 | begin));
    r.W(0x052, (u16)(0x4000 | end));
    r.W(0x056, (u16)(begin >> 1));
    r.W(0x030, 0x8001);
    r.W(0x05A, (u16)(begin >> 1));
    r.W(0x058, (u16)begin);
    r.W(0x062, 0);
    r.W(0x064, 0);
}

void Script::PutWord(u32 at, u16 value) { r.W(0x4000 + (at & 0x1FFE), value); }

void Script::PutFrame(u32 at, const Bytes& mpdu, u16 rate, u8 noSequence, int length)
{
    if (length < 0) length = (int)mpdu.size() + 4;
    PutWord(at + 0, 0);
    PutWord(at + 2, 0);
    PutWord(at + 4, noSequence);
    PutWord(at + 6, 0);
    PutWord(at + 8, rate);
    PutWord(at + 10, (u16)length);
    for (size_t i = 0; i < mpdu.size(); i += 2)
    {
        u16 v = mpdu[i] | (i + 1 < mpdu.size() ? mpdu[i + 1] << 8 : 0);
        PutWord(at + 12 + (u32)i, v);
    }
}

void Script::PutCommand(u32 at, u16 clients, u16 clientTime, u32 length, u16 rate)
{
    Bytes body = Body(std::max<u32>(4, length > 28 ? length - 28 : 4));
    body[0] = (u8)clientTime;
    body[1] = (u8)(clientTime >> 8);
    body[2] = (u8)clients;
    body[3] = (u8)(clients >> 8);
    PutFrame(at, Mpdu(0x0228, cmd, mine, mine, 0, body), rate, 0, (int)length);
}

Bytes Script::Mpdu(u16 control, const Mac& a1, const Mac& a2, const Mac& a3, u16 sequence, const Bytes& body)
{
    Bytes f = {(u8)control, (u8)(control >> 8), 0, 0};
    f.insert(f.end(), a1.begin(), a1.end());
    f.insert(f.end(), a2.begin(), a2.end());
    f.insert(f.end(), a3.begin(), a3.end());
    f.push_back((u8)(sequence << 4));
    f.push_back((u8)(sequence >> 4));
    f.insert(f.end(), body.begin(), body.end());
    return f;
}

Bytes Script::DataFrame(u32 size)
{
    Bytes f = Mpdu(0x0008, other, mine, bssid, 0, Body(size > 24 ? size - 24 : 0));
    f.resize(std::max<u32>(size, 2));
    return f;
}

Bytes Script::DataFrameTo(const Mac& to, u32 size)
{
    Bytes f = Mpdu(0x0208, to, bssid, other, (u16)Rnd(4096), Body(size > 24 ? size - 24 : 0));
    f.resize(size);
    return f;
}

Bytes Script::Packet(const Bytes& mpdu, u16 rate)
{
    size_t n = std::min<size_t>(mpdu.size(), 2048 - 12);
    Bytes p(12, 0);
    p[8] = (u8)rate;
    p[9] = (u8)r.Field(at::CurChannel, 1);
    p[10] = (u8)n;
    p[11] = (u8)(n >> 8);
    p.insert(p.end(), mpdu.begin(), mpdu.begin() + n);
    return p;
}

Bytes Script::AnyPacket()
{
    const Mac* all[] = {&mine, &bssid, &other, &broadcast, &cmd, &reply, &ack};
    u16 control = (u16)Rnd(0x10000);
    return Packet(Mpdu(control, *all[Rnd(7)], *all[Rnd(7)], *all[Rnd(7)], (u16)Rnd(8), Body(Rnd(100))),
                  Rnd(2) ? 0x14 : 0x0A);
}

void Script::Drain(u32 words)
{
    for (u32 i = 0; i < words; i++) r.R(0x060);
}

}
