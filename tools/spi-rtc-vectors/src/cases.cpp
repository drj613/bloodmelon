// SPDX-License-Identifier: GPL-3.0-or-later
// The constructed cases: each register, command and limit on purpose, then
// random sessions over all of them.
#include <cstring>
#include <random>

#include "SPI_Firmware.h"
#include "rig.h"

namespace spirtc
{
using namespace melonDS;

namespace
{
constexpr u32 SPICNT = 0x040001C0, SPIDATA = 0x040001C2, CLOCK = 0x04000138, RCNT = 0x04000134;

// The command byte of clock register `reg`, sent lowest bit first as 0x6x or plain.
u8 Command(u32 reg, bool read, bool reversed)
{
    u8 plain = 0x06 | (reg << 4) | (read ? 0x80 : 0);
    const u8 rev[16] = {0x06, 0x86, 0x46, 0xC6, 0x26, 0xA6, 0x66, 0xE6, 0x16, 0x96, 0x56, 0xD6, 0x36, 0xB6, 0x76, 0xF6};
    if (reversed)
        for (int i = 0; i < 16; i++)
            if (rev[i] == plain) return 0x60 | i;
    return plain;
}

std::vector<u8> ClockRead(Rig& r, u8 command, int n)
{
    std::vector<u8> out;
    r.Select();
    r.Out(command);
    for (int i = 0; i < n; i++) out.push_back(r.In());
    r.Deselect();
    return out;
}

void ClockWrite(Rig& r, u8 command, const std::vector<u8>& bytes)
{
    r.Select();
    r.Out(command);
    for (u8 b : bytes) r.Out(b);
    r.Deselect();
}

void Status1(Rig& r, u8 v) { ClockWrite(r, Command(0, false, false), {v}); }
void Status2(Rig& r, u8 v) { ClockWrite(r, Command(4, false, false), {v}); }
void Alarm1(Rig& r, const std::vector<u8>& v) { ClockWrite(r, Command(1, false, false), v); }
void Alarm2(Rig& r, const std::vector<u8>& v) { ClockWrite(r, Command(5, false, false), v); }

// Loads the console's own state with some bytes of the block replaced.
void Poke(Rig& r, const std::vector<std::pair<u32, u8>>& bytes)
{
    std::vector<u8> s = r.State();
    for (auto& [at, v] : bytes) s[at] = v;
    r.Load(s);
}

void Poke32(Rig& r, u32 at, u32 v)
{
    Poke(r, {{at, v & 0xFF}, {at + 1, (v >> 8) & 0xFF}, {at + 2, (v >> 16) & 0xFF}, {at + 3, v >> 24}});
}

// Sets the sub-second count so that the `k`th tick from now counts a second.
void BeforeSecond(Rig& r, u32 k)
{
    Poke32(r, OffClockCount, (r.Peek32(OffClockCount) & ~0x7FFFu) + 0x8000 - k);
}

// The time, then one tick across the end of its second.
void Carry(Rig& r, int y, int mo, int d, int h, int mi, int s)
{
    r.SetDateTime(y, mo, d, h, mi, s);
    BeforeSecond(r, 1);
    r.Tick(1);
}

// -- the bus -----------------------------------------------------------------

void Bus(Rig& r)
{
    r.Case("bus: devices, baud rates, chip select");
    for (u32 dev = 0; dev < 4; dev++)
        for (u32 baud = 0; baud < 4; baud++)
            for (int hold = 0; hold < 2; hold++)
                for (int irq = 0; irq < 2; irq++)
                {
                    r.Cnt(0x8000 | (dev << 8) | (hold << 11) | (irq << 14) | baud);
                    r.Write(16, SPIDATA, dev == 2 ? 0xD0 : 0x9F);
                    r.Read(16, SPICNT);
                    r.Data();                           // busy
                    r.Write(16, SPIDATA, 0x55);         // ignored while busy
                    r.Done();
                    r.Read(16, SPICNT);
                    r.Data();
                    r.Cnt(0);
                }

    r.Case("bus: control register");
    r.Cnt(0xFFFF);
    r.Read(16, SPICNT);
    r.Read(32, SPICNT);
    r.Cnt(0x7FFF);
    r.Write(16, SPIDATA, 1);                            // disabled
    r.Data();
    r.Read(32, SPICNT);
    for (u32 a = SPICNT; a < SPICNT + 4; a++) { r.Read(8, a); r.Write(8, a, 0xC5); r.Read(16, SPICNT); }
    r.Done();
    // the data register byte by byte, on the touch screen
    r.Cnt(0x8A00);
    r.Write(8, SPIDATA, 0xE0);
    r.Done();
    for (int i = 0; i < 2; i++)
    {
        r.Write(8, SPIDATA, 0);
        r.Done();
        for (u32 a = SPICNT; a < SPICNT + 4; a++) r.Read(8, a);
    }
    r.Write(8, SPIDATA + 1, 0x90);
    r.Write(32, SPIDATA, 0x90);                         // neither sends
    r.Read(16, SPICNT);
    r.Cnt(0);
    r.Read(16, CLOCK + 1);
    r.Read(8, CLOCK + 1);
    // A 32-bit write sets the control register and then sends the byte.
    r.Write(32, SPICNT, 0x009F8900);
    r.Read(32, SPICNT);
    r.Cnt(0x8903);                                      // control write while busy keeps the busy bit
    r.Read(16, SPICNT);
    r.Done();
    r.Write(32, SPICNT, 0x00008900);
    r.Read(32, SPICNT);
    r.Done();
    r.Read(32, SPICNT);

    r.Case("bus: releasing the chip");
    for (u32 dev = 0; dev < 3; dev++)
        for (u32 other = 0; other < 4; other++)
        {
            u8 first = dev == 0 ? 0x04 : dev == 1 ? 0x9F : 0xD0;
            // held, then disabled: the device of the old value is released
            r.Byte(dev, first, true);
            r.Cnt(other << 8);
            r.Byte(dev, dev == 1 ? 0x00 : 0x84, true);
            r.Data();
            r.Cnt(0);
            // held, another device selected without disabling, then back
            r.Byte(dev, first, true);
            r.Cnt(0x8800 | (other << 8));
            r.Read(16, SPIDATA);
            r.Byte(dev, 0x00, true);
            r.Data();
            r.Cnt(0);
        }

    r.Case("bus: reset during a transfer");
    r.Byte(1, 0x06, true);
    r.Byte(1, 0x03, true);
    r.Cnt(0xC900);
    r.Write(16, SPIDATA, 0x05);
    r.Reset();
    r.Done();
    r.Read(32, SPICNT);
    r.Byte(1, 0x05, true);
    r.Byte(1, 0x00, false);
    r.Data();
}

// -- power management ----------------------------------------------------------

u8 PowerRead(Rig& r, u8 index)
{
    r.Byte(0, index | 0x80, true);
    r.Byte(0, 0, false);
    return r.Data();
}

void PowerWrite(Rig& r, u8 index, u8 val)
{
    r.Byte(0, index, true);
    r.Byte(0, val, false);
}

void Power(Rig& r)
{
    r.Case("power: registers and masks");
    for (u32 reg = 0; reg < 8; reg++) PowerRead(r, reg);
    for (u32 reg = 0; reg < 8; reg++)
        for (u8 val : {0xFF, 0x00, 0xA5, 0x5A})
        {
            // register 0 keeps bit 6 clear here; shutting down is its own case
            PowerWrite(r, reg, reg == 0 ? val & ~0x40 : val);
            PowerRead(r, reg);
            PowerRead(r, reg | 0x78);
        }
    r.Battery(false);
    PowerRead(r, 1);
    PowerWrite(r, 1, 0xFF);
    PowerRead(r, 1);
    r.Battery(true);
    PowerRead(r, 1);

    r.Case("power: bytes past the first");
    r.Byte(0, 0x02, true);
    r.Byte(0, 0x01, true);
    r.Byte(0, 0x00, true);                              // the position never advances
    r.Byte(0, 0x01, true);
    r.Data();
    Poke32(r, OffPwPos, 2);                             // only a loaded state gets here
    r.Byte(0, 0x55, true);
    r.Data();
    Poke32(r, OffPwPos, 0);
    r.Byte(0, 0x55, true);
    r.Data();

    r.Case("power: shutdown");
    PowerWrite(r, 0, 0x3F);                             // every bit but shutdown
    r.Byte(0, 0x80, true);
    r.Byte(0, 0x40, false);                             // a read does not shut down
    r.Cnt(0xA000 | 0x200);
    r.Send(0xE0);                                       // the microphone is open
    r.Cnt(0);
    PowerWrite(r, 4, 0x40);
    PowerWrite(r, 0, 0x40);
    PowerRead(r, 0);
    PowerWrite(r, 0, 0xFF);
    PowerRead(r, 0);
    r.Reset();
    PowerRead(r, 0);
    PowerRead(r, 4);
}

// -- firmware flash ------------------------------------------------------------

void Address(Rig& r, u8 command, u32 addr)
{
    r.Byte(1, command, true);
    r.Byte(1, addr >> 16, true);
    r.Byte(1, addr >> 8, true);
    r.Byte(1, addr, true);
}

std::vector<u8> FlashRead(Rig& r, u32 addr, int n)
{
    std::vector<u8> out;
    Address(r, 0x03, addr);
    for (int i = 0; i < n; i++)
    {
        r.Byte(1, 0, i + 1 < n);
        out.push_back(r.Data());
    }
    return out;
}

void FlashWrite(Rig& r, u32 addr, const std::vector<u8>& bytes)
{
    Address(r, 0x0A, addr);
    for (size_t i = 0; i < bytes.size(); i++)
    {
        r.Byte(1, bytes[i], i + 1 < bytes.size());
        r.Data();
    }
}

void FlashStatus(Rig& r)
{
    r.Byte(1, 0x05, true);
    r.Byte(1, 0, true);
    r.Data();
    r.Byte(1, 0, false);
    r.Data();
}

void Flash(Rig& r)
{
    r.Case("firmware: commands");
    u32 size = r.Console().SPI.GetFirmware().Length();
    r.Byte(1, 0x9F, true);
    for (int i = 0; i < 5; i++) { r.Byte(1, 0, true); r.Data(); }
    r.Byte(1, 0, false);
    FlashStatus(r);
    r.Byte(1, 0x06, false);
    FlashStatus(r);
    r.Byte(1, 0x04, false);
    FlashStatus(r);
    r.Byte(1, 0x06, true);
    r.Byte(1, 0x12, false);                             // a byte after a command with no operands
    r.Data();
    r.Byte(1, 0x04, true);
    r.Byte(1, 0x12, false);
    r.Data();
    for (u8 cmd : {0x00, 0x02, 0x0B, 0xD8, 0xFF})
    {
        r.Byte(1, cmd, true);
        r.Byte(1, 0x34, true);
        r.Data();
        r.Byte(1, 0x56, false);
        r.Data();
    }
    for (u32 addr : {0u, 0x1Du, 0xFEu, size - 2, size - 1, size, size + 0x20, 0xFFFFFFu}) FlashRead(r, addr, 4);
    // the address is taken in three bytes; a fourth is data
    r.Byte(1, 0x03, true);
    for (int i = 0; i < 6; i++) { r.Byte(1, 0x00, true); r.Data(); }
    r.Cnt(0);

    r.Case("firmware: writes");
    FlashWrite(r, 0x3FE, {1, 2, 3, 4});                 // no write enable, across a page
    r.Image();
    FlashRead(r, 0x3FE, 4);
    r.Byte(1, 0x06, false);
    FlashWrite(r, 0x10000 - 2, {5, 6, 7});
    FlashWrite(r, size - 2, {8, 9, 10, 11});            // wraps at the image end
    FlashWrite(r, 0xFFFFFF, {12, 13});
    FlashWrite(r, size + 0x100, {14});
    r.Byte(1, 0x04, false);
    FlashWrite(r, 0x2FE, {15, 16, 17});
    r.Image();
    // single writes above and below each other: the dirty range grows both ways
    for (u32 at : {0x900u, 0x700u, 0xB00u, 0x600u, 0xB01u, 0x5FFu, 0xB02u}) FlashWrite(r, at, {u8(at)});
    // 300 bytes: there is no page buffer that wraps
    std::vector<u8> many;
    for (int i = 0; i < 300; i++) many.push_back(i * 7);
    FlashWrite(r, 0x1FF80, many);
    r.Image();
    // chip select dropped by disabling the bus
    Address(r, 0x0A, 0x100);
    r.Byte(1, 0x99, true);
    r.Cnt(0);
    FlashRead(r, 0x100, 2);
    Address(r, 0x02, 0x100);
    r.Byte(1, 0x77, false);
    r.Data();

    r.Case("firmware: settings region, direct boot and reset");
    const u32 user = size - 0x200;
    r.DirectBoot();
    FlashRead(r, user + 0x58, 16);
    // copy 0 loses its checksum
    FlashWrite(r, user + 0x06, {'X'});
    r.DirectBoot();
    // and copy 1
    FlashWrite(r, user + 0x106, {'Y'});
    r.DirectBoot();
    FlashWrite(r, user + 0x06, {'m'});
    r.DirectBoot();
    r.Reset();                                          // recomputes both and the calibration
    r.Image();
    r.DirectBoot();
    // calibration overwritten by the guest, restored by the next reset
    FlashWrite(r, user + 0x58, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    FlashWrite(r, user + 0x158, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    FlashWrite(r, 0x2A, {0xAA, 0xBB});                  // header checksum
    FlashWrite(r, user - 0x400 + 0xFE, {0xCC, 0xDD});   // access point checksum
    FlashWrite(r, 0x26, {0x34, 0x12});                  // data checksum, read by direct boot
    FlashWrite(r, 0x04, {0x78, 0x56});
    r.DirectBoot();
    r.Reset();
    r.Image();
    r.DirectBoot();
    // extended user data: its own checksum has to hold
    for (u32 copy : {0u, 1u})
    {
        r.Reset();
        FlashWrite(r, user + copy * 0x100 + 0x74, {0x01});
        r.DirectBoot();
        r.Reset();
        r.DirectBoot();
        FlashWrite(r, user + copy * 0x100 + 0x75, {0x05});
        r.DirectBoot();
    }
}

// An image of `length` bytes with the user settings at `user`.
std::vector<u8> ImageBytes(u32 length, u32 user, u8 console, u32 seed)
{
    std::mt19937 rng(seed);
    std::vector<u8> v(length);
    for (auto& b : v) b = rng();
    auto put16 = [&](u32 at, u16 x) { if (at + 1 < v.size()) { v[at] = x & 0xFF; v[at + 1] = x >> 8; } };
    put16(0x20, user >> 3);
    put16(0x2C, 0x138);
    if (v.size() > 0x1D) v[0x1D] = console;
    return v;
}

void Images(Rig& r)
{
    struct Size { u32 given, used; };
    for (Size s : {Size{0x100, 0x20000}, {0x1FFFF, 0x20000}, {0x20000, 0x20000}, {0x20001, 0x40000},
                   {0x30000, 0x40000}, {0x3FFFF, 0x40000}, {0x40000, 0x40000}, {0x40001, 0x80000},
                   {0x7FFFF, 0x80000}, {0x80000, 0x80000}, {0x80001, 0x80000}, {0x100000, 0x80000}})
    {
        std::vector<u8> image = ImageBytes(s.given, s.used - 0x200, 0x20, s.given);
        r.Case("image of " + std::to_string(s.given) + " bytes", &image);
        r.Count("image length " + std::to_string(s.used));
        r.DirectBoot();
        FlashRead(r, s.used - 2, 4);
        r.Byte(1, 0x9F, true);
        r.Byte(1, 0, false);
        r.Data();
        FlashWrite(r, s.used - 1, {0x42, 0x43});
        r.Image();
    }

    std::vector<u8> image = ImageBytes(0x20000, 0x400, 0xFF, 1);
    r.Case("image: settings at the lowest offset", &image);
    r.DirectBoot();

    image = ImageBytes(0x20000, 0xA00, 0x57, 2);
    r.Case("image: extended access points at the lowest offset", &image);
    r.Image();

    image = ImageBytes(0x20000, 0x1FE00, 0x57, 3);
    image[0x2C] = 0xFF;                                 // header checksum over 65535 bytes
    image[0x2D] = 0xFF;
    r.Case("image: longest header checksum", &image);
    FlashWrite(r, 0x1FE00 - 0xA00 + 3, {1});
    r.Reset();
    r.Image();

    // which copy is in force: by the 16-bit counter, and the extended part is
    // checked only when its flag is 1
    struct Copies { u16 first, second; u8 extended; };
    for (Copies c : {Copies{1, 5, 1}, {5, 1, 0}, {1, 1, 0}, {0x100, 1, 0}, {1, 0x100, 0}, {5, 1, 2}})
    {
        image = ImageBytes(0x20000, 0x1FE00, 0x20, c.first * 3 + c.second);
        for (u32 copy : {0u, 1u})
        {
            u32 at = 0x1FE00 + copy * 0x100;
            u16 counter = copy ? c.second : c.first;
            image[at + 0x70] = counter & 0xFF;
            image[at + 0x71] = counter >> 8;
            image[at + 0x74] = c.extended;
        }
        r.Case("image: two user settings copies", &image);
        r.DirectBoot();
    }

    r.Refused(std::vector<u8>(), "empty");
    r.Refused(ImageBytes(0x20000, 0x3F8, 0x20, 9), "settings");
    r.Refused(ImageBytes(0x20000, 0x1FE08, 0x20, 9), "settings");
    r.Refused(ImageBytes(0x40000, 0x3FE08, 0x20, 9), "settings");
    r.Refused(ImageBytes(0x20000, 0x9F8, 0x57, 9), "settings");
    r.Refused(ImageBytes(0x80001, 0x7FFF8, 0x20, 9), "settings");
    r.Refused(std::vector<u8>(1, 0), "settings");
}

void UserSettings(Rig& r)
{
    const std::u16string longName = u"ABCDEFGHIJKLMNOP", longMessage = u"abcdefghijklmnopqrstuvwxyz0123";
    for (u32 language = 0; language < 8; language++)
    {
        Settings s;
        s.language = language;
        s.nickname = longName.substr(0, language == 0 ? 1 : language == 1 ? 9 : language == 2 ? 10 : language == 3 ? 11 : 16);
        if (language == 4) s.nickname.clear();
        s.message = longMessage.substr(0, language < 4 ? language : language == 4 ? 25 : language == 5 ? 26 : 27);
        s.colour = language == 7 ? 0xFF : language * 2;
        s.birthMonth = language == 6 ? 0 : language + 5;
        s.birthDay = language == 6 ? 0 : 31;
        const u8 mac[6] = {0xFF, 0x12, 0x34, 0x56, 0x78, u8(language)};
        if (language & 1) memcpy(s.mac, mac, 6);
        r.Case("settings: language " + std::to_string(language), nullptr, &s);
        r.DirectBoot();
        FlashRead(r, 0x1D, 1);
        FlashRead(r, 0x36, 6);
    }
    // Chinese, which goes in the extended settings, on images whose header says nothing about it
    for (u8 console : {0xFF, 0x20, 0x43, 0x57})
    {
        std::vector<u8> image = ImageBytes(0x20000, 0x1FE00, console, console);
        Settings s;
        s.language = 6;
        r.Case("settings: extended language on a loaded image", &image, &s);
        r.DirectBoot();
    }
    // two valid copies, the second in force, and one setting at a time
    std::vector<u8> image = ImageBytes(0x20000, 0x1FE00, 0x20, 77);
    for (u32 copy : {0u, 1u})
    {
        u32 at = 0x1FE00 + copy * 0x100;
        image[at + 0x70] = copy ? 5 : 1;
        image[at + 0x71] = 0;
        image[at + 0x74] = 0;
    }
    r.Case("settings: an image with two valid copies", &image);
    const Firmware& fw = r.Console().SPI.GetFirmware();
    image.assign(fw.Buffer(), fw.Buffer() + fw.Length());
    Settings month, day, language, mac;
    month.birthMonth = 4;
    day.birthDay = 9;
    language.language = 9;
    mac.mac[0] = 0x5A;
    for (const Settings& s : {month, day, language, mac})
    {
        r.Case("settings: one, into the second copy", &image, &s);
        r.DirectBoot();
    }
}

// -- touch screen and microphone ------------------------------------------------

std::vector<u8> TouchRead(Rig& r, u8 control, int n)
{
    std::vector<u8> out;
    r.Byte(2, control, true);
    for (int i = 0; i < n; i++)
    {
        r.Byte(2, 0, i + 1 < n);
        out.push_back(r.Data());
    }
    return out;
}

void AllChannels(Rig& r)
{
    for (u32 channel = 0; channel < 8; channel++)
        for (u32 mode : {0x0u, 0x8u})
            TouchRead(r, 0x80 | (channel << 4) | mode | (channel & 7), 3);
}

void Touch(Rig& r)
{
    r.Case("touch: channels and positions");
    AllChannels(r);
    const u16 at[][2] = {{0, 0}, {255, 191}, {0, 191}, {255, 0}, {128, 96}, {1, 1}, {254, 190},
                         {256, 192}, {0xFFF, 0xFFE}, {0x1000, 0x1000}, {0xFFFF, 0xFFFF}, {7, 0xFFF}};
    for (auto& p : at)
    {
        r.Touch(p[0], p[1]);
        TouchRead(r, 0xD0, 3);                          // X, 12 bit
        TouchRead(r, 0x90, 3);                          // Y, 12 bit
        TouchRead(r, 0xD8, 3);
        TouchRead(r, 0x98, 3);
    }
    r.Touch(100, 50);
    AllChannels(r);
    r.Release();
    TouchRead(r, 0xD0, 2);
    TouchRead(r, 0x90, 2);
    // a new control byte while the last result is being read
    r.Touch(200, 100);
    for (int after = 0; after < 4; after++)
    {
        r.Byte(2, 0xD0, true);
        for (int i = 0; i < after; i++) { r.Byte(2, 0, true); r.Data(); }
        r.Byte(2, 0x90, true);
        r.Data();
        r.Byte(2, 0, true);
        r.Data();
        r.Cnt(0);
        r.Byte(2, 0, false);                            // position restarts, result stays
        r.Data();
    }
    r.Reset();
    TouchRead(r, 0xD0, 2);

    r.Case("microphone");
    r.Mic(1024);                                        // closed: the count stays 0
    TouchRead(r, 0xE0, 3);
    for (int i = 0; i < 4; i++) r.Mic(1024);
    TouchRead(r, 0xE8, 3);
    r.Mic(1120379);
    r.Mic(1);
    TouchRead(r, 0xE0, 2);
    r.Mic(1120380);
    TouchRead(r, 0xE0, 2);                              // sampled again before two frames pass
    r.Mic(1000000);
    TouchRead(r, 0xE0, 2);
    r.Mic(1000000);
    // a sample that only a loaded state can hold
    for (u16 sample : {0x8000, 0x7FFF, 0xFFFF, 0x0001, 0x1234, 0xFFF0})
        for (u32 count : {0u, 702u, 703u})
        {
            Poke(r, {{OffMicOpen, 1}, {OffMicSample, sample & 0xFF}, {OffMicSample + 1, sample >> 8},
                     {OffMicStop, 1}, {OffMicCycles, count & 0xFF}, {OffMicCycles + 1, count >> 8},
                     {OffMicCount, 0}, {OffMicCount + 1, 0}, {OffMicCount + 2, 0}});
            r.Mic(1);
            TouchRead(r, 0xE0, 3);
            TouchRead(r, 0xE8, 3);
            r.Mic(704);
            TouchRead(r, 0xE0, 2);
        }
    // the other two users of the microphone keep their counts
    Poke(r, {{OffMicOpen, 7}, {OffMicStop, 7}, {OffMicSample, 9}});
    Poke32(r, OffMicCount + 4, 1120370);
    Poke32(r, OffMicCount + 8, 0xFFFFFFF0);
    r.Mic(10);
    r.Mic(20);
    Poke(r, {{OffMicOpen, 6}, {OffMicStop, 0}});
    TouchRead(r, 0xE0, 2);
    r.Mic(1120380);
    r.Reset();
    r.Mic(704);
    TouchRead(r, 0xE0, 2);
}

// -- the clock ------------------------------------------------------------------

void ClockPins(Rig& r)
{
    r.Case("clock: pins");
    for (u16 v : {0x0000, 0x0001, 0x0002, 0x0010, 0x0011, 0x00F0, 0xFF00, 0xFFFF, 0xABCD, 0x0000})
    {
        r.Write(16, CLOCK, v);
        r.Read(16, CLOCK);
        r.Read(32, CLOCK);
        r.Read(8, CLOCK);
    }
    r.Write(32, CLOCK, 0x12345678);
    r.Read(16, CLOCK);
    r.Write(8, CLOCK + 1, 0x55);
    r.Read(16, CLOCK);
    r.Write(16, CLOCK + 2, 0xFFFF);                     // past the register
    r.Write(8, CLOCK + 3, 0xFF);
    r.Read(16, CLOCK + 2);
    r.Read(8, CLOCK + 3);
    r.Read(16, CLOCK);
    // the whole exchange with 8-bit writes, the upper byte keeping the direction
    r.Write(16, CLOCK, 0x1200);
    r.Write(8, CLOCK, 0x00);
    r.Write(8, CLOCK, 0x04);
    for (int i = 0; i < 8; i++)
    {
        u8 bit = (Command(0, true, false) >> i) & 1;
        r.Write(8, CLOCK, 0x14 | bit);
        r.Write(8, CLOCK, 0x16 | bit);
    }
    for (int i = 0; i < 8; i++)
    {
        r.Write(8, CLOCK, 0x04);
        r.Read(8, CLOCK);
        r.Write(8, CLOCK, 0x06);
    }
    r.Write(8, CLOCK, 0x00);

    r.Case("clock: every command");
    Status2(r, 0x04);                                   // alarm 1 as three bytes
    Alarm1(r, {0x81, 0x92, 0xB4, 0xFF, 0xFF});
    Alarm2(r, {0x86, 0x53, 0x45, 0xFF});
    ClockWrite(r, Command(3, false, false), {0x5A, 0xA5});
    ClockWrite(r, Command(7, false, false), {0xC3, 0x3C});
    r.SetDateTime(2031, 7, 19, 15, 41, 8);
    for (u32 reg = 0; reg < 8; reg++)
        for (bool reversed : {false, true})
            ClockRead(r, Command(reg, true, reversed), 10);
    Status2(r, 0x00);                                   // alarm 1 as one byte
    ClockRead(r, Command(1, true, false), 3);
    Alarm1(r, {0x1F, 0xEE});
    ClockRead(r, Command(1, true, false), 3);
    ClockRead(r, Command(7, true, false), 12);          // past the eighth byte
    for (u32 low = 0; low < 16; low++)
    {
        ClockRead(r, 0x80 | low, 2);
        ClockWrite(r, low, {0x12, 0x34});
        ClockRead(r, 0xF0 | low, 2);
        ClockWrite(r, 0x70 | low, {0x56});
    }
    // writes past a register's length
    ClockWrite(r, Command(2, false, false), {0x24, 0x02, 0x29, 0x03, 0x23, 0x59, 0x58, 0x11, 0x22});
    ClockWrite(r, Command(6, false, false), {0x12, 0x34, 0x56, 0x78});
    ClockRead(r, Command(2, true, false), 7);
    // reading and writing within one selection
    r.Select();
    r.Out(Command(7, false, false));
    r.Out(0x66);
    r.In();
    r.Out(0x77);
    r.In();
    r.Deselect();
    r.Select();
    r.Out(Command(2, true, false));
    r.In();
    r.Out(0x01);
    r.In();
    r.Deselect();

    r.Case("clock: ticks between bits, reset mid byte");
    r.SetDateTime(2000, 12, 31, 23, 59, 59);
    BeforeSecond(r, 3);
    r.Select();
    r.Out(Command(2, true, false));
    for (int i = 0; i < 7; i++)
    {
        for (int bit = 0; bit < 8; bit++)
        {
            r.Write(16, CLOCK, 0x0004);
            r.Tick(1);
            r.Read(16, CLOCK);
            r.Write(16, CLOCK, 0x0006);
            r.Tick(1);
        }
    }
    r.Deselect();
    r.Select();
    r.Out(Command(2, false, false));
    for (u8 v : {0x25, 0x06, 0x30, 0x02, 0x09, 0x59, 0x59})
        for (int bit = 0; bit < 8; bit++)
        {
            r.Write(16, CLOCK, 0x0014 | ((v >> bit) & 1));
            r.Tick(1);
            r.Write(16, CLOCK, 0x0016 | ((v >> bit) & 1));
        }
    r.Deselect();
    r.Select();
    r.Out(Command(2, true, false));
    r.Write(16, CLOCK, 0x0004);
    r.Reset();                                          // mid transfer
    r.In();
    r.In();
    r.Deselect();
    ClockRead(r, Command(2, true, false), 7);
}

void ClockFields(Rig& r)
{
    r.Case("clock: written fields");
    const std::vector<u8> values = {0x00, 0x01, 0x05, 0x06, 0x07, 0x09, 0x0A, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x19,
                                    0x1A, 0x23, 0x24, 0x28, 0x29, 0x30, 0x31, 0x32, 0x3F, 0x40, 0x41, 0x4C, 0x51,
                                    0x52, 0x59, 0x5A, 0x60, 0x7F, 0x80, 0x92, 0x99, 0x9A, 0xA0, 0xC1, 0xFF};
    for (u8 mode : {0x02, 0x00})
    {
        Status1(r, mode);
        for (int field = 0; field < 7; field++)
            for (u8 v : values)
            {
                std::vector<u8> date = {0x23, 0x04, 0x15, 0x02, 0x11, 0x22, 0x33};
                date[field] = v;
                ClockWrite(r, Command(2, false, false), date);
                ClockRead(r, Command(2, true, false), 7);
            }
        for (int field = 0; field < 3; field++)
            for (u8 v : values)
            {
                std::vector<u8> time = {0x10, 0x20, 0x30};
                time[field] = v;
                ClockWrite(r, Command(6, false, false), time);
                ClockRead(r, Command(6, true, false), 3);
            }
        // days past the end of each month roll over
        for (u8 year : {0x23, 0x24, 0x00})
            for (u8 month = 1; month <= 0x12; month = (month == 9) ? 0x10 : month + 1)
                for (u8 day : {0x28, 0x29, 0x30, 0x31, 0x32})
                {
                    ClockWrite(r, Command(2, false, false), {year, month, day, 0, 0, 0, 0});
                    ClockRead(r, Command(2, true, false), 3);
                }
    }

    r.Case("clock: 12 and 24 hour modes");
    Status1(r, 0x02);
    for (int h = 0; h < 24; h++)
    {
        Status1(r, 0x02);
        r.SetDateTime(2010, 3, 4, h, 30, 0);
        Status1(r, 0x00);
        ClockRead(r, Command(6, true, false), 3);
        ClockRead(r, Command(0, true, false), 1);
        Status1(r, 0x02);
        ClockRead(r, Command(6, true, false), 3);
        Status1(r, 0x00);
        r.SetDateTime(2010, 3, 4, h, 30, 0);
        ClockRead(r, Command(6, true, false), 3);
        Carry(r, 2010, 3, 4, h, 59, 59);
        ClockRead(r, Command(6, true, false), 3);
    }
    // hours only a loaded state holds, converted and counted
    for (u8 hour : {0x12, 0x13, 0x23, 0x24, 0x1A, 0x3F, 0x52, 0x72, 0x99})
        for (u8 mode : {0x00, 0x02})
        {
            Poke(r, {{OffStatus1, mode}, {OffDate + 4, hour}});
            Status1(r, mode ^ 0x02);
            ClockRead(r, Command(6, true, false), 3);
            Poke(r, {{OffStatus1, mode}, {OffDate + 4, hour}, {OffDate + 5, 0x59}, {OffDate + 6, 0x59}});
            BeforeSecond(r, 1);
            r.Tick(1);
        }

    r.Case("clock: status register");
    Status1(r, 0x02);
    r.SetDateTime(2044, 4, 4, 14, 4, 4);
    for (u8 v : {0x0E, 0x02, 0xF2, 0x04, 0x08, 0x01, 0x03, 0x0F, 0x00, 0x02})
    {
        Status1(r, v);
        ClockRead(r, Command(0, true, false), 1);
        ClockRead(r, Command(0, true, false), 1);
        ClockRead(r, Command(2, true, false), 7);
    }
    Poke(r, {{OffStatus1, 0xF2}});
    ClockRead(r, Command(0, true, false), 1);
    ClockRead(r, Command(0, true, false), 1);
}

void Calendar(Rig& r)
{
    r.Case("clock: carries");
    for (u8 mode : {0x02, 0x00})
    {
        Status1(r, mode);
        Carry(r, 2024, 1, 1, 10, 30, 8);
        Carry(r, 2024, 1, 1, 10, 30, 9);
        Carry(r, 2024, 1, 1, 10, 30, 59);
        Carry(r, 2024, 1, 1, 10, 59, 59);
        Carry(r, 2024, 1, 1, 11, 59, 59);
        Carry(r, 2024, 1, 1, 23, 59, 59);
        for (int year : {2000, 2023, 2024, 2096, 2099})
            for (int month = 1; month <= 12; month++)
                for (int day : {27, 28, 29, 30, 31})
                    Carry(r, year, month, day, 23, 59, 59);
        for (int day = 1; day <= 8; day++) Carry(r, 2050, 6, day, 23, 59, 59);
        ClockRead(r, Command(2, true, false), 7);
    }
    // fields only a loaded state holds
    for (u8 month : {0x00, 0x0A, 0x13, 0x20, 0xFF})
    {
        Poke(r, {{OffStatus1, 2}, {OffDate, 0x99}, {OffDate + 1, month}, {OffDate + 2, 0x15}, {OffDate + 3, 9},
                 {OffDate + 4, 0x23}, {OffDate + 5, 0x59}, {OffDate + 6, 0x59}});
        BeforeSecond(r, 1);
        r.Tick(1);
    }
    for (u8 v : {0x09, 0x0F, 0x99, 0x9F, 0xA9, 0xFF})
    {
        Poke(r, {{OffDate, v}, {OffDate + 1, 0x12}, {OffDate + 2, 0x31}, {OffDate + 4, 0x23}, {OffDate + 5, 0x59}, {OffDate + 6, v}});
        BeforeSecond(r, 1);
        r.Tick(1);
    }

    r.Case("clock: set from the host");
    Status1(r, 0x02);
    for (int y : {-1, -101, 0, 99, 100, 1999, 2000, 2096, 2099, 2100, 2101})
        r.SetDateTime(y, 2, 29, 12, 0, 0);
    for (int m : {0, 1, 12, 13, -5}) r.SetDateTime(2001, m, 15, 1, 2, 3);
    for (int y : {2023, 2024})
        for (int m = 1; m <= 12; m++)
            for (int d : {0, 1, 28, 29, 30, 31, 32})
                r.SetDateTime(y, m, d, 0, 0, 0);
    for (u8 mode : {0x02, 0x00})
    {
        Status1(r, mode);
        for (int v : {-1, 0, 11, 12, 13, 23, 24, 59, 60})
        {
            r.SetDateTime(2001, 1, 1, v, 0, 0);
            r.SetDateTime(2001, 1, 1, 0, v, 0);
            r.SetDateTime(2001, 1, 1, 0, 0, v);
        }
    }

    r.Case("clock: the event's period");
    r.Tick(1);
    r.Tick(32767);
    r.Tick(40000);
    r.Reset();
    r.Tick(32768);
}

void Alarms(Rig& r)
{
    r.Case("clock: alarms");
    r.Write(16, RCNT, 0x8100);
    Status1(r, 0x02);
    Status2(r, 0x44);                                   // alarm 1 in mode 4, alarm 2 on
    // Sunday 2000-01-02 14:35, reached from 14:34:59
    struct Set { u8 day, hour, minute; };
    const Set sets[] = {
        {0x80, 0xD4, 0xB5}, {0x81, 0xD4, 0xB5}, {0x87, 0xD4, 0xB5}, {0x80, 0xD3, 0xB5}, {0x80, 0x94, 0xB5},
        {0x80, 0xD4, 0xB4}, {0x80, 0xD4, 0xB6}, {0x06, 0xD4, 0xB5}, {0x80, 0x55, 0xB5}, {0x80, 0xD4, 0x35},
        {0x86, 0x00, 0x00}, {0x00, 0x81, 0x00}, {0x00, 0x00, 0x81}, {0x00, 0x00, 0x00}, {0x78, 0xD4, 0xB5},
        {0xF8, 0xD4, 0xB5},
    };
    for (const Set& s : sets)
        for (int which = 0; which < 2; which++)
        {
            Status1(r, 0x02);
            ClockRead(r, Command(0, true, false), 1);
            r.SetDateTime(2000, 1, 2, 14, 34, 59);
            Alarm1(r, which ? std::vector<u8>{0, 0, 1} : std::vector<u8>{s.day, s.hour, s.minute});
            Alarm2(r, which ? std::vector<u8>{s.day, s.hour, s.minute} : std::vector<u8>{0x80, 0x81, 0x80});
            BeforeSecond(r, 1);
            r.Tick(1);
            ClockRead(r, Command(0, true, false), 1);
            // still matching a minute later only when nothing pins the minute
            r.SetDateTime(2000, 1, 2, 14, 35, 59);
            BeforeSecond(r, 1);
            r.Tick(1);
            Status2(r, 0x04);                           // alarm 2 off drops its flag
            Status2(r, 0x00);
            Status2(r, 0x44);
        }

    r.Case("clock: alarm minutes from 40 up");
    Status1(r, 0x02);
    Status2(r, 0x44);
    struct Late { int minute; u8 alarm; };
    for (Late l : {Late{40, 0xC0}, {40, 0x80}, {45, 0xC5}, {45, 0x85}, {59, 0xD9}, {59, 0x99}})
    {
        Status2(r, 0);
        Status2(r, 0x44);
        r.SetDateTime(2000, 1, 2, 14, l.minute - 1, 59);
        Alarm1(r, {0, 0, l.alarm});
        Alarm2(r, {0, 0, l.alarm});
        BeforeSecond(r, 1);
        r.Tick(1);
        ClockRead(r, Command(0, true, false), 1);
    }

    r.Case("clock: interrupt modes");
    r.Write(16, RCNT, 0x8100);
    Status1(r, 0x02);
    for (u32 mode = 0; mode < 16; mode++)
        for (u8 extra : {0x00, 0x40})
            for (u8 freq : {0x00, 0x01, 0x1F})
            {
                if (freq && !(mode == 1 || mode == 5)) continue;
                Status2(r, 0);
                ClockRead(r, Command(0, true, false), 1);
                r.SetDateTime(2000, 1, 2, 0, 0, 58);
                Status2(r, 0x04);
                Alarm1(r, {0, 0, 0});
                Alarm2(r, {0x80, 0, 0});
                Status2(r, mode | extra);
                Alarm1(r, mode == 4 ? std::vector<u8>{0, 0, 0} : std::vector<u8>{freq});
                BeforeSecond(r, 2);
                r.Tick(1);
                r.Tick(1);
                r.Tick(1);
                Status2(r, mode | extra);               // within the minute carry
                r.Tick(1);
                r.Tick(1);
                r.Tick(1);
                r.Tick(1);
                Status2(r, mode | extra);               // after it
                for (u32 k : {248u, 4u, 2u, 1u}) r.Tick(k);
            }
    // the two timed releases of the per-minute modes
    for (u32 mode : {3u, 7u})
    {
        Status2(r, 0);
        r.SetDateTime(2000, 1, 2, 0, 0, 59);
        Status2(r, mode);
        BeforeSecond(r, 1);
        r.Tick(1);
        for (int k = 0; k < 260; k++) r.Tick(1);
        r.SetDateTime(2000, 1, 2, 0, 0, 29);
        BeforeSecond(r, 1);
        r.Tick(1);
        r.Tick(32767);
        r.Tick(1);
        r.Tick(300);
    }
    // the selectable frequencies over two seconds
    for (u8 freq : {0x01, 0x02, 0x04, 0x08, 0x10, 0x11, 0x1F, 0xE0})
    {
        Status2(r, 0);
        Status2(r, 1);
        Alarm1(r, {freq});
        BeforeSecond(r, 1);
        for (int k = 0; k < 66; k++) r.Tick(k < 2 ? 1 : 1023);
        r.Tick(1);
    }

    r.Case("clock: interrupt line");
    Status1(r, 0x02);
    for (u32 rcnt : {0x0000u, 0x8000u, 0x0100u, 0x8100u, 0xC100u, 0xB100u, 0x8101u, 0xFFFFu, 0xBFFFu})
    {
        r.Write(16, RCNT, rcnt);
        Status2(r, 0);
        Status2(r, 0x42);
        Alarm2(r, {0, 0, 0});
        r.SetDateTime(2000, 1, 2, 0, 0, 59);
        BeforeSecond(r, 1);
        r.Tick(1);                                      // both flags rise in one tick
        r.SetDateTime(2000, 1, 2, 0, 1, 59);
        BeforeSecond(r, 1);
        r.Tick(1);                                      // already set: no new interrupt
    }
    r.Write(8, RCNT, 0x00);
    r.Write(8, RCNT + 1, 0x81);
    r.Read(16, RCNT);
    r.Write(32, RCNT, 0xFFFF8100);
    r.Read(16, RCNT);
}

// -- loaded states at the ends of their ranges -----------------------------------

void Limits(Rig& r)
{
    r.Case("limits: the bus");
    Address(r, 0x03, 0);
    Poke32(r, OffFwAddr, 0xFFFFFFFF);                   // the address counts past its top
    r.Byte(1, 0, true);
    r.Data();
    r.Byte(1, 0, false);
    r.Data();
    Address(r, 0x0A, 0);
    Poke32(r, OffFwAddr, 0xFFFFFFFF);
    r.Byte(1, 0x21, true);
    r.Byte(1, 0x43, false);
    r.Image();
    r.Byte(2, 0xD0, true);
    Poke32(r, OffTsPos, 0xFFFFFFFF);
    r.Byte(2, 0, true);
    r.Data();
    r.Byte(2, 0, false);
    r.Data();
    PowerWrite(r, 0x78, 0x40);                          // register 0 under an index above 7
    PowerRead(r, 0x78);

    r.Case("limits: the microphone");
    // closed, with counts left over: shutdown and advance leave or clear them
    Poke(r, {{OffMicOpen, 0}, {OffMicStop, 1}});
    Poke32(r, OffMicCycles, 100);
    Poke32(r, OffMicCount, 5);
    PowerWrite(r, 0, 0x40);
    r.Mic(1);
    // open for the DS alone while every source asks to stop
    Poke(r, {{OffMicOpen, 1}, {OffMicStop, 7}});
    for (u32 i = 0; i < 3; i++) Poke32(r, OffMicCount + 4 * i, 1120379);
    r.Mic(1);
    Poke(r, {{OffMicOpen, 1}, {OffMicStop, 1}});
    Poke32(r, OffMicCycles, 0xFFFFFFFF);
    r.Mic(2);

    r.Case("limits: the clock's serial port");
    r.SetDateTime(2012, 11, 10, 9, 8, 7);
    for (u32 bit : {8u, 31u, 35u, 0xFFFFFFFFu})
    {
        r.Select();
        Poke32(r, OffRtcInputBit, bit);
        r.Out(Command(7, false, false));
        r.Out(0x5A);
        r.Deselect();
        r.Select();
        Poke32(r, OffRtcInputBit, bit);
        r.Out(0xFF);
        r.Deselect();
        r.Select();
        r.Out(Command(2, true, false));
        Poke(r, {{OffRtcOutput, 0xFF}});
        Poke32(r, OffRtcOutputBit, bit);
        r.In();
        r.In();
        r.Deselect();
    }
    r.Select();
    Poke32(r, OffRtcInputPos, 0xFFFFFFFF);              // wraps to 0 after one byte
    r.Out(Command(7, false, false));
    r.Out(Command(2, true, false));
    r.In();
    r.Deselect();

    r.Case("limits: the clock's counters");
    Poke32(r, OffClockCount, 0xFFFFFFFF);
    r.Tick(1);
    Poke32(r, OffClockCount, 0xFFFFFFFF);
    r.Tick(5);
    for (u32 error : {0x7FFFu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu})
    {
        Poke32(r, OffTimerError, error);
        r.Tick(1);
    }
    Status1(r, 0x02);
    Poke(r, {{OffDate + 3, 0xFF}, {OffDate + 4, 0x23}, {OffDate + 5, 0x59}, {OffDate + 6, 0x59}});
    Poke32(r, OffTimerError, 0);
    Poke32(r, OffMinutes, 0xFFFFFFFF);
    BeforeSecond(r, 1);
    r.Tick(1);
    // the reset bit of status 1 clears every field
    for (u32 at = OffStatus1; at < OffTimerError; at++) Poke(r, {{at, u8(0x11 + at % 7)}});
    Status1(r, 0x01);
    ClockRead(r, Command(0, true, false), 1);
}

// -- random sessions -------------------------------------------------------------

struct Random
{
    std::mt19937_64 rng;
    u32 operator()(u32 n) { return rng() % n; }
};

void Session(Rig& r, Random& pick)
{
    r.Write(16, RCNT, pick(3) ? 0x8100 : pick(0x10000));
    for (int step = 0; step < 1500; step++)
    {
        switch (pick(16))
        {
        case 0: r.Cnt(pick(4) ? (0x8000 | (pick(4) << 8) | (pick(2) << 11) | (pick(2) << 14) | pick(4)) : pick(0x10000)); break;
        case 1:
        case 2:
        case 3:
        {
            const u8 likely[] = {0x00, 0x03, 0x04, 0x05, 0x06, 0x0A, 0x9F, 0x80, 0x84, 0x91, 0xD0, 0xE0, 0xD8, 0x40, 0xFF, 0x01};
            u8 v = pick(3) ? likely[pick(16)] : pick(256);
            if (pick(8)) r.Write(16, SPIDATA, v);
            else r.Write(32, SPICNT, (u32(v) << 16) | 0x8000 | (pick(4) << 8) | (pick(2) << 11));
            break;
        }
        case 4: r.Done(); break;
        case 5: r.Read(16 << pick(2), pick(2) ? SPICNT : SPIDATA); break;
        case 6:
            if (pick(2)) r.Touch(pick(256), pick(192));
            else if (pick(2)) r.Release();
            else r.Mic(pick(2) ? 1024 : pick(1300000));
            break;
        case 7:
        case 8:
        {
            u32 reg = pick(8);
            bool read = pick(2);
            r.Select();
            r.Out(Command(reg, read, pick(2)));
            for (u32 i = pick(9); i > 0; i--)
            {
                if (pick(4) == 0) r.Tick(1 + pick(5));
                if (read) r.In();
                else r.Out(pick(2) ? pick(256) : (pick(10) << 4 | pick(10)) & (reg == 0 ? 0xFE : 0xFF));
            }
            if (pick(5)) r.Deselect();
            break;
        }
        case 9: r.Write(8 << pick(3), CLOCK, pick(0x100000)); break;
        case 10: r.Tick(pick(4) ? 1 + pick(10) : pick(40000)); break;
        case 11:
            r.SetDateTime(1995 + pick(110), pick(14), pick(33), pick(25), pick(61), pick(2) ? 59 : pick(61));
            if (pick(2)) BeforeSecond(r, 1 + pick(8));
            break;
        case 12:
            if (pick(2)) Status2(r, pick(256));
            else { Alarm1(r, {u8(pick(2) ? 0x80 : 0), u8(pick(2) ? 0x80 : 0), u8(pick(2) ? 0x81 : 1)}); }
            break;
        case 13: r.Read(16, CLOCK); break;
        case 14:
            // a flash write somewhere in the settings region
            if (pick(2)) FlashWrite(r, r.Console().SPI.GetFirmware().Length() - 0x600 + pick(0x600), {u8(pick(256)), u8(pick(256))});
            else if (pick(8) == 0) r.DirectBoot();
            break;
        case 15:
            if (pick(20) == 0) r.Reset();
            else
            {
                // any state the reference can save, with its indices in range
                std::vector<u8> s = r.State();
                for (int k = 1 + pick(6); k > 0; k--)
                {
                    u32 at = pick(StateBytes);
                    s[at] = pick(256);
                }
                s[OffRtcInputBit] &= 7;
                s[OffRtcOutputBit] &= 7;
                s[OffRtcOutputPos] &= 7;
                for (u32 at : {OffRtcInputBit, OffRtcOutputBit, OffRtcOutputPos})
                    for (u32 i = 1; i < 4; i++) s[at + i] = 0;
                r.Load(s);
            }
            break;
        }
    }
    r.Image();
}

const char* const Wanted[] = {
    "spi data write while disabled", "spi data write while busy", "spi data read while disabled",
    "spi data read while busy", "spi control write while busy", "spi transfer holding chip select",
    "spi transfer releasing chip select", "spi transfer ends with an interrupt",
    "spi transfer ends without an interrupt", "spi device change with chip select held",
    "spi disable releases a held device", "power index byte", "power byte past the first",
    "power write bits outside the mask", "power index above 7", "power off stops the console",
    "battery low", "battery okay",
    "firmware read address byte", "firmware read data byte", "firmware read wraps at the image end",
    "firmware read crosses a page", "firmware read beyond the image size", "firmware write address byte",
    "firmware write data byte", "firmware write wraps at the image end", "firmware write crosses a page",
    "firmware write beyond the image size", "firmware write without write enable", "firmware write with write enable",
    "firmware status enabled", "firmware status disabled",
    "image length 131072", "image length 262144", "image length 524288", "image refused: empty",
    "image refused: settings", "settings add the extended header", "settings replace the MAC address",
    "direct boot takes copy 0 by counter", "direct boot takes copy 1 by counter",
    "direct boot takes the only valid copy 0", "direct boot takes the only valid copy 1",
    "direct boot with no valid copy", "direct boot with extended user data",
    "touch data high bits", "touch data low bits", "touch data past the result",
    "touch control byte during a result", "touch read with the pen up", "touch at x 0", "touch at x 255",
    "touch at y 0", "touch at y 191", "touch at the release value of y", "touch outside the screen",
    "touch released", "microphone starts", "microphone stops by itself", "touch samples a nonzero microphone",
    "state loaded",
    "clock chip selected", "clock bit written", "clock bit read", "clock byte write", "clock word write",
    "clock pin write with the clock high", "clock read past the eighth byte", "clock command in reversed bit order",
    "clock command in plain bit order", "clock command with another low nibble", "clock write past the register",
    "clock state reset", "clock to 24 hour mode in the afternoon", "clock to 24 hour mode in the morning",
    "clock to 12 hour mode in the afternoon", "clock to 12 hour mode in the morning",
    "alarm 1 written as three bytes", "alarm 1 written as one byte", "clock hour written in 24 hour mode",
    "clock hour written in 12 hour mode", "clock tick between two bits",
    "alarm 1 matches", "alarm 1 does not match", "alarm 2 matches", "alarm 2 does not match",
    "minute carry flag ends", "clock interrupt delivered", "clock interrupt held back by RCNT",
    "carry: second", "carry: minute", "carry: hour", "carry: day", "carry: month", "carry: year",
    "carry: end of 2099", "carry: 12 hour noon", "carry: 12 hour midnight", "carry: day of week wraps",
    "carry: 28 to 29 February", "carry: 29 February to March", "carry: 28 February to March",
    "carry: end of a 30 day month", "carry: end of a 31 day month",
    "set date: negative year", "set date: year past 2099", "set date: month out of range",
    "set date: last day of a month", "set date: day after the last", "set date: day below 1",
    "set date: hour out of range", "set date: minute out of range", "set date: second out of range",
    "set date: afternoon in 12 hour mode",
};

void Wants(Rig& r)
{
    for (const char* name : Wanted) r.Want(name);
    for (int dev = 0; dev < 4; dev++)
    {
        for (int baud = 0; baud < 4; baud++) r.Want("spi transfer device " + std::to_string(dev) + " baud " + std::to_string(baud));
        r.Want("spi disable releases device " + std::to_string(dev));
        r.Want("spi data read device " + std::to_string(dev));
    }
    for (int reg = 0; reg < 8; reg++)
    {
        r.Want("power read register " + std::to_string(reg));
        r.Want("power write register " + std::to_string(reg));
        r.Want("clock read command " + std::to_string(reg));
        r.Want("clock write command " + std::to_string(reg) + " byte 1");
    }
    for (int i = 2; i <= 7; i++) r.Want("clock write command 2 byte " + std::to_string(i));
    for (int i = 2; i <= 3; i++)
        for (int reg : {1, 5, 6}) r.Want("clock write command " + std::to_string(reg) + " byte " + std::to_string(i));
    for (const char* cmd : {"03", "04", "05", "06", "0A", "9F", "unknown"}) r.Want(std::string("firmware command ") + cmd);
    for (const char* cmd : {"04", "06", "unknown"}) r.Want(std::string("firmware byte after command ") + cmd);
    for (int i = 1; i <= 4; i++) r.Want("firmware JEDEC byte " + std::to_string(i));
    for (int c = 0; c < 8; c++)
        for (const char* mode : {" 8 bit", " 12 bit"}) r.Want("touch channel " + std::to_string(c) + mode);
    for (int m = 0; m < 16; m++) r.Want("clock tick in interrupt 1 mode " + std::to_string(m));
    for (int m : {1, 2, 3, 4, 5, 6, 7})
    {
        r.Want("interrupt 1 flag raised in mode " + std::to_string(m));
        // modes 2 and 6 only ever set it
        if (m != 2 && m != 6) r.Want("interrupt 1 flag cleared in mode " + std::to_string(m));
    }
}
}

void RunCases(Rig& r, u64 seed, u32 sessions)
{
    Wants(r);
    Bus(r);
    Power(r);
    Flash(r);
    Images(r);
    UserSettings(r);
    Touch(r);
    ClockPins(r);
    ClockFields(r);
    Calendar(r);
    Alarms(r);
    Limits(r);
    Random pick {std::mt19937_64(seed)};
    for (u32 i = 0; i < sessions; i++)
    {
        r.Case("random session " + std::to_string(i));
        Session(r, pick);
    }
}
}
