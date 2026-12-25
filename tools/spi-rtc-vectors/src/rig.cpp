// SPDX-License-Identifier: GPL-3.0-or-later
#include "rig.h"

#include <cassert>
#include <cstring>

#include "Args.h"
#include "NDSCart.h"
#include "SPI.h"
#include "Savestate.h"
#include "machine.h"

// The patched core calls these; refcore's tracer defines them, and nothing here
// sets them.
namespace refcore_hooks
{
void (*Insn)(melonDS::ARM*) = nullptr;
void (*Event)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Audio)(int16_t, int16_t) = nullptr;
void (*Turn)(uint32_t, bool) = nullptr;
}

namespace spirtc
{
using namespace melonDS;

namespace
{
struct Peeked : NDS
{
    static u32 Scheduled(const NDS& n) { return n.*(&Peeked::SchedListMask); }
};

// Operations of a vector record.
enum : u8
{
    OpReset = 1, OpWrite, OpRead, OpDone, OpTouch, OpRelease, OpBattery, OpTick, OpDate, OpMic, OpBoot
};

void Put8(std::vector<u8>& v, u8 x) { v.push_back(x); }
void Put16(std::vector<u8>& v, u16 x) { Put8(v, x & 0xFF); Put8(v, x >> 8); }
void Put32(std::vector<u8>& v, u32 x) { Put16(v, x & 0xFFFF); Put16(v, x >> 16); }
void Put64(std::vector<u8>& v, u64 x) { Put32(v, x & 0xFFFFFFFF); Put32(v, x >> 32); }

u16 Le16(const std::vector<u8>& v, u32 at) { return v[at] | (v[at + 1] << 8); }
u32 Le32(const std::vector<u8>& v, u32 at) { return Le16(v, at) | (u32(Le16(v, at + 2)) << 16); }

// Where the six section bodies of the state block sit in a savestate.
struct Body { const char* magic; u32 at, length; };
const Body Bodies[] = {
    {"SPIG", 0, 2}, {"SPPW", 2, 26}, {"SPFW", 28, 15}, {"SPTS", 43, 8}, {"MIC.", 51, 20}, {"RTC.", 71, 68}
};

// Saves or loads the three units through `buffer`.
void Sections(NDS& nds, bool load, u8* buffer, u32 length)
{
    Savestate state(buffer, length, !load);
    nds.SPI.DoSavestate(&state);
    nds.Mic.DoSavestate(&state);
    nds.RTC.DoSavestate(&state);
    if (!load) state.Finish();
    assert(!state.Error);
}

// Copies the section bodies from the savestate image `buffer` into `block`, or back.
void ForBodies(std::vector<u8>& buffer, std::vector<u8>& block, bool toBuffer)
{
    u32 length = Le32(buffer, 8);
    for (u32 at = 16; at + 16 <= length;)
    {
        u32 size = Le32(buffer, at + 4);
        for (const Body& body : Bodies)
        {
            if (memcmp(&buffer[at], body.magic, 4)) continue;
            assert(size - 16 == body.length);
            if (toBuffer) memcpy(&buffer[at + 16], &block[body.at], body.length);
            else memcpy(&block[body.at], &buffer[at + 16], body.length);
        }
        at += size;
    }
}

std::string Hex(u32 v)
{
    char s[8];
    snprintf(s, sizeof(s), "%02X", v);
    return s;
}
}

Rig::Rig(const std::string& path)
{
    File = fopen(path.c_str(), "wb");
    if (!File) { fprintf(stderr, "spirtcvec: cannot write %s\n", path.c_str()); exit(1); }
    fwrite("SPIRTCV1", 1, 8, File);
}

Rig::~Rig()
{
    if (File) fclose(File);
}

void Rig::Record(u8 tag, const std::vector<u8>& payload)
{
    std::vector<u8> head;
    Put8(head, tag);
    Put32(head, payload.size());
    fwrite(head.data(), 1, head.size(), File);
    fwrite(payload.data(), 1, payload.size(), File);
}

void Rig::Snapshot()
{
    u8 buffer[4096];
    Sections(*Nds, false, buffer, sizeof(buffer));
    std::vector<u8> image(buffer, buffer + sizeof(buffer));
    Blob.assign(StateBytes, 0);
    ForBodies(image, Blob, false);
}

void Rig::Load(const std::vector<u8>& state)
{
    u8 buffer[4096];
    Sections(*Nds, false, buffer, sizeof(buffer));
    std::vector<u8> image(buffer, buffer + sizeof(buffer)), block = state;
    ForBodies(image, block, true);
    Sections(*Nds, true, image.data(), Le32(image, 8));
    Snapshot();
    Written = Blob;
    // the block as given, then as the console holds it
    std::vector<u8> payload = block;
    payload.insert(payload.end(), Blob.begin(), Blob.end());
    Put16(payload, Nds->RCnt);
    Record('L', payload);
    Count("state loaded");
}

u32 Rig::Peek32(u32 off) const { return Le32(Blob, off); }

bool Rig::Pending() const { return Peeked::Scheduled(*Nds) & (1u << Event_SPITransfer); }

void Rig::Image()
{
    const Firmware& fw = Nds->SPI.GetFirmware();
    Shadow.assign(fw.Buffer(), fw.Buffer() + fw.Length());
    Record('I', Shadow);
}

void Rig::DiffImage()
{
    const Firmware& fw = Nds->SPI.GetFirmware();
    const u8* now = fw.Buffer();
    if (!memcmp(now, Shadow.data(), Shadow.size())) return;
    std::vector<u8> payload;
    for (u32 i = 0; i < Shadow.size(); i++)
        if (now[i] != Shadow[i])
        {
            Put32(payload, i);
            Put8(payload, now[i]);
            Shadow[i] = now[i];
        }
    Record('D', payload);
}

void Rig::Op(u8 op, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 result)
{
    if (Nds->IF[1] & (1u << IRQ_SPI)) SpiIrqs++;
    if (Nds->IF[1] & (1u << IRQ_RTC)) RtcIrqs++;
    Nds->IF[1] &= ~((1u << IRQ_SPI) | (1u << IRQ_RTC));
    if (refcore::StopRequested) { PowerOffs++; refcore::StopRequested = false; Count("power off stops the console"); }

    Snapshot();
    std::vector<u8> p;
    Put8(p, op);
    for (u32 arg : {a, b, c, d, e, f}) Put32(p, arg);
    Put32(p, result);
    Put32(p, Pending() ? u32(Nds->SchedList[Event_SPITransfer].Timestamp) : 0xFFFFFFFF);
    Put64(p, Nds->SchedList[Event_RTC].Timestamp);
    Put32(p, SpiIrqs);
    Put32(p, RtcIrqs);
    Put32(p, RtcIrqHash);
    Put32(p, PowerOffs);
    Put8(p, (Nds->KeyInput >> 22) & 1 ? 0 : 1);
    if (Blob == Written) Put8(p, 0);
    else
    {
        Put8(p, 1);
        p.insert(p.end(), Blob.begin(), Blob.end());
        Written = Blob;
    }
    Record('O', p);
    Ops++;
}

void Rig::Case(const std::string& name, const std::vector<u8>* image, const Settings* settings)
{
    refcore::StopRequested = false;
    NDSArgs args;
    args.JIT = std::nullopt;
    Nds = std::make_unique<NDS>(std::move(args), nullptr);
    refcore::ClockSource = Nds.get();
    Cases++;
    SpiIrqs = RtcIrqs = RtcIrqHash = PowerOffs = Tickno = 0;
    Written.clear();

    Record('C', std::vector<u8>(name.begin(), name.end()));

    std::vector<u8> how;
    Put8(how, image ? 1 : 0);
    if (image)
    {
        how.insert(how.end(), image->begin(), image->end());
        Nds->SPI.SetFirmware(Firmware(image->data(), image->size()));
    }
    Record('F', how);

    if (settings)
    {
        // What EmuInstance::customizeFirmware does with the frontend's settings.
        Firmware& fw = Nds->SPI.GetFirmware();
        auto& header = fw.GetHeader();
        auto& user = fw.GetEffectiveUserData();
        const Settings& s = *settings;
        std::vector<u8> p;
        Put8(p, s.nickname.size());
        for (char16_t c : s.nickname) Put16(p, c);
        Put8(p, s.language);
        Put8(p, s.colour);
        Put8(p, s.birthMonth);
        Put8(p, s.birthDay);
        Put8(p, s.message.size());
        for (char16_t c : s.message) Put16(p, c);
        p.insert(p.end(), s.mac, s.mac + 6);
        Record('S', p);

        if (!s.nickname.empty())
        {
            size_t n = std::min<size_t>(s.nickname.size(), 10);
            user.NameLength = n;
            memcpy(user.Nickname, s.nickname.data(), n * sizeof(char16_t));
        }
        auto language = static_cast<Firmware::Language>(s.language);
        if (language != Firmware::Language::Reserved)
        {
            bool extlang = language >= Firmware::Language::Chinese;
            user.Settings &= ~Firmware::Language::Reserved;
            user.Settings |= extlang ? Firmware::Language::English : language;
            user.ExtendedSettings.ExtendedLanguage = language;
            if (extlang && !(header.ConsoleType & 0x40))
            {
                if (header.ConsoleType == 0xFF) header.ConsoleType = 0x43;
                else header.ConsoleType |= 0x43;
                user.ExtendedSettings.Unknown0 = 0x01;
                user.ExtendedSettings.SupportedLanguageMask = 0x7F;
                Count("settings add the extended header");
            }
        }
        if (s.colour != 0xFF) user.FavoriteColor = s.colour;
        if (s.birthMonth) user.BirthdayMonth = s.birthMonth;
        if (s.birthDay) user.BirthdayDay = s.birthDay;
        if (!s.message.empty())
        {
            size_t n = std::min<size_t>(s.message.size(), 26);
            user.MessageLength = n;
            memcpy(user.Message, s.message.data(), n * sizeof(char16_t));
        }
        MacAddress mac;
        memcpy(mac.data(), s.mac, 6);
        if (mac != MacAddress())
        {
            mac[0] &= 0xFC;
            header.MacAddr = mac;
            header.UpdateChecksum();
            Count("settings replace the MAC address");
        }
        fw.UpdateChecksums();
    }

    Image();
    Reset();
    Image();
}

void Rig::Refused(const std::vector<u8>& image, const std::string& why)
{
    std::vector<u8> p;
    Put32(p, why.size());
    p.insert(p.end(), why.begin(), why.end());
    p.insert(p.end(), image.begin(), image.end());
    Record('R', p);
    Count("image refused: " + why);
}

void Rig::Reset()
{
    Nds->Reset();
    Nds->CurCPU = 1;
    Op(OpReset, 0, 0, 0, 0, 0, 0, 0);
    DiffImage();
}

void Rig::BeforeData(u8 val)
{
    // Called with the block holding the control register the byte goes out under.
    u16 cnt = Le16(Blob, OffCnt);
    if (!(cnt & 0x8000)) { Count("spi data write while disabled"); return; }
    if (cnt & 0x80) { Count("spi data write while busy"); return; }
    u32 dev = (cnt >> 8) & 3;
    Count("spi transfer device " + std::to_string(dev) + " baud " + std::to_string(cnt & 3));
    Count((cnt & 0x800) ? "spi transfer holding chip select" : "spi transfer releasing chip select");

    if (dev == 0)
    {
        bool hold = Blob[OffPwHold];
        if (!hold) { Count("power index byte"); return; }
        if (Le32(Blob, OffPwPos) != 1) { Count("power byte past the first"); return; }
        u8 index = Blob[OffPwIndex];
        u32 reg = index & 7;
        if (index & 0x80) Count("power read register " + std::to_string(reg));
        else
        {
            Count("power write register " + std::to_string(reg));
            u8 mask = Blob[OffPwRegs + 8 + reg];
            if (val & ~mask) Count("power write bits outside the mask");
        }
        if (index & 0x78) Count("power index above 7");
    }
    else if (dev == 1)
    {
        bool hold = Blob[OffFwHold];
        u8 cmd = hold ? Blob[OffFwCmd] : val;
        u32 pos = Le32(Blob, OffFwPos), addr = Le32(Blob, OffFwAddr);
        u32 mask = Nds->SPI.GetFirmware().Mask();
        bool known = cmd == 3 || cmd == 4 || cmd == 5 || cmd == 6 || cmd == 0xA || cmd == 0x9F;
        std::string name = known ? Hex(cmd) : "unknown";
        if (!hold) { Count("firmware command " + name); return; }
        if (cmd == 3 || cmd == 0xA)
        {
            std::string what = cmd == 3 ? "read" : "write";
            if (pos < 4) Count("firmware " + what + " address byte");
            else
            {
                Count("firmware " + what + " data byte");
                if (cmd == 0xA)
                {
                    // the offset the guest writes, for the dirty range
                    std::vector<u8> at;
                    Put32(at, addr & mask);
                    Record('W', at);
                }
                if ((addr & mask) == mask) Count("firmware " + what + " wraps at the image end");
                else if ((addr & 0xFF) == 0xFF) Count("firmware " + what + " crosses a page");
                if (addr > mask) Count("firmware " + what + " beyond the image size");
                if (cmd == 0xA && !(Blob[OffFwStatus] & 2)) Count("firmware write without write enable");
                if (cmd == 0xA && (Blob[OffFwStatus] & 2)) Count("firmware write with write enable");
            }
        }
        else if (cmd == 5) Count((Blob[OffFwStatus] & 2) ? "firmware status enabled" : "firmware status disabled");
        else if (cmd == 0x9F) Count("firmware JEDEC byte " + std::to_string(pos < 4 ? pos : 4));
        else Count("firmware byte after command " + name);
    }
    else if (dev == 2)
    {
        u32 pos = Le32(Blob, OffTsPos);
        if (pos == 1) Count("touch data high bits");
        else if (pos == 2) Count("touch data low bits");
        else Count("touch data past the result");
        if (val & 0x80)
        {
            u32 channel = (val >> 4) & 7;
            Count("touch channel " + std::to_string(channel) + ((val & 8) ? " 8 bit" : " 12 bit"));
            if (pos == 1 || pos == 2) Count("touch control byte during a result");
            if (channel == 6 && Le16(Blob, OffMicSample) != 0 && Blob[OffMicOpen]) Count("touch samples a nonzero microphone");
            if (channel == 6 && !Blob[OffMicOpen]) Count("microphone starts");
            bool down = !((Nds->KeyInput >> 22) & 1);
            if ((channel == 1 || channel == 5) && !down) Count("touch read with the pen up");
        }
    }
}

void Rig::Before(u32 width, u32 addr, u32 val)
{
    u16 cnt = Le16(Blob, OffCnt);
    bool cntWrite = addr == 0x040001C0 && width != 8;
    bool dataWrite = (addr == 0x040001C2 && width != 32) || (addr == 0x040001C0 && width == 32);

    if (cntWrite)
    {
        u16 next = (cnt & 0x80) | (val & 0xCF03);
        u32 dev = (cnt >> 8) & 3, to = (next >> 8) & 3;
        const u32 holds[3] = { OffPwHold, OffFwHold, 0 };
        bool held = dev < 2 && Blob[holds[dev]];
        if (cnt & 0x80) Count("spi control write while busy");
        if ((cnt & 0x8000) && !(val & 0x8000))
        {
            Count("spi disable releases device " + std::to_string(dev));
            if (held) Count("spi disable releases a held device");
        }
        else if ((cnt & 0x8000) && dev != to && held) Count("spi device change with chip select held");
        Blob[OffCnt] = next & 0xFF;
        Blob[OffCnt + 1] = next >> 8;
        if (width == 32) BeforeData((val >> 16) & 0xFF);
        Blob[OffCnt] = cnt & 0xFF;
        Blob[OffCnt + 1] = cnt >> 8;
    }
    else if (dataWrite) BeforeData(val & 0xFF);

    if (addr == 0x04000138)
    {
        u16 io = Le16(Blob, OffRtcIO);
        u16 v = width == 8 ? ((val & 0xFF) | (io & 0xFF00)) : (val & 0xFFFF);
        if (width == 8) Count("clock byte write");
        if (width == 32) Count("clock word write");
        if (!(v & 4)) return;
        if (!(io & 4)) { Count("clock chip selected"); return; }
        if (v & 2) { Count("clock pin write with the clock high"); return; }
        if (v & 0x10)
        {
            Count("clock bit written");
            u32 bit = Le32(Blob, OffRtcInputBit), pos = Le32(Blob, OffRtcInputPos);
            if (bit != 7) return;
            u8 byte = Blob[OffRtcInput] | ((v & 1) << 7);
            u8 cmd = Blob[OffRtcCmd];
            if (pos == 0)
            {
                if ((byte & 0xF0) == 0x60) Count("clock command in reversed bit order");
                else Count("clock command in plain bit order");
                const u8 rev[16] = {0x06, 0x86, 0x46, 0xC6, 0x26, 0xA6, 0x66, 0xE6, 0x16, 0x96, 0x56, 0xD6, 0x36, 0xB6, 0x76, 0xF6};
                if ((byte & 0xF0) == 0x60) byte = rev[byte & 0xF];
                if ((byte & 0x0F) != 0x06) { Count("clock command with another low nibble"); return; }
                if (byte & 0x80) Count("clock read command " + std::to_string((byte >> 4) & 7));
            }
            else if ((cmd & 0x0F) == 0x06)
            {
                u32 reg = (cmd >> 4) & 7;
                const u32 sizes[8] = {1, 3, 7, 1, 1, 3, 3, 1};    // registers 0..7
                u32 size = reg == 1 ? ((Blob[OffStatus2] & 4) ? 3 : 1) : sizes[reg];
                if (pos <= size) Count("clock write command " + std::to_string(reg) + " byte " + std::to_string(pos));
                else Count("clock write past the register");
                if (reg == 0 && pos == 1)
                {
                    bool was24 = Blob[OffStatus1] & 2, to24 = byte & 2;
                    if (byte & 1) Count("clock state reset");
                    else if (was24 != to24)
                        Count(to24 ? ((Blob[OffDate + 4] & 0x40) ? "clock to 24 hour mode in the afternoon" : "clock to 24 hour mode in the morning")
                                   : (Blob[OffDate + 4] >= 0x12 ? "clock to 12 hour mode in the afternoon" : "clock to 12 hour mode in the morning"));
                }
                if (reg == 1 && pos == 1) Count((Blob[OffStatus2] & 4) ? "alarm 1 written as three bytes" : "alarm 1 written as one byte");
                if ((reg == 2 && pos == 5) || (reg == 6 && pos == 1))
                    Count((Blob[OffStatus1] & 2) ? "clock hour written in 24 hour mode" : "clock hour written in 12 hour mode");
            }
        }
        else
        {
            Count("clock bit read");
            if (Le32(Blob, OffRtcOutputPos) == 7 && Le32(Blob, OffRtcOutputBit) == 7) Count("clock read past the eighth byte");
        }
    }
}

void Rig::Write(u32 width, u32 addr, u32 val)
{
    Before(width, addr, val);
    if (width == 8) Nds->ARM7IOWrite8(addr, val);
    else if (width == 16) Nds->ARM7IOWrite16(addr, val);
    else Nds->ARM7IOWrite32(addr, val);
    bool imageMayChange = addr == 0x040001C0 || addr == 0x040001C2;
    Op(OpWrite, width, addr, val, 0, 0, 0, 0);
    if (imageMayChange) DiffImage();
}

u32 Rig::Read(u32 width, u32 addr)
{
    if (addr >= 0x040001C0 && addr <= 0x040001C3 && (addr == 0x040001C2 || width == 32))
    {
        u16 cnt = Le16(Blob, OffCnt);
        if (!(cnt & 0x8000)) Count("spi data read while disabled");
        else if (cnt & 0x80) Count("spi data read while busy");
        else Count("spi data read device " + std::to_string((cnt >> 8) & 3));
    }
    u32 v = width == 8 ? Nds->ARM7IORead8(addr) : width == 16 ? Nds->ARM7IORead16(addr) : Nds->ARM7IORead32(addr);
    Op(OpRead, width, addr, 0, 0, 0, 0, v);
    return v;
}

void Rig::Done()
{
    if (!Pending()) return;
    u16 cnt = Le16(Blob, OffCnt);
    Count((cnt & 0x4000) ? "spi transfer ends with an interrupt" : "spi transfer ends without an interrupt");
    Nds->CancelEvent(Event_SPITransfer);
    Nds->SPI.TransferDone(0);
    Op(OpDone, 0, 0, 0, 0, 0, 0, 0);
}

void Rig::Touch(u16 x, u16 y)
{
    if (x == 0) Count("touch at x 0");
    if (x == 255) Count("touch at x 255");
    if (y == 0) Count("touch at y 0");
    if (y == 191) Count("touch at y 191");
    if (y == 0xFFF) Count("touch at the release value of y");
    if (x > 255 || (y > 191 && y != 0xFFF)) Count("touch outside the screen");
    Nds->TouchScreen(x, y);
    Op(OpTouch, x, y, 0, 0, 0, 0, 0);
}

void Rig::Release()
{
    Count("touch released");
    Nds->ReleaseScreen();
    Op(OpRelease, 0, 0, 0, 0, 0, 0, 0);
}

void Rig::Battery(bool okay)
{
    Count(okay ? "battery okay" : "battery low");
    Nds->SPI.GetPowerMan()->SetBatteryLevelOkay(okay);
    Op(OpBattery, okay, 0, 0, 0, 0, 0, 0);
}

void Rig::AfterTicks(const std::vector<u8>& before)
{
    const u8* a = &before[OffDate];
    const u8* b = &Blob[OffDate];
    bool full = before[OffStatus1] & 2;
    if (a[6] == b[6]) return;
    Count("carry: second");
    if (b[6] != 0) return;
    Count("carry: minute");
    if (b[5] != 0) return;
    Count("carry: hour");
    if (!full)
    {
        if (!(a[4] & 0x40) && (b[4] & 0x40)) Count("carry: 12 hour noon");
        if ((a[4] & 0x40) && !(b[4] & 0x40)) Count("carry: 12 hour midnight");
    }
    if (a[2] == b[2]) return;
    Count("carry: day");
    if (a[3] == 6) Count("carry: day of week wraps");
    if (a[1] == 2 && a[2] == 0x28 && b[2] == 0x29) Count("carry: 28 to 29 February");
    if (a[1] == 2 && a[2] == 0x29 && b[1] == 3) Count("carry: 29 February to March");
    if (a[1] == 2 && a[2] == 0x28 && b[1] == 3) Count("carry: 28 February to March");
    if (b[2] != 1) return;
    if (a[2] == 0x30) Count("carry: end of a 30 day month");
    if (a[2] == 0x31) Count("carry: end of a 31 day month");
    if (a[1] == b[1]) return;
    Count("carry: month");
    if (a[0] == b[0]) return;
    Count("carry: year");
    if (a[0] == 0x99 && b[0] == 0) Count("carry: end of 2099");
}

void Rig::Tick(u32 n)
{
    std::vector<u8> before = Blob;
    bool mid = (Le16(Blob, OffRtcIO) & 4) && (Le32(Blob, OffRtcInputBit) || Le32(Blob, OffRtcOutputBit));
    if (mid) Count("clock tick between two bits");
    u8 mode = Blob[OffStatus2] & 0xF;
    bool alarm2 = Blob[OffStatus2] & 0x40;
    Count("clock tick in interrupt 1 mode " + std::to_string(mode));
    for (u32 i = 0; i < n; i++)
    {
        RTC::StateData was, now;
        Nds->RTC.GetState(was);
        Nds->CancelEvent(Event_RTC);
        Nds->RTC.ClockTimer(0);
        Nds->RTC.GetState(now);
        Tickno++;
        if (now.DateTime[5] != was.DateTime[5])
        {
            if (mode == 4) Count((now.IRQFlag & 0x10) ? "alarm 1 matches" : "alarm 1 does not match");
            if (alarm2) Count((now.IRQFlag & 0x20) ? "alarm 2 matches" : "alarm 2 does not match");
        }
        if ((now.IRQFlag & 0x10) && !(was.IRQFlag & 0x10)) Count("interrupt 1 flag raised in mode " + std::to_string(mode));
        if (!(now.IRQFlag & 0x10) && (was.IRQFlag & 0x10)) Count("interrupt 1 flag cleared in mode " + std::to_string(mode));
        if ((was.IRQFlag & 1) && !(now.IRQFlag & 1)) Count("minute carry flag ends");
        if (Nds->IF[1] & (1u << IRQ_RTC))
        {
            Nds->IF[1] &= ~(1u << IRQ_RTC);
            RtcIrqs++;
            RtcIrqHash = RtcIrqHash * 31 + Tickno;
            Count("clock interrupt delivered");
        }
        else if ((now.IRQFlag & 0x30) && !(was.IRQFlag & 0x30)) Count("clock interrupt held back by RCNT");
    }
    Snapshot();
    AfterTicks(before);
    Blob = before;
    Op(OpTick, n, 0, 0, 0, 0, 0, 0);
}

void Rig::SetDateTime(s32 y, s32 mo, s32 d, s32 h, s32 mi, s32 s)
{
    s32 year = y % 100;
    if (year < 0) { Count("set date: negative year"); year = 0; }
    if (y >= 2100) Count("set date: year past 2099");
    if (mo < 1 || mo > 12) Count("set date: month out of range");
    else
    {
        const s32 days[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        s32 last = mo == 2 && !(year & 3) ? 29 : days[mo];
        if (d == last) Count("set date: last day of a month");
        if (d == last + 1) Count("set date: day after the last");
    }
    if (d < 1) Count("set date: day below 1");
    if (h < 0 || h > 23) Count("set date: hour out of range");
    if (mi < 0 || mi > 59) Count("set date: minute out of range");
    if (s < 0 || s > 59) Count("set date: second out of range");
    if (!(Blob[OffStatus1] & 2) && h >= 12 && h < 24) Count("set date: afternoon in 12 hour mode");
    Nds->RTC.SetDateTime(y, mo, d, h, mi, s);
    Op(OpDate, y, mo, d, h, mi, s, 0);
}

void Rig::Mic(u32 cycles)
{
    bool open = Blob[OffMicOpen];
    Nds->Mic.Advance(cycles);
    Snapshot();
    if (open && !Blob[OffMicOpen]) Count("microphone stops by itself");
    Op(OpMic, cycles, 0, 0, 0, 0, 0, 0);
}

void Rig::DirectBoot()
{
    for (u32 a = 0x027FF800; a < 0x027FFE00; a += 4) Nds->ARM9Write32(a, 0xA5A5A5A5);
    Nds->SPI.GetFirmwareMem()->SetupDirectBoot();
    std::vector<u8> region;
    for (u32 a = 0x027FF800; a < 0x027FFE00; a++) region.push_back(Nds->ARM9Read8(a));
    Op(OpBoot, 0, 0, 0, 0, 0, 0, 0);
    Record('B', region);

    const Firmware& fw = Nds->SPI.GetFirmware();
    auto& users = fw.GetUserData();
    bool a = users[0].ChecksumValid(), b = users[1].ChecksumValid();
    if (a && b) Count(users[0].UpdateCounter >= users[1].UpdateCounter ? "direct boot takes copy 0 by counter" : "direct boot takes copy 1 by counter");
    else if (a) Count("direct boot takes the only valid copy 0");
    else if (b) Count("direct boot takes the only valid copy 1");
    else Count("direct boot with no valid copy");
    for (const auto& u : users)
        if (u.ExtendedSettings.Unknown0 == 1) Count("direct boot with extended user data");
}

void Rig::Select()
{
    Write(16, 0x04000138, 0x0000);
    Write(16, 0x04000138, 0x0004);
}

void Rig::Deselect() { Write(16, 0x04000138, 0x0000); }

void Rig::Out(u8 val)
{
    for (int i = 0; i < 8; i++)
    {
        u16 bit = (val >> i) & 1;
        Write(16, 0x04000138, 0x0014 | bit);
        Write(16, 0x04000138, 0x0016 | bit);
    }
}

u8 Rig::In()
{
    u8 v = 0;
    for (int i = 0; i < 8; i++)
    {
        Write(16, 0x04000138, 0x0004);
        v |= (Read(16, 0x04000138) & 1) << i;
        Write(16, 0x04000138, 0x0006);
    }
    return v;
}

void Rig::Byte(u32 dev, u8 val, bool hold, u32 baud)
{
    Cnt(0x8000 | (dev << 8) | (hold ? 0x800 : 0) | baud);
    Send(val);
}
}
