// SPDX-License-Identifier: GPL-3.0-or-later
// `cartvec OUTDIR [SEED]`: drives the reference's cartridge slot with constructed
// register sequences on ROMs it builds itself, and writes one directory per case:
// rom.bin, save.bin, bios7.bin and stream.bin, the boundary stream with marker
// records for the save ranges and the slot's state. OUTDIR/insert holds ROMs at
// the limits of insertion and what the reference makes of them.
// Every library header comes before the keywords are redefined below.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include <linux/perf_event.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

// The generator reads the slot's state, which the reference keeps private.
#define private public
#define protected public
#include "stream.h"
#include "Args.h"
#include "CRC32.h"
#include "NDS.h"
#include "NDSCart.h"
#include "NDSCart/CartR4.h"
#include "NDSCart/CartRetail.h"
#include "Platform.h"
#include "Savestate.h"
#include "ROMList.h"
#undef private
#undef protected

#include "machine.h"

using namespace melonDS;
using namespace refcore_hooks;

// The hooks of the reference this tool does not use.
namespace refcore_hooks
{
void (*Insn)(melonDS::ARM*) = nullptr;
void (*Event)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Audio)(int16_t, int16_t) = nullptr;
void (*Turn)(uint32_t, bool) = nullptr;
}

namespace melonDS::NDSCart
{
bool ReadROMParams(u32 gamecode, ROMListEntry* params);
}

namespace
{

// The marks of check/console.blood.
enum : u32 { kMarkCase, kMarkSave, kMarkField, kMarkSramCrc, kMarkKey1Crc, kMarkSecureCrc, kMarkCheck,
             kMarkReset, kMarkBoot, kMarkLoaded, kMarkInsert };

bool g_saved = false;

}

namespace melonDS::Platform
{
// What the reference hands to the frontend's save file.
void WriteNDSSave(const u8*, u32, u32 offset, u32 length, void*)
{
    g_saved = true;
    REFCORE_NOTE(None, Cart, kMarkSave, offset, length);
}
}

namespace
{

std::map<std::string, u64> g_reached;
void Reached(const std::string& path) { g_reached[path]++; }

struct Rng
{
    std::mt19937_64 g;
    u32 operator()(u32 n) { return (u32)(g() % n); }
    u32 Word() { return (u32)g(); }
    bool Chance(u32 percent) { return (*this)(100) < percent; }
    template <typename T, size_t N> T Of(const T (&list)[N]) { return list[(*this)(N)]; }
};

void Fail(const std::string& what)
{
    fprintf(stderr, "cartvec: %s\n", what.c_str());
    exit(1);
}

void WriteFile(const std::string& path, const std::vector<u8>& data)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f || fwrite(data.data(), 1, data.size(), f) != data.size() || fclose(f) != 0) Fail("cannot write " + path);
}

void Put32(std::vector<u8>& d, size_t at, u32 v)
{
    for (int i = 0; i < 4; i++) d[at + i] = (u8)(v >> (8 * i));
}

u32 Get32(const u8* d) { u32 v; memcpy(&v, d, 4); return v; }

enum Secure { SecureDecrypted, SecureEncrypted, SecureMarkedTwice };

struct Rom
{
    u32 code = 0;
    u32 length = 0x40000;          // of the file
    u32 arm9 = 0x4000, arm9Length = 0x1000;
    u32 arm7 = 0x20000, arm7Length = 0x800;
    Secure secure = SecureDecrypted;
    u8 unit = 0;
    u32 region = 0;
};

std::vector<u8> Build(const Rom& r, Rng& rng)
{
    std::vector<u8> d(r.length);
    for (u32 i = 0; i + 4 <= r.length && i < 0x200000; i += 4) Put32(d, i, rng.Word());
    memset(d.data(), 0, std::min<size_t>(0x200, d.size()));
    memcpy(d.data(), "CARTVEC", 7);
    Put32(d, 0x0C, r.code);
    d[0x12] = r.unit;
    Put32(d, 0x20, r.arm9);
    Put32(d, 0x2C, r.arm9Length);
    Put32(d, 0x30, r.arm7);
    Put32(d, 0x3C, r.arm7Length);
    Put32(d, 0x1B0, r.region);
    // also past the secure area's addresses, where the mark must not count
    if (r.secure != SecureEncrypted && r.arm9 >= 0x4000 && (size_t)r.arm9 + 0x14 <= d.size())
    {
        Put32(d, r.arm9, 0xE7FFDEFF);
        Put32(d, r.arm9 + 4, 0xE7FFDEFF);
        Put32(d, r.arm9 + 0x10, r.secure == SecureMarkedTwice ? 0xE7FFDEFF : 0x12345678);
    }
    return d;
}

// A game code the reference's list gives the save type `type`, for a plain
// retail cartridge. 0 if the list has none.
u32 CodeWithType(u32 type, u32 skip)
{
    for (size_t i = 0; i < ROMListEntryCount; i++)
    {
        u32 code = ROMList[i].GameCode;
        if (ROMList[i].SaveMemType != type) continue;
        if ((code & 0xFF) == 'I' || (code & 0xFFFFFF) == 0x505A55 || code == 0x23232323 || code == 0x414D5341)
            continue;
        if (skip-- == 0) return code;
    }
    return 0;
}

u32 UnlistedCode(Rng& rng)
{
    for (;;)
    {
        u32 code = 0;
        for (int i = 0; i < 4; i++) code |= (u32)('A' + rng(26)) << (8 * i);
        ROMListEntry e;
        if ((code & 0xFF) != 'I' && (code & 0xFFFFFF) != 0x505A55 && !NDSCart::ReadROMParams(code, &e)) return code;
    }
}

// An ARM7 BIOS image with the CRC the reference takes for the console's own, so
// that KEY1 copies its table.
std::vector<u8> ForgedBios(Rng& rng)
{
    std::vector<u8> d(0x4000);
    for (u32 i = 0; i < d.size(); i += 4) Put32(d, i, rng.Word());
    u32 reg = CRC32(d.data(), 0x3FFC) ^ 0xFFFFFFFF;
    u32 want = ARM7BIOSCRC32 ^ 0xFFFFFFFF;
    for (int i = 0; i < 32; i++)
        want = (want & 0x80000000) ? ((want ^ 0xEDB88320) << 1) | 1 : want << 1;
    Put32(d, 0x3FFC, reg ^ want);
    if (CRC32(d.data(), 0x4000) != ARM7BIOSCRC32) Fail("the forged BIOS has the wrong CRC");
    return d;
}

class CartNDS : public refcore::StreamNDS
{
public:
    using StreamNDS::StreamNDS;

    u64 Now = 1000;                       // system cycles
    u64 Field[64] {};
    bool FieldSet = false;
    std::vector<u8> Key1;
    u32 Ops = 0;

    NDSCart::NDSCartSlot& Slot() { return NDSCartSlot; }
    NDSCart::NDSCartSlot::Interface& Port(int cpu) { return NDSCartSlot.Interfaces[cpu]; }
    NDSCart::CartCommon* Card() { return NDSCartSlot.GetCart(); }
    // the part with save memory, which a homebrew cartridge lacks
    NDSCart::CartRetail* Save() { return dynamic_cast<NDSCart::CartRetail*>(NDSCartSlot.GetCart()); }
    bool Inserted() { return NDSCartSlot.GetCart() != nullptr; }
    int Owner() { return (ExMemCnt[0] >> 11) & 1; }

    // RunSystem's dispatch of one event
    void Fire(u32 event, u32 func)
    {
        SchedListMask &= ~(1u << event);
        SchedList[event].Funcs[func](SchedList[event].That, 0);
    }

    void SetTime()
    {
        ARM9Timestamp = Now << ARM9ClockShift;
        ARM7Timestamp = Now;
    }

    u64 ReadState(u32 i)
    {
        auto pack = [](const u8* b) { u64 v; memcpy(&v, b, 8); return v; };
        if (i >= 32)
        {
            auto& p = Port((i - 32) / 16);
            switch ((i - 32) % 16)
            {
            case 0: return p.SPICnt;
            case 1: return p.SPIData;
            case 2: return p.ROMCnt;
            case 3: return pack(p.ROMCommand);
            case 4: return p.Key2_Seed0;
            case 5: return p.Key2_Seed1;
            case 6: return p.ROMTransferPos;
            case 7: return p.ROMTransferLen;
            case 8: return p.ROMData[0] | (u64)p.ROMData[1] << 32;
            case 9: return p.ROMDataPosCPU;
            case 10: return p.ROMDataPosCart;
            case 11: return p.ROMDataCount;
            case 12: return p.ROMDataLate;
            case 13: return p.SPISelected;
            default: return 0;
            }
        }
        NDSCart::CartCommon* c = Card();
        NDSCart::CartRetail* r = Save();
        switch (i)
        {
        case 0: return NDSCartSlot.LogicalNum;
        case 1: return NDSCartSlot.Key2_X;
        case 2: return NDSCartSlot.Key2_Y;
        case 3: return NDSCartSlot.CPUSelect;
        case 4: return NDSCartSlot.PowerState;
        case 5: return NDSCartSlot.CartActive;
        case 6: return c ? c->ResetState : 0;
        case 7: return c ? c->CmdEncMode : 0;
        case 8: return c ? c->DataEncMode : 0;
        case 9: return c ? c->DSiMode : 0;
        case 10: return c ? pack(c->ROMCmd) : 0;
        case 11: return c ? c->ROMAddr : 0;
        case 12: return c ? c->SPISelected : 0;
        case 13: return r ? r->SRAMLength : 0;
        case 14: return r ? r->SRAMPos : 0;
        case 15: return r ? r->SRAMCmd : 0;
        case 16: return r ? r->SRAMAddr : 0;
        case 17: return r ? r->SRAMStatus : 0;
        case 18: return r ? r->SRAMSaveAddr : 0;
        case 19: return r ? r->SRAMSaveLen : 0;
        case 20: return c ? c->Type() : 0;
        case 21: return c ? c->Checksum() : 0;
        default: return 0;
        }
    }

    // Marks the fields that changed since the last check, and asks for one.
    void Check(bool all = false)
    {
        for (u32 i = 0; i < 64; i++)
        {
            bool used = i < 22 || (i >= 32 && (i - 32) % 16 < 14);
            if (!used || i == 21) continue;
            u64 v = ReadState(i);
            if (!FieldSet || v != Field[i])
            {
                Field[i] = v;
                REFCORE_NOTE(None, Cart, kMarkField, i, (u32)v, (u32)(v >> 32));
            }
        }
        if (!FieldSet)
        {
            u64 v = ReadState(21);
            REFCORE_NOTE(None, Cart, kMarkField, 21, (u32)v, 0);
        }
        FieldSet = true;
        const u8* key = reinterpret_cast<const u8*>(NDSCartSlot.Key1_KeyBuf.data());
        if (Key1.empty() || memcmp(Key1.data(), key, 0x1048) != 0)
        {
            Key1.assign(key, key + 0x1048);
            REFCORE_NOTE(None, Cart, kMarkKey1Crc, 0, 0, CRC32(key, 0x1048));
        }
        if (g_saved || all)
        {
            g_saved = false;
            u32 length = Save() ? Save()->SRAMLength : 0;
            REFCORE_NOTE(None, Cart, kMarkSramCrc, 0, 0, length ? CRC32(Save()->SRAM.get(), length) : CRC32(nullptr, 0));
        }
        REFCORE_NOTE(None, Cart, kMarkCheck);
    }

    void RunDMAs()
    {
        for (int round = 0; round < 8; round++)
        {
            bool ran = false;
            for (int n : {0, 4})
            {
                if (!DMAs[n].IsRunning()) continue;
                int cpu = n / 4;
                CurCPU = cpu;
                SetTime();
                if (cpu == 0) ARM9Target = ARM9Timestamp + (100000 << ARM9ClockShift);
                else ARM7Target = ARM7Timestamp + 100000;
                Reached(cpu ? "DMA run, ARM7" : "DMA run, ARM9");
                DMAs[n].Run();
                ran = true;
            }
            if (!ran) return;
        }
    }

    // A register write made by CPU `cpu` (0 = ARM9, 1 = ARM7).
    void Write(int cpu, u32 addr, u32 val, int width = 32)
    {
        CurCPU = cpu;
        SetTime();
        Stack.inTurn = true;
        if (width == 8) cpu ? ARM7Write8(addr, val) : ARM9Write8(addr, val);
        else if (width == 16) cpu ? ARM7Write16(addr, val) : ARM9Write16(addr, val);
        else cpu ? ARM7Write32(addr, val) : ARM9Write32(addr, val);
        Stack.inTurn = false;
        RunDMAs();
        Ops++;
        Check();
    }

    u32 Read(int cpu, u32 addr, int width = 32)
    {
        CurCPU = cpu;
        SetTime();
        Stack.inTurn = true;
        u32 v;
        if (width == 8) v = cpu ? ARM7Read8(addr) : ARM9Read8(addr);
        else if (width == 16) v = cpu ? ARM7Read16(addr) : ARM9Read16(addr);
        else v = cpu ? ARM7Read32(addr) : ARM9Read32(addr);
        Stack.inTurn = false;
        RunDMAs();
        Ops++;
        Check();
        return v;
    }

    // Runs the next of the slot's four events, if one is scheduled.
    bool Step()
    {
        u64 best = UINT64_MAX;
        for (int id = 5; id <= 8; id++)
            if (SchedListMask & (1u << id)) best = std::min<u64>(best, SchedList[id].Timestamp);
        if (best == UINT64_MAX) return false;
        Pass(std::max(Now, best));
        return true;
    }

    void Pass(u64 time)
    {
        Now = time;
        CurCPU = 1;
        SetTime();
        RunSystem(Now);
        RunDMAs();
        Ops++;
        Check();
    }

    void Settle() { for (int i = 0; i < 20000 && Step(); i++) {} }
    void Wait() { Pass(Now + 1 + (u64)(Ops % 7) * 977); }
};

constexpr u32 kSpiCnt = 0x040001A0, kSpiData = 0x040001A2, kRomCnt = 0x040001A4, kCommand = 0x040001A8;
constexpr u32 kSeeds = 0x040001B0, kExMemCnt = 0x04000204, kData = 0x04100010;

struct Case
{
    std::string dir;
    std::unique_ptr<CartNDS> nds;
    Rng& rng;
    Rom rom;
    bool direct = false;

    void Command(int cpu, const u8 (&bytes)[8])
    {
        switch (rng(3))
        {
        case 0: for (int i = 0; i < 8; i++) nds->Write(cpu, kCommand + i, bytes[i], 8); break;
        case 1: for (int i = 0; i < 8; i += 2) nds->Write(cpu, kCommand + i, bytes[i] | bytes[i + 1] << 8, 16); break;
        default: for (int i = 0; i < 8; i += 4) nds->Write(cpu, kCommand + i, Get32(bytes + i), 32); break;
        }
    }

    void Command(int cpu, u8 op, u32 address)
    {
        u8 bytes[8] = {op, (u8)(address >> 24), (u8)(address >> 16), (u8)(address >> 8), (u8)address,
                       (u8)rng(256), (u8)rng(256), (u8)rng(256)};
        Command(cpu, bytes);
    }

    // A command of the KEY1 handshake, encrypted as a game sends it.
    void Key1Command(int cpu, const u8 (&plain)[8])
    {
        u32 block[2];
        block[1] = (u32)plain[0] << 24 | plain[1] << 16 | plain[2] << 8 | plain[3];
        block[0] = (u32)plain[4] << 24 | plain[5] << 16 | plain[6] << 8 | plain[7];
        nds->Slot().Key1_Encrypt(block);
        u8 bytes[8];
        for (int i = 0; i < 4; i++)
        {
            bytes[i] = (u8)(block[1] >> (24 - 8 * i));
            bytes[4 + i] = (u8)(block[0] >> (24 - 8 * i));
        }
        Command(cpu, bytes);
    }

    // Starts a transfer: `flags` are ROMCTRL bits besides start and `release`, bit 29.
    void Start(int cpu, u32 flags, u32 release = 1u << 29)
    {
        nds->Write(cpu, kRomCnt, flags | release);
        nds->Write(cpu, kRomCnt, flags | release | 1u << 31);
    }

    // Runs a started transfer to its end. `patience` events may pass after a
    // word is ready before the CPU takes it.
    void Drain(int cpu, int patience)
    {
        int waited = 0;
        bool full = false;
        for (int i = 0; i < 40000; i++)
        {
            u32 cnt = nds->Port(cpu).ROMCnt;
            if (!(cnt & 1u << 31)) break;
            if (cnt & 1u << 23)
            {
                if (waited < patience && nds->Step()) { waited++; continue; }
                waited = 0;
                if (nds->Port(cpu).ROMDataLate) { full = true; }
                if (cnt & 1u << 30) { nds->Write(cpu, kData, rng.Word()); Reached("data port write"); }
                else { nds->Read(cpu, kData); Reached("data port read by CPU"); }
            }
            else if (!nds->Step()) break;
        }
        if (full) Reached("transfer waited for the CPU");
    }

    void Transfer(int cpu, u32 flags, int patience = 0, u32 release = 1u << 29)
    {
        Start(cpu, flags, release);
        Note(cpu, flags);
        Drain(cpu, patience);
    }

    void Note(int cpu, u32 flags)
    {
        u32 code = (flags >> 24) & 7;
        Reached("block size code " + std::to_string(code));
        Reached(flags & 1u << 27 ? "clock of 8 cycles" : "clock of 5 cycles");
        if (flags & 0x1FFF) Reached("gap 1");
        if (flags & 0x3F0000) Reached("gap 2");
        if (flags & 1u << 30) Reached("transfer towards the cartridge");
        if (flags & 1u << 15) Reached("KEY2 seeds loaded");
        Reached(nds->Port(cpu).SPICnt & 1u << 14 ? "transfer with the IRQ on" : "transfer with the IRQ off");
        if (nds->Inserted())
            Reached("command in encryption mode " + std::to_string(nds->Card()->CmdEncMode)
                    + (nds->Owner() == cpu ? "" : " from the CPU that does not own the slot"));
    }

    void RomOn(int cpu, bool irq) { nds->Write(cpu, kSpiCnt, 0x8000 | (irq ? 0x4000 : 0), 16); }
    void Own(int cpu) { nds->Write(0, kExMemCnt, cpu ? 0x0800 : 0, 16); }

    u32 Gaps()
    {
        u32 gap1 = rng.Of<u32, 6>({0, 1, 8, 0x10, 0x1FFF, 0x657});
        u32 gap2 = rng.Of<u32, 4>({0, 1, 0x18, 0x3F});
        return gap1 | gap2 << 16 | (rng.Chance(50) ? 1u << 27 : 0);
    }
};

std::unique_ptr<CartNDS> Console(const std::vector<u8>& bios7)
{
    NDSArgs args;
    args.JIT = std::nullopt;
    auto image = std::make_unique<ARM7BIOSImage>();
    if (bios7.size() == image->size())
    {
        memcpy(image->data(), bios7.data(), image->size());
        args.ARM7BIOS = std::move(image);
    }
    auto nds = std::make_unique<CartNDS>(std::move(args));
    refcore::ClockSource = nds.get();
    return nds;
}

std::string g_out;

// Builds the console and the files of a case, starts recording, and returns it.
Case Open(const std::string& name, Rng& rng, const Rom& rom, u32 saveLength, bool direct,
          const std::vector<u8>& bios = {}, bool cartridge = true)
{
    Case c {g_out + "/" + name, Console(bios), rng, rom, direct};
    mkdir(c.dir.c_str(), 0777);
    std::vector<u8> image = Build(rom, rng);
    std::vector<u8> save(saveLength);
    for (u8& b : save) b = (u8)rng(256);
    std::vector<u8> bios7(c.nds->GetARM7BIOS().begin(), c.nds->GetARM7BIOS().end());
    WriteFile(c.dir + "/rom.bin", image);
    WriteFile(c.dir + "/save.bin", save);
    WriteFile(c.dir + "/bios7.bin", bios7);

    c.nds->Reset();
    if (cartridge)
    {
        NDSCart::NDSCartArgs args {};
        if (saveLength)
        {
            args.SRAM = std::make_unique<u8[]>(saveLength);
            memcpy(args.SRAM.get(), save.data(), saveLength);
            args.SRAMLength = saveLength;
        }
        auto cart = NDSCart::ParseROM(image.data(), image.size(), nullptr, std::move(args));
        u32 type = rom.arm9 < 0x4000 || rom.code == 0x23232323 ? 0x201 : 0x101;
        if (!cart || cart->Type() != type) Fail(name + ": the reference takes the ROM as another kind of cartridge");
        c.nds->SetNDSCart(std::move(cart));
    }
    if (direct) c.nds->Slot().SetupDirectBoot("cartvec");
    // only the slot's events run
    c.nds->SchedListMask = 0;

    if (!refcore::StartStream(*c.nds, c.dir + "/stream.bin", 0, false)) Fail("cannot record in " + c.dir);
    refcore::StreamBeginFrame();
    // flags: bit 0 direct boot, bit 1 no cartridge
    REFCORE_NOTE(None, Cart, kMarkCase, (u32)direct | (cartridge ? 0u : 2u),
                 c.nds->ExMemCnt[0], c.nds->ExMemCnt[1]);
    g_saved = false;
    c.nds->Check(true);
    return c;
}

void Close(Case& c)
{
    c.nds->Settle();
    c.nds->Check(true);
    if (c.nds->Inserted() && c.rom.arm9 >= 0x4000 && c.rom.arm9 < 0x8000)
    {
        u8 area[0x800];
        c.nds->Slot().DecryptSecureArea(area);
        Reached(Get32(area) == 0xE7FFDEFF && Get32(area + 8) != 0xE7FFDEFF ? "secure area decrypted"
                                                                         : "secure area not decryptable");
        REFCORE_NOTE(None, Cart, kMarkSecureCrc, 0, 0, CRC32(area, 0x800));
        c.nds->Check();
    }
    refcore::StreamEndFrame(0);
    if (!refcore::FinishStream()) Fail("the stream of " + c.dir + " is incomplete");
}

void Reset(Case& c)
{
    REFCORE_NOTE(None, Cart, kMarkReset);
    c.nds->Slot().Reset();
    c.nds->Check();
    Reached("console reset");
}

void DirectBoot(Case& c)
{
    REFCORE_NOTE(None, Cart, kMarkBoot);
    c.nds->Slot().SetupDirectBoot("cartvec");
    c.nds->Check();
    Reached("direct boot during use");
}

// The slot goes through a savestate. The mark comes first: loading hands the
// whole save memory to the frontend.
void Reload(Case& c)
{
    Savestate saved(16 * 1024 * 1024);
    c.nds->Slot().DoSavestate(&saved);
    saved.Finish();
    Savestate loaded(saved.Buffer(), saved.Length(), false);
    REFCORE_NOTE(None, Cart, kMarkLoaded, c.nds->Slot().CartActive);
    c.nds->Slot().DoSavestate(&loaded);
    c.nds->Check(true);
    Reached("savestate loaded");
}

// A console reset, with the slot handed to `cpu` and the cartridge out of reset. Both
// CPUs set ROMCTRL bit 29, so a later change of owner leaves it out.
void PowerOn(Case& c, int cpu)
{
    c.nds->Settle();
    Reset(c);
    c.Own(cpu);
    c.RomOn(cpu, c.rng.Chance(50));
    c.nds->Write(cpu, kRomCnt, 1u << 29);
    c.nds->Write(1 - cpu, kRomCnt, 1u << 29);
}

// The handshake as the firmware runs it: reset, the unencrypted commands, KEY1
// mode, then data mode, with every command byte on the way.
void Handshake(Case& c, int cpu)
{
    PowerOn(c, cpu);
    u32 one = 7u << 24, block = 4u << 24, page = 1u << 24;

    // mode 0
    for (u32 address : {0u, 0x10u, 0xFFCu, 0xFFEu, 0x1003u, 0x200u})
    {
        u8 bytes[8] = {0, (u8)(address >> 24), (u8)(address >> 16), (u8)(address >> 8), (u8)address, 0, 0, 0};
        c.Command(cpu, bytes);
        c.Transfer(cpu, block | c.Gaps());
    }
    for (u8 op : {0x9F, 0x90, 0x3D, 0x55, 0xB7, 0xB8, 0x01})
    {
        c.Command(cpu, op, 0);
        c.Transfer(cpu, one | c.Gaps());
    }
    c.Command(cpu, 0x3C, c.rng.Word());
    c.Transfer(cpu, c.Gaps());

    // mode 1: KEY1 commands
    u8 plain[8];
    auto send = [&](u8 first, u8 third, u32 flags) {
        for (u8& b : plain) b = (u8)c.rng(256);
        plain[0] = first;
        plain[2] = third;
        c.Key1Command(cpu, plain);
        c.Transfer(cpu, flags | c.Gaps());
    };
    send(0x40, 0x12, 0);
    send(0x10, 0x00, one);
    for (u8 third : {0x40, 0x50, 0x6F, 0x70, 0x00}) send(0x2F, third, third == 0x40 ? page : block);
    send(0x60, 0x00, one);
    send(0x90, 0x00, one);
    send(0x00, 0x00, one);
    if (c.rng.Chance(30))
    {
        // the handshake again from reset
        PowerOn(c, cpu);
        c.Command(cpu, 0x3C, 0);
        c.Transfer(cpu, 0);
    }
    send(0xA5, 0x00, 0);
}

void DataCommands(Case& c, int cpu, int count)
{
    u32 size = c.rom.length;
    u32 padded = 1;
    while (padded < size) padded <<= 1;
    const u32 addresses[] = {0, 0x1FF, 0x200, 0x7FFC, 0x7FFF, 0x8000, 0x8001, 0x8002, 0x8FFC, 0x8FFD, 0x9000,
                             c.rom.arm9, size - 4, size - 1, size, padded - 4, padded - 1, padded, padded + 0x8000,
                             0xFFFFFFFF, 0x80000000};
    for (int i = 0; i < count; i++)
    {
        u32 address = c.rng.Chance(70) ? c.rng.Of(addresses) : c.rng(padded);
        u32 masked = address & (padded - 1);
        Reached(masked < 0x8000 ? "data read below 0x8000" : "data read above 0x8000");
        if (masked & 3) Reached("unaligned data read");
        if ((masked & 0xFFF) > 0xF00) Reached("data read near a page end");
        u8 op = c.rng.Chance(85) ? 0xB7 : c.rng.Of<u8, 3>({0xB8, 0x00, 0x3C});
        c.Command(cpu, op, address);
        u32 code = i < 8 ? i : c.rng.Chance(70) ? c.rng.Of<u32, 3>({7, 1, 0}) : c.rng(8);
        u32 flags = code << 24 | c.Gaps();
        if (c.rng.Chance(20))
        {
            flags |= 1u << 15;
            for (u32 s = 0; s < 8; s += 4) c.nds->Write(cpu, kSeeds + s, c.rng.Word());
            for (u32 s = 8; s < 12; s += 2) c.nds->Write(cpu, kSeeds + s, c.rng.Word() & 0xFFFF, 16);
        }
        c.RomOn(cpu, c.rng.Chance(50));
        c.Transfer(cpu, flags, c.rng.Chance(30) ? c.rng(5) : 0);
    }
}

// Things that happen while a transfer runs.
void Interruptions(Case& c, int count)
{
    CartNDS& n = *c.nds;
    for (int i = 0; i < count; i++)
    {
        int cpu = c.rng(2);
        c.Own(c.rng.Chance(85) ? cpu : 1 - cpu);
        c.RomOn(cpu, c.rng.Chance(70));
        c.Command(cpu, 0xB7, 0x8000 + c.rng(0x8000));
        u32 flags = c.rng.Of<u32, 4>({1, 7, 2, 0}) << 24 | c.Gaps() | (c.rng.Chance(25) ? 1u << 30 : 0);
        c.Start(cpu, flags);
        c.Note(cpu, flags);
        int steps = c.rng(12);
        for (int s = 0; s < steps; s++)
        {
            if (c.rng.Chance(35) && (n.Port(cpu).ROMCnt & 1u << 23)) n.Read(cpu, kData);
            else n.Step();
        }
        bool busy = n.Port(cpu).ROMCnt & 1u << 31;
        switch (c.rng(10))
        {
        case 0: c.Start(cpu, c.rng(8) << 24 | c.Gaps()); if (busy) Reached("start during a transfer"); break;
        case 1: n.Write(cpu, kRomCnt, 0); Reached("ROMCTRL cleared during a transfer"); break;
        case 2: c.Own(1 - n.Owner()); Reached("owner changed during a transfer"); break;
        case 3: n.Write(cpu, kSpiCnt, 0, 16); Reached("slot switched off during a transfer"); break;
        case 4: n.Write(cpu, kSpiCnt, 0xA000, 16); c.Start(cpu, 0x07000000); Reached("start in SPI mode"); break;
        case 5: c.Command(cpu, 0xB8, 0); if (busy) Reached("command written during a transfer"); break;
        case 6: { int w = c.rng.Of<int, 3>({8, 16, 32}); n.Write(cpu, kRomCnt + c.rng(4 / (w / 8)) * (w / 8), c.rng.Word(), w);
                  Reached("ROMCTRL written during a transfer"); break; }
        case 7: c.Start(1 - cpu, 1u << 24); Reached("start by the other CPU during a transfer"); break;
        case 8: n.Read(cpu, kData); n.Read(cpu, kData); n.Read(cpu, kData); Reached("data port read before a word"); break;
        default: n.Write(cpu, kData, c.rng.Word()); n.Write(cpu, kData, c.rng.Word()); break;
        }
        c.Drain(cpu, c.rng(3));
        n.Settle();
    }
}

// The two ways a running console holds the cartridge in reset: before the owner first
// sets ROMCTRL bit 29 after a console reset, and with the slot given to a CPU whose
// bit 29 is clear while the other's is set. A set bit 29 cannot be cleared.
void Held(Case& c, int rounds)
{
    CartNDS& n = *c.nds;
    const u32 held = 0, released = 1u << 29;
    for (int i = 0; i < rounds; i++)
    {
        int owner = i & 1;
        n.Settle();
        Reset(c);
        c.Own(owner);
        c.RomOn(owner, c.rng.Chance(50));
        c.RomOn(1 - owner, c.rng.Chance(50));
        for (u8 op : {0x00, 0x9F, 0x90, 0x3C})
        {
            c.Command(owner, op, 0);
            c.Transfer(owner, 1u << 24 | c.Gaps(), 0, held);
        }
        Reached("commands before ROMCTRL bit 29 is set");

        switch (i / 3 % 3)
        {
        case 0:
            n.Write(owner, kRomCnt, released);
            Reached("reset released by the owner");
            break;
        case 1:
            c.Command(owner, 0x90, 0);
            n.Write(owner, kRomCnt, 1u << 24 | released | 1u << 31);
            c.Drain(owner, 0);
            Reached("reset released by the write that starts a transfer");
            break;
        default:
            n.Write(1 - owner, kRomCnt, released);
            owner = 1 - owner;
            c.Own(owner);
            Reached("reset released by a change of owner");
            break;
        }
        int other = 1 - owner;

        // past the unencrypted commands, where a reset shows
        c.Command(owner, 0x3C, 0);
        c.Transfer(owner, c.Gaps());
        u8 plain[8] {};
        plain[0] = i & 2 ? 0xA0 : 0x10;
        c.Key1Command(owner, plain);
        c.Transfer(owner, c.Gaps());
        if (i & 2) c.Command(owner, 0xB7, 0x8000 + c.rng(0x8000));

        u32 flags = 2u << 24 | c.Gaps();
        c.Start(owner, flags);
        c.Note(owner, flags);
        for (int s = 1 + c.rng(4); s > 0; s--) n.Step();
        switch (i % 3)
        {
        case 0:
            c.Own(other);
            c.Command(other, 0x3C, 0);
            c.Transfer(other, 1u << 24, 0, held);
            c.Own(owner);
            Reached("owner changed into reset and back during a transfer");
            break;
        case 1:
            c.Own(other);
            n.Read(owner, kData);
            n.Step();
            c.Own(owner);
            Reached("reset pulsed during a transfer");
            break;
        default:
            c.Own(other);
            c.Command(other, 0x90, 0);
            c.Start(other, flags, held);
            n.Step();
            n.Write(other, kRomCnt, flags | released | 1u << 31);
            Reached("reset released during a transfer");
            break;
        }
        c.Drain(0, 0);
        c.Drain(1, 0);
        n.Settle();
        c.Command(n.Owner(), 0x90, 0);
        c.Transfer(n.Owner(), 1u << 24);
    }
}

// A DMA channel that takes the words, on either CPU.
void Dma(Case& c, int count)
{
    CartNDS& n = *c.nds;
    for (int i = 0; i < count; i++)
    {
        int cpu = c.rng(2);
        c.Own(cpu);
        c.RomOn(cpu, c.rng.Chance(50));
        u32 words = c.rng.Of<u32, 3>({1, 1, 4});
        bool repeat = c.rng.Chance(80);
        u32 mode = cpu ? 2u << 28 : 5u << 27;
        u32 cnt = 1u << 31 | 1u << 26 | (repeat ? 1u << 25 : 0) | mode | 2u << 23 | words;
        bool late = c.rng.Chance(25);     // the channel starts with a word already waiting
        n.Write(cpu, 0x040000B8, 0);
        n.Write(cpu, 0x040000B0, kData);
        n.Write(cpu, 0x040000B4, 0x02100000);
        if (!late) n.Write(cpu, 0x040000B8, cnt);
        c.Command(cpu, 0xB7, 0x8000 + c.rng(0x8000));
        u32 flags = c.rng.Of<u32, 3>({1, 2, 7}) << 24 | c.Gaps();
        c.Start(cpu, flags);
        c.Note(cpu, flags);
        if (late)
        {
            while (!(n.Port(cpu).ROMCnt & 1u << 23) && n.Step()) {}
            n.Write(cpu, 0x040000B8, cnt);
            Reached("DMA enabled with a word waiting");
        }
        n.Settle();
        n.Write(cpu, 0x040000B8, 0);
        c.Drain(cpu, 0);
        n.Settle();
    }
}

// Arbitrary register traffic from both CPUs.
void Noise(Case& c, int count)
{
    CartNDS& n = *c.nds;
    for (int i = 0; i < count; i++)
    {
        int cpu = c.rng(2);
        u32 pick = c.rng(100);
        if (pick < 30)
        {
            int width = c.rng.Of<int, 3>({8, 16, 32});
            u32 addr = 0x040001A0 + c.rng(32 / (width / 8)) * (width / 8);
            u32 value = c.rng.Word();
            if (addr == kSpiCnt && c.rng.Chance(70)) value |= 0x8000;
            if (addr == kSpiCnt && c.rng.Chance(50)) value &= ~0x2000u;
            n.Write(cpu, addr, value, width);
            if (n.Owner() != cpu) Reached("register write by the CPU that does not own the slot");
        }
        else if (pick < 50)
        {
            int width = c.rng.Of<int, 3>({8, 16, 32});
            n.Read(cpu, 0x040001A0 + c.rng(32 / (width / 8)) * (width / 8), width);
            if (n.Owner() != cpu) Reached("register read by the CPU that does not own the slot");
        }
        else if (pick < 62)
        {
            // only 32-bit accesses reach the data port
            int width = c.rng.Chance(60) ? 32 : c.rng.Chance(50) ? 16 : 8;
            u32 addr = kData + c.rng(32 / width) * (width / 8);
            if (pick < 58) n.Read(cpu, addr, width);
            else n.Write(cpu, addr, c.rng.Word(), width);
            if (width != 32) Reached("data port access of 8 or 16 bits");
        }
        else if (pick < 66) c.Own(c.rng(2));
        else if (pick < 74) c.Start(cpu, c.rng(8) << 24 | c.Gaps() | (c.rng.Chance(20) ? 1u << 30 : 0));
        else if (pick < 80) c.Command(cpu, c.rng.Of<u8, 6>({0xB7, 0xB8, 0x9F, 0x90, 0x3C, 0x00}), c.rng(0x20000));
        else if (pick < 82) { u8 p[8] {}; p[0] = c.rng.Of<u8, 4>({0x4F, 0x1F, 0x2F, 0xAF}); c.Key1Command(cpu, p); }
        else if (pick < 97) n.Step();
        else n.Wait();
    }
}

struct Spi
{
    Case& c;
    int cpu;

    void Cnt(u32 value) { c.nds->Write(cpu, kSpiCnt, value, 16); }

    // One byte with chip select held or not; waits until it has left.
    u32 Byte(u32 value, bool hold, bool wait = true)
    {
        CartNDS& n = *c.nds;
        u32 cnt = 0xA000 | (hold ? 0x40 : 0) | c.rng(4) | (c.rng.Chance(10) ? 0x4000 : 0);
        Cnt(cnt);
        u32 how = c.rng(3);
        if (how == 0) n.Write(cpu, kSpiData, value, 8);
        else if (how == 1) n.Write(cpu, kSpiData, value, 16);
        else n.Write(cpu, kSpiCnt, cnt | value << 16, 32);
        if (!wait) return 0;
        n.Settle();
        return c.rng.Chance(50) ? n.Read(cpu, kSpiData, 8) : n.Read(cpu, kSpiCnt, 32);
    }

    // A command with `bytes` after it. The chip select line falls after the last.
    void Command(const std::vector<u8>& bytes)
    {
        for (size_t i = 0; i < bytes.size(); i++) Byte(bytes[i], i + 1 < bytes.size());
    }
};

const char* Chip(u32 length, u32 type)
{
    if (type == 0) return "no save memory";
    if (type == 1) return "tiny EEPROM";
    if (type == 2) return length > 65536 ? "EEPROM with 3 address bytes" : "EEPROM";
    return "flash";
}

std::vector<u8> AddressBytes(u32 type, u32 length, u32 address)
{
    if (type == 1) return {(u8)address};
    if (type == 2 && length <= 65536) return {(u8)(address >> 8), (u8)address};
    return {(u8)(address >> 16), (u8)(address >> 8), (u8)address};
}

// Every command of the save memory, with writes enabled and not, at the ends of
// the memory and of its pages, and select and release at every point.
void Save(Case& c, int rounds)
{
    CartNDS& n = *c.nds;
    int cpu = c.rng(2);
    c.Own(cpu);
    Spi spi {c, cpu};
    u32 length = n.Save()->SRAMLength, type = n.Save()->SRAMType;
    std::string chip = Chip(length, type);
    std::vector<u32> places = {0, 1, 0xFF, 0x100, 0x1FE, 0x1FF, 0x200, 0xFFFF, 0x10000, 0xFFFFFF};
    if (length)
        for (u32 at : {length - 1, length - 2, length, length + 1, length / 2}) places.push_back(at);

    auto run = [&](u8 command, u32 address, u32 count, bool enable) {
        Reached(chip + ": command " + std::to_string(command) + (enable ? " with writes enabled" : " protected"));
        if (enable) spi.Command({0x06});
        std::vector<u8> bytes = {command};
        for (u8 b : AddressBytes(type, length, address)) bytes.push_back(b);
        if (command == 0x0B && type == 3) bytes.push_back((u8)c.rng(256));
        for (u32 i = 0; i < count; i++) bytes.push_back((u8)c.rng(256));
        spi.Command(bytes);
        if (length && (address & (length - 1)) + count > length) Reached(chip + ": address wraps");
        if (c.rng.Chance(30)) spi.Command({0x05, 0, 0});
        if (c.rng.Chance(20)) spi.Command({0x04});
    };

    for (int command : {0x02, 0x03, 0x0A, 0x0B, 0x05, 0x9F, 0x01, 0x04, 0x06, 0x07, 0x00, 0xD8, 0xDB, 0xAB})
        for (bool enable : {false, true})
        {
            u32 address = c.rng.Of<u32, 4>({0, 1, 0x1FE, 0xFF}) + (length > 16 && c.rng.Chance(50) ? length - 8 : 0);
            run(command, address, c.rng(6), enable);
        }
    spi.Command({0x06});
    for (u8 value : {0x00, 0x04, 0x08, 0x0C, 0xFF}) spi.Command({0x01, value, (u8)~value});
    spi.Command({0x05, 0});

    // a byte write of the low half of AUXSPICNT moves the chip select line too
    spi.Command({0x06});
    std::vector<u8> write = {(u8)(type == 3 ? 0x0A : 0x02)};
    for (u8 b : AddressBytes(type, length, 8)) write.push_back(b);
    write.push_back((u8)c.rng(256));
    for (u8 b : write) spi.Byte(b, true);
    n.Write(cpu, kSpiCnt, 0x40, 8);
    spi.Command({0x05, 0});

    for (int i = 0; i < rounds; i++)
    {
        u8 command = c.rng.Of<u8, 6>({0x02, 0x03, 0x0A, 0x0B, 0xD8, 0xDB});
        if (command >= 0xD8 && (type != 3 || length > 0x80000) && c.rng.Chance(70)) command = 0x02;
        u32 address = places[c.rng((u32)places.size())];
        run(command, address, c.rng.Chance(10) ? 300 : c.rng(20), c.rng.Chance(75));
    }

    // writes of the whole memory and of one byte less and more
    if (length && length <= 0x2000)
        for (u32 count : {length - 1, length, length + 1})
        {
            run(type == 3 ? 0x0A : 0x02, 3, count, true);
            Reached(chip + ": write of about the whole memory");
        }

    // releases at every point
    for (int i = 0; i < rounds * 3; i++)
    {
        switch (c.rng(12))
        {
        case 0: spi.Cnt(0xA040); break;                             // select without a byte
        case 1: spi.Cnt(0x8000); Reached("SPI released by the slot mode bit"); break;
        case 2: spi.Cnt(0); break;
        case 3: n.Write(cpu, kSpiCnt + 1, c.rng.Of<u32, 4>({0xA0, 0x80, 0xE0, 0x20}), 8); break;
        case 4: spi.Byte(c.rng(256), c.rng.Chance(50), false);      // a second byte while busy
                spi.Byte(c.rng(256), true, false);
                Reached("SPI byte written while busy"); break;
        case 5: c.Own(1 - cpu); spi.Byte(c.rng(256), c.rng.Chance(50)); c.Own(cpu);
                Reached("SPI byte by the CPU that does not own the slot"); break;
        case 6: Reset(c); Reached("console reset during SPI"); break;
        case 7: { Spi other {c, 1 - cpu}; other.Cnt(0xA040); other.Cnt(0); break; }
        case 8: spi.Byte(c.rng.Of<u32, 8>({0x02, 0x03, 0x06, 0x0A, 0x05, 0xD8, 0x01, 0x04}), true);
                Reached("SPI byte held"); break;
        case 9: spi.Byte(c.rng(256), false); Reached("SPI released by a byte without hold"); break;
        case 10: { u32 a = c.rng(0x10000); u32 count = 1 + c.rng(8); for (u32 k = 0; k < count; k++) spi.Byte(k ? a >> (k & 3) : 0x02, true); break; }
        default: spi.Byte(0x06, false); break;
        }
    }
}

void SlotTwo(Case& c)
{
    CartNDS& n = *c.nds;
    const u32 bases[] = {0x08000000, 0x08800000, 0x09000000, 0x09FFFFF0, 0x0A000000, 0x0A800000, 0x0AFFFFF0};
    for (u32 timing = 0; timing < 4; timing++)
        for (u32 arm7 = 0; arm7 < 2; arm7++)
            for (u32 other = 0; other < 4; other++)
            {
                // the owner's access times come from its own copy of EXMEMCNT
                n.Write(0, kExMemCnt, arm7 << 7 | (arm7 ? other : timing) << 2, 16);
                n.Write(1, kExMemCnt, (arm7 ? timing : other) << 2, 16);
                for (int cpu = 0; cpu < 2; cpu++)
                    for (u32 base : bases)
                        for (int width : {8, 16, 32})
                        {
                            u32 addr = base + (c.rng(0x40000) & ~(width / 8 - 1) & 0x3FFFF);
                            if (c.rng.Chance(30)) addr = base + (width == 8 ? c.rng(4) : width == 16 ? 2 : 0);
                            addr &= 0x0AFFFFFF;
                            if (other == 0) n.Read(cpu, addr, width);
                            else if (c.rng.Chance(40)) n.Read(cpu, addr, width);
                            else if (c.rng.Chance(10)) n.Write(cpu, addr, c.rng.Word(), width);
                            Reached(std::string("slot 2 ") + (base >= 0x0A000000 ? "save" : "ROM") + " area, "
                                    + std::to_string(width) + " bits, decay " + std::to_string(timing)
                                    + ((u32)cpu == arm7 ? ", owner" : ", not the owner"));
                        }
                // the last addresses of the ROM area and the first of the save area
                for (u32 addr : {0x09FFFFFCu, 0x09FFFFFEu, 0x09FFFFFFu, 0x0A000000u})
                    for (int width : {8, 16, 32})
                        n.Read(arm7, addr & ~(width / 8 - 1), width);
                Reached("slot 2 reads at the end of the ROM area");
            }
}

// Commands 0xC0 and 0xC1 of a homebrew cartridge, which read and write its sector
// buffer. Some transfers run against the command's direction.
void Sectors(Case& c, int count)
{
    for (int i = 0; i < count; i++)
    {
        int cpu = c.rng(2);
        c.Own(cpu);
        c.RomOn(cpu, c.rng.Chance(50));
        bool write = c.rng.Chance(50);
        c.Command(cpu, write ? 0xC1 : 0xC0, c.rng.Word());
        u32 code = c.rng(8);    // from 2 to 6 the transfer passes the end of the 512 bytes
        bool outward = c.rng.Chance(90) ? write : !write;
        c.Transfer(cpu, code << 24 | c.Gaps() | (outward ? 1u << 30 : 0), c.rng.Chance(20) ? c.rng(5) : 0);
        Reached(std::string(write ? "sector write" : "sector read") + (outward == write ? "" : ", wrong direction"));
    }
}

// Reads the whole sector buffer, which shows what a reset or a new cartridge left.
void ReadSector(Case& c, int cpu)
{
    c.Own(cpu);
    c.RomOn(cpu, false);
    c.Command(cpu, 0xC0, 0);
    c.Transfer(cpu, 1u << 24);
    Reached("sector read back");
}

// Reset, direct boot and savestate loading, each with a transfer running and a
// chip select held.
void Restarts(Case& c, int count)
{
    CartNDS& n = *c.nds;
    for (int i = 0; i < count; i++)
    {
        int cpu = c.rng(2);
        if (c.rng.Chance(30)) Handshake(c, cpu);
        Noise(c, c.rng(60));
        c.Own(cpu);
        n.Write(cpu, kRomCnt, 1u << 29);
        c.RomOn(cpu, c.rng.Chance(50));
        c.Command(cpu, 0xB7, 0x8000 + c.rng(0x8000));
        c.Start(cpu, c.rng.Of<u32, 3>({1, 7, 2}) << 24 | c.Gaps());
        for (int s = c.rng(6); s > 0; s--) n.Step();
        n.Write(cpu, kSpiCnt, 0xA040, 16);
        for (u8 byte : {0x06, 0x02, 0x00, 0x10, 0x55, 0x66})
        {
            n.Write(cpu, kSpiData, byte, 8);
            n.Settle();
        }
        switch (i % 3)
        {
        case 0: Reset(c); break;
        case 1: DirectBoot(c); break;
        default: Reload(c); break;
        }
        n.Read(cpu, kRomCnt);
        n.Read(cpu, kSpiCnt);
        n.Settle();
        DataCommands(c, cpu, 2);
    }
}

// Puts the cartridge of `image` in the slot while the console runs, as rom<n>.bin of the
// case. The reference ejects the one in it first. A ROM it refuses changes nothing.
void Replace(Case& c, int number, const std::vector<u8>& image, u32 saveLength)
{
    std::vector<u8> save(saveLength);
    for (u8& b : save) b = (u8)c.rng(256);
    WriteFile(c.dir + "/rom" + std::to_string(number) + ".bin", image);
    WriteFile(c.dir + "/save" + std::to_string(number) + ".bin", save);
    NDSCart::NDSCartArgs args {};
    if (saveLength)
    {
        args.SRAM = std::make_unique<u8[]>(saveLength);
        memcpy(args.SRAM.get(), save.data(), saveLength);
        args.SRAMLength = saveLength;
    }
    auto cart = NDSCart::ParseROM(image.data(), image.size(), nullptr, std::move(args));
    Reached(cart ? "cartridge replaced" : "replacement refused");
    {
        // open around the insertion, so what the slot does in it is marked as the slot's
        REFCORE_CALL(None, Cart, kMarkInsert, number, cart != nullptr);
        if (cart) c.nds->SetNDSCart(std::move(cart));
    }
    c.nds->FieldSet = false;     // the checksum is marked only when all fields are
    c.nds->Check(true);
}

// A ROM transfer that waits for the CPU and an enabled save write that has not ended.
void Busy(Case& c, int cpu)
{
    c.Own(cpu);
    c.RomOn(cpu, true);
    c.Command(cpu, 0xB7, 0x8000 + c.rng(0x8000));
    c.Start(cpu, 1u << 24 | c.Gaps());
    Spi spi {c, cpu};
    spi.Command({0x06});
    for (u8 byte : {0x02, 0x00, 0x10, 0x55}) spi.Byte(byte, true);
}

// The running transfer and the save write go on after the slot was given another ROM.
void GoOn(Case& c, int cpu)
{
    Spi spi {c, cpu};
    spi.Byte(0x66, false);
    spi.Command({0x06});
    spi.Command({0x0A, 0x00, 0x00, 0x20, 0x77});
    spi.Command({0x05, 0});
    c.RomOn(cpu, true);
    c.Drain(cpu, 0);
    c.nds->Settle();
}

// What the reference makes of a ROM, in the words of the core's refusals.
struct Inserter
{
    std::string dir;
    FILE* list;
    Rng& rng;
    int count = 0;

    void Add(const Rom& r, const std::string& what, const std::vector<u8>* made = nullptr, u32 sparseLength = 0)
    {
        std::vector<u8> image = made ? *made : Build(r, rng);
        std::string name = std::to_string(count++) + ".bin";
        WriteFile(dir + "/" + name, image);
        size_t length = image.size();
        if (sparseLength)
        {
            if (truncate((dir + "/" + name).c_str(), sparseLength) != 0) Fail("cannot extend " + name);
            length = sparseLength;
            image.resize(length);
        }

        auto nds = Console({});
        nds->Reset();
        std::unique_ptr<NDSCart::CartCommon> cart;
        // the reference rejects these lengths before it reads the image
        if (length >= 0x1000 && length <= 512u * 1024 * 1024)
            cart = NDSCart::ParseROM(image.data(), (u32)length, nullptr, std::nullopt);
        std::string kind;
        u32 chip = 0, checksum = 0, saveType = 0, saveLength = 0, secure = 0;
        if (!cart)
            kind = length < 0x1000 || length > 512u * 1024 * 1024 ? "size" : "header";
        else
        {
            switch (cart->Type())
            {
            case 0x101: kind = (cart->GetHeader().IsDSi() && cart->IsDSi) ? "DSi" : "retail"; break;
            case 0x102: kind = "NAND save"; break;
            case 0x103: kind = "infrared"; break;
            case 0x104: kind = "Bluetooth"; break;
            case 0x201: kind = "homebrew"; break;
            default: Fail("unknown cartridge type");
            }
            // the reference's R4 card reports the homebrew type
            if (dynamic_cast<NDSCart::CartR4*>(cart.get())) kind = "R4 flash card";
        }
        // A program size that wraps 32 bits passes the reference's check, and the
        // reference then reads past its image. The core refuses the header.
        if (cart)
        {
            const NDSHeader& h = cart->GetHeader();
            u64 padded = cart->GetROMLength();
            if ((u64)h.ARM9ROMOffset + h.ARM9Size > padded || (u64)h.ARM7ROMOffset + h.ARM7Size > padded)
                kind = "header";
        }
        if (kind == "retail" || kind == "homebrew")
        {
            fprintf(stderr, "insert %s: %s\n", name.c_str(), what.c_str());
            nds->SetNDSCart(std::move(cart));
            auto* card = nds->Card();
            chip = card->ID();
            if (auto* save = nds->Save())
            {
                saveType = save->SRAMType;
                saveLength = save->SRAMLength;
            }
            checksum = card->Checksum();
            u32 arm9 = card->GetHeader().ARM9ROMOffset;
            if (arm9 >= 0x4000 && arm9 < 0x8000 && (size_t)arm9 + 0x800 <= card->GetROMLength())
                secure = CRC32(card->GetROM() + arm9, 0x800);
        }
        Reached("insert: " + kind + (what.empty() ? "" : ", " + what));
        fprintf(list, "%s,%s,%u,%u,%u,%u,%u,%s\n", name.c_str(), kind.c_str(), chip, checksum, saveType, saveLength,
                secure, what.c_str());
    }
};

void Insertions(Rng& rng)
{
    std::string dir = g_out + "/insert";
    mkdir(dir.c_str(), 0777);
    Inserter in {dir, fopen((dir + "/list.csv").c_str(), "w"), rng};
    if (!in.list) Fail("cannot write the insertion list");
    Rom base;
    base.code = UnlistedCode(rng);
    base.length = 0x8000;
    base.arm9 = 0x4000;
    base.arm9Length = 0x100;
    base.arm7 = 0x6000;
    base.arm7Length = 0x100;

    auto with = [&](auto&& change) { Rom r = base; change(r); return r; };
    for (u32 length : {0xFFFu, 0x1000u, 0x1001u, 0x2000u})
        in.Add(with([&](Rom& r) { r.length = length; r.arm9 = 0x4000; r.arm7 = 0x200; r.arm9Length = 0; r.arm7Length = 0; }),
               "length " + std::to_string(length));
    in.Add(with([](Rom& r) { r.arm9 = 0x200; }), "ARM9 at 0x200");
    in.Add(with([](Rom& r) { r.arm9 = 0x1FF; }), "ARM9 at 0x1FF");
    in.Add(with([](Rom& r) { r.arm7 = 0x200; }), "ARM7 at 0x200");
    in.Add(with([](Rom& r) { r.arm7 = 0x1FF; }), "ARM7 at 0x1FF");
    in.Add(with([](Rom& r) { r.arm9 = 0x3FFF; }), "ARM9 at 0x3FFF");
    in.Add(with([](Rom& r) { r.arm9Length = 0x8000 - 0x4000; }), "ARM9 to the end");
    in.Add(with([](Rom& r) { r.arm9Length = 0x8000 - 0x4000 + 1; }), "ARM9 past the end");
    in.Add(with([](Rom& r) { r.arm7Length = 0x8000 - 0x6000; }), "ARM7 to the end");
    in.Add(with([](Rom& r) { r.arm7Length = 0x8000 - 0x6000 + 1; }), "ARM7 past the end");
    in.Add(with([](Rom& r) { r.arm9Length = 0xFFFFF000; }), "ARM9 end wraps");
    in.Add(with([](Rom& r) { r.arm7Length = 0xFFFFF000; }), "ARM7 end wraps");
    // the file ends before the padded image does
    in.Add(with([](Rom& r) { r.length = 0x6123; r.arm9Length = 0x3F00; r.arm7 = 0x200; }), "padded");
    in.Add(with([](Rom& r) { r.length = 0x4321; r.arm9Length = 0x100; r.arm7 = 0x7F00; }), "program in the padding");
    in.Add(with([](Rom& r) { r.length = 0x4402; r.arm7 = 0x200; }), "secure area past the file");
    for (u32 arm9 : {0x7FFCu, 0x7FFFu, 0x8000u})
        in.Add(with([&](Rom& r) { r.length = 0x10000; r.arm9 = arm9; }), "ARM9 at " + std::to_string(arm9));
    for (Secure s : {SecureDecrypted, SecureEncrypted, SecureMarkedTwice})
        in.Add(with([&](Rom& r) { r.secure = s; r.length = 0x10000; r.arm9Length = 0x1000; }),
               "secure area " + std::to_string(s));

    in.Add(with([](Rom& r) { r.code = 0x23232323; }), "code ####");
    in.Add(with([](Rom& r) { r.code = 0x23232324; }), "code $###");
    in.Add(with([](Rom& r) { r.code = 0x41414149; }), "code I");
    in.Add(with([](Rom& r) { r.code = 0x49414141; }), "I in the last letter");
    in.Add(with([](Rom& r) { r.code = 0x41505A55; }), "UZPA");
    in.Add(with([](Rom& r) { r.code = 0x41505A56; }), "VZPA");
    for (const char* title : {"SD/TF-NDS", "SD/TF-NDX", "XD/TF-NDS", "SD/TF_NDS"})
    {
        Rom r = with([](Rom& r) { r.code = 0x414D5341; });
        std::vector<u8> image = Build(r, rng);
        memset(image.data(), 0, 12);
        memcpy(image.data() + 1, title, 9);
        in.Add(r, title, &image);
        image[0] = 'A';
        in.Add(r, std::string(title) + " after a letter", &image);
    }
    {
        std::vector<u8> image = Build(base, rng);
        memset(image.data(), 0, 12);
        memcpy(image.data() + 1, "SD/TF-NDS", 9);
        in.Add(base, "R4 title with another code", &image);
    }
    // the reference reads the bytes of a game code as signed, which the KEY1 key shows
    for (u32 byte = 0; byte < 3; byte++)
        in.Add(with([&](Rom& r) { r.code |= 0x80u << (8 * byte); r.length = 0x10000; r.arm9Length = 0x1000; }),
               "game code with a high bit in byte " + std::to_string(byte));
    for (u8 unit : {0, 1, 2, 3})
        for (u32 region : {0u, 1u})
            in.Add(with([&](Rom& r) { r.unit = unit; r.region = region; }),
                   "unit " + std::to_string(unit) + " region " + std::to_string(region));
    // a homebrew cartridge has no save memory, whatever the list says of its code
    for (u32 type : {5u, 8u})
        if (u32 code = CodeWithType(type, 0))
            in.Add(with([&](Rom& r) { r.code = code; r.arm9 = 0x200; }), "listed save type " + std::to_string(type));
    for (u32 type = 0; type <= 10; type++)
    {
        u32 code = CodeWithType(type, 0);
        if (!code) { printf("cartvec: the ROM list has no plain code of save type %u\n", type); continue; }
        in.Add(with([&](Rom& r) { r.code = code; }), "save type " + std::to_string(type));
    }
    // the chip id at the sizes where its rule changes
    for (u32 length : {0x80000u, 0x80001u, 0x100000u, 0x100001u, 0x8000000u, 0x8000001u, 0x10000000u, 0x20000000u})
    {
        Rom r = with([](Rom&) {});
        std::vector<u8> image = Build(r, rng);
        in.Add(r, "length " + std::to_string(length), &image, length);
    }
    {
        Rom r = base;
        std::vector<u8> image = Build(r, rng);
        in.Add(r, "length 536870913", &image, 0x20000001);
    }
    fclose(in.list);

    // the save type of every code of the list and of its neighbours
    FILE* f = fopen((dir + "/types.bin").c_str(), "wb");
    if (!f) Fail("cannot write the type list");
    for (size_t i = 0; i < ROMListEntryCount; i++)
        for (u32 code : {ROMList[i].GameCode - 1, ROMList[i].GameCode, ROMList[i].GameCode + 1})
        {
            ROMListEntry e;
            u32 type = NDSCart::ReadROMParams(code, &e) ? e.SaveMemType : 2;
            u32 pair[2] = {code, type > 10 ? 0 : type};
            fwrite(pair, 4, 2, f);
        }
    for (u32 code : {0u, 0xFFFFFFFFu})
    {
        u32 pair[2] = {code, 2};
        ROMListEntry e;
        if (NDSCart::ReadROMParams(code, &e)) pair[1] = e.SaveMemType > 10 ? 0 : e.SaveMemType;
        fwrite(pair, 4, 2, f);
    }
    if (fclose(f) != 0) Fail("cannot write the type list");
}

int Count(char** command)
{
    int go[2];
    if (pipe(go) != 0) Fail("cannot make a pipe");
    pid_t child = fork();
    if (child < 0) Fail("cannot start a process");
    if (child == 0)
    {
        char byte;
        close(go[1]);
        if (read(go[0], &byte, 1) != 1) _exit(127);
        execvp(command[0], command);
        _exit(127);
    }
    perf_event_attr attr {};
    attr.size = sizeof(attr);
    attr.type = PERF_TYPE_HARDWARE;
    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    attr.disabled = 1;
    attr.enable_on_exec = 1;
    attr.inherit = 1;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    int fd = syscall(SYS_perf_event_open, &attr, child, -1, -1, 0);
    if (fd < 0) perror("cartvec: perf_event_open");
    close(go[0]);
    if (write(go[1], "x", 1) != 1) Fail("cannot start the command");
    int status = 0;
    waitpid(child, &status, 0);
    u64 instructions = 0;
    if (fd < 0 || read(fd, &instructions, sizeof(instructions)) != sizeof(instructions)) return 1;
    fprintf(stderr, "instructions: %" PRIu64 "\n", instructions);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

std::vector<u8> Unzipped(const char* path)
{
    gzFile f = gzopen(path, "rb");
    if (!f) Fail(std::string("cannot open ") + path);
    std::vector<u8> out;
    u8 chunk[65536];
    int n;
    while ((n = gzread(f, chunk, sizeof(chunk))) > 0)
        out.insert(out.end(), chunk, chunk + n);
    gzclose(f);
    if (n < 0) Fail(std::string("cannot read ") + path);
    return out;
}

long AnonymousKiB()
{
    FILE* f = fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    long kib = 0;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "RssAnon: %ld", &kib) == 1) break;
    fclose(f);
    return kib;
}

struct Call { u8 kind, to; u32 a, b, c, d; };

// The calls `cartcheck bench` makes, made on the reference, PASSES times.
int Bench(const char* romPath, const char* savePath, const char* statePath, const char* streamPath, int passes)
{
    std::vector<u8> stream = Unzipped(streamPath);
    if (stream.size() < 24 || memcmp(stream.data(), "RCSTRM01", 8) != 0) Fail(std::string(streamPath) + " is not a boundary stream");
    std::vector<Call> calls;
    for (size_t at = 24 + Get32(stream.data() + 12); at + 40 <= stream.size(); at += 40)
    {
        const u8* r = stream.data() + at;
        u8 kind = r[0], from = r[1], to = r[2];
        bool slot = to == refcore_hooks::Tag_Cart && from != refcore_hooks::Tag_Cart;
        bool slot2 = to == refcore_hooks::Tag_GBA && kind == refcore_hooks::Kind_Read;
        if (slot || slot2) calls.push_back({kind, to, Get32(r + 24), Get32(r + 28), Get32(r + 32), Get32(r + 36)});
    }
    std::vector<u8>().swap(stream);

    std::unique_ptr<CartNDS> nds = Console({});
    std::vector<u8> rom = Unzipped(romPath), save = Unzipped(savePath), state = Unzipped(statePath);
    long before = AnonymousKiB();
    NDSCart::NDSCartArgs args {};
    args.SRAM = std::make_unique<u8[]>(save.size());
    memcpy(args.SRAM.get(), save.data(), save.size());
    args.SRAMLength = save.size();
    auto cart = NDSCart::ParseROM(rom.data(), rom.size(), nullptr, std::move(args));
    if (!cart) Fail(std::string("the reference does not take ") + romPath);
    nds->Reset();
    nds->SetNDSCart(std::move(cart));
    Savestate loaded(state.data(), state.size(), false);
    if (!nds->DoSavestate(&loaded) || loaded.Error) Fail(std::string("the reference rejects ") + statePath);
    long after = AnonymousKiB();

    Savestate start(16 * 1024 * 1024);
    nds->Slot().DoSavestate(&start);
    start.Finish();
    u32 sum = 0;
    for (int pass = 0; pass < passes; pass++)
    {
        Savestate again(start.Buffer(), start.Length(), false);
        nds->Slot().DoSavestate(&again);
        for (const Call& c : calls)
        {
            if (c.to == refcore_hooks::Tag_GBA)
                sum ^= c.c ? (c.b == 32 ? nds->ARM7Read32(c.a) : c.b == 16 ? nds->ARM7Read16(c.a) : nds->ARM7Read8(c.a))
                           : (c.b == 32 ? nds->ARM9Read32(c.a) : c.b == 16 ? nds->ARM9Read16(c.a) : nds->ARM9Read8(c.a));
            else if (c.kind == refcore_hooks::Kind_Write)
            {
                if (c.b == 32) c.c ? nds->ARM7IOWrite32(c.a, c.d) : nds->ARM9IOWrite32(c.a, c.d);
                else if (c.b == 16) c.c ? nds->ARM7IOWrite16(c.a, c.d) : nds->ARM9IOWrite16(c.a, c.d);
                else c.c ? nds->ARM7IOWrite8(c.a, c.d) : nds->ARM9IOWrite8(c.a, c.d);
            }
            else if (c.kind == refcore_hooks::Kind_Read)
            {
                if (c.b == 32) sum ^= c.c ? nds->ARM7IORead32(c.a) : nds->ARM9IORead32(c.a);
                else if (c.b == 16) sum ^= c.c ? nds->ARM7IORead16(c.a) : nds->ARM9IORead16(c.a);
                else sum ^= c.c ? nds->ARM7IORead8(c.a) : nds->ARM9IORead8(c.a);
            }
            else if (c.kind == refcore_hooks::Kind_Fire)
                nds->Fire(c.a, c.b);
            else if (c.kind == refcore_hooks::Kind_CartDMA)
                nds->Port(c.a).CheckDMA();
            else
                nds->Slot().SetCPUSelect(c.a);
        }
    }
    printf("bench: %zu calls, %d passes, anonymous memory %ld KiB before insertion and %ld KiB after, check %u\n",
           calls.size(), passes, before, after, sum);
    return 0;
}

}

int main(int argc, char** argv)
{
    if (argc > 2 && strcmp(argv[1], "count") == 0)
        return Count(argv + 2);
    if (argc == 7 && strcmp(argv[1], "bench") == 0)
        return Bench(argv[2], argv[3], argv[4], argv[5], atoi(argv[6]));
    if (argc < 2)
    {
        fprintf(stderr, "usage: cartvec OUTDIR [SEED]\n       cartvec bench ROM SAVE STATE STREAM PASSES\n"
                        "       cartvec count COMMAND...\n");
        return 2;
    }
    g_out = argv[1];
    mkdir(g_out.c_str(), 0777);
    u64 seed = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1;
    Rng rng {std::mt19937_64(seed)};

    // the protocol, on a ROM with a decrypted secure area and on one without
    {
        Rom r;
        r.code = UnlistedCode(rng);
        r.length = 0x2F123;
        Case c = Open("handshake", rng, r, 0, false);
        for (int i = 0; i < 6; i++)
        {
            Handshake(c, i & 1);
            DataCommands(c, i & 1, 30);
        }
        Interruptions(c, 120);
        Close(c);
    }
    {
        Rom r;
        // command 0x3C takes the code's bytes as they are
        r.code = UnlistedCode(rng) | 0x80 << 8;
        r.length = 0x40000;
        r.secure = SecureEncrypted;
        std::vector<u8> bios = ForgedBios(rng);
        Case c = Open("handshake-key1-table", rng, r, 8192, false, bios);
        Reached("KEY1 table from the BIOS");
        Handshake(c, 0);
        DataCommands(c, 0, 20);
        Handshake(c, 1);
        Noise(c, 1500);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng) | 0x80 << 16;
        r.arm9 = 0x5000;
        std::vector<u8> bios = ForgedBios(rng);
        Case c = Open("secure-key1-table", rng, r, 0, true, bios);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        r.length = 0x80000;
        r.secure = SecureMarkedTwice;
        Case c = Open("transfers", rng, r, 0, true);
        for (int cpu = 0; cpu < 2; cpu++)
        {
            c.Own(cpu);
            c.RomOn(cpu, true);
            DataCommands(c, cpu, 60);
            // every block size with and without gaps, at both clocks, to the last byte
            for (u32 code = 0; code < 8; code++)
                for (u32 gaps : {0u, 0x3Fu << 16 | 0x1FFFu, 1u << 27, 0x003F0001u | 1u << 27})
                {
                    c.Command(cpu, 0xB7, 0x9000 - 8);
                    c.Transfer(cpu, code << 24 | gaps, code == 6 ? 3 : 0);
                    c.Transfer(cpu, code << 24 | gaps | 1u << 30, code == 5 ? 4 : 0);
                }
        }
        Sectors(c, 10);         // not commands of a game
        Interruptions(c, 200);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        Case c = Open("reset", rng, r, 0, false);
        Held(c, 18);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        Case c = Open("replace", rng, r, 8192, true);
        Rom refused = r;
        refused.arm9 = 0x1FF;
        Busy(c, 0);
        Replace(c, 1, Build(refused, rng), 0);
        GoOn(c, 0);
        Handshake(c, 0);
        Rom other;
        other.code = CodeWithType(5, 0);
        Busy(c, 1);
        Replace(c, 2, Build(other, rng), 0x40000);
        c.rom = other;
        GoOn(c, 1);
        DataCommands(c, 1, 8);
        Handshake(c, 1);
        DataCommands(c, 1, 8);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        Case c = Open("dma", rng, r, 0, true);
        Dma(c, 80);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        r.length = 0x20000;
        r.arm7 = 0x10000;
        Case c = Open("noise", rng, r, 65536, true);
        for (int i = 0; i < 4; i++) { Noise(c, 3000); c.nds->Settle(); }
        Close(c);
    }
    // the save memory: every type the list has, with no save file and with an
    // exact, a short and a long one
    const u32 lengths[] = {0, 512, 8192, 65536, 0x20000, 0x40000, 0x80000, 0x100000};
    for (u32 type = 0; type <= 7; type++)
    {
        u32 code = CodeWithType(type, 0);
        if (!code) continue;
        const u32 files[] = {0, lengths[type], lengths[type] / 2 + 3, lengths[type] + 100};
        for (int f = 0; f < 4; f++)
        {
            if (type == 0 && f > 1) continue;
            Rom r;
            r.code = code;
            u32 file = type == 0 && f == 1 ? 100 : files[f];
            Case c = Open("save-" + std::to_string(type) + "-" + std::to_string(f), rng, r, file, true);
            Reached("save type " + std::to_string(type)
                    + (f == 0 ? ", no save file" : f == 1 ? ", exact file" : f == 2 ? ", short file" : ", long file"));
            Save(c, f == 1 ? 250 : 40);
            Close(c);
        }
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        Case c = Open("restarts", rng, r, 8192, false);
        Restarts(c, 30);
        Close(c);
    }
    {
        // a secure area across word boundaries: a word three bytes before it
        // takes one byte from it
        Rom r;
        r.code = UnlistedCode(rng);
        r.arm9 = 0x5003;
        Case c = Open("secure-unaligned", rng, r, 0, false);
        for (int i = 0; i < 4; i++) Handshake(c, i & 1);
        Reached("secure area at an unaligned address");
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        Case c = Open("slot2", rng, r, 0, true);
        SlotTwo(c);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        Case c = Open("no-cartridge", rng, r, 0, false, {}, false);
        Reached("slot with no cartridge");
        for (int i = 0; i < 2; i++)
        {
            c.Own(i);
            c.RomOn(i, true);
            c.Command(i, 0xB7, 0x8000);
            c.Transfer(i, 1u << 24);
            c.nds->Write(i, kSpiCnt, 0xA040, 16);
            c.nds->Write(i, kSpiData, 0x03, 8);
            c.nds->Settle();
            c.nds->Read(i, kSpiData, 8);
        }
        Noise(c, 1500);
        // a load that found another cartridge leaves an empty slot active, and a state
        // saved then holds that
        c.nds->Slot().CartActive = true;
        Reload(c);
        Reset(c);
        DirectBoot(c);
        Noise(c, 300);
        Close(c);
    }
    {
        Rom r;
        r.code = UnlistedCode(rng);
        r.arm9 = 0x200;
        Case c = Open("homebrew", rng, r, 0, false);
        Sectors(c, 10);         // not commands yet
        for (int i = 0; i < 2; i++)
        {
            // the handshake resets the console, which keeps the sector buffer
            Handshake(c, i);
            ReadSector(c, i);
            DataCommands(c, i, 20);
            Sectors(c, 40);
        }
        Restarts(c, 12);
        Handshake(c, 0);
        Sectors(c, 20);
        Rom other;
        other.code = 0x23232323;
        Replace(c, 1, Build(other, rng), 0);
        c.rom = other;
        Handshake(c, 1);
        ReadSector(c, 1);
        Sectors(c, 20);
        Noise(c, 1500);
        Close(c);
    }
    Insertions(rng);

    FILE* paths = fopen((g_out + "/paths.txt").c_str(), "w");
    if (!paths) Fail("cannot write paths.txt");
    for (const auto& [name, n] : g_reached) fprintf(paths, "%8" PRIu64 "  %s\n", n, name.c_str());
    fclose(paths);
    printf("cartvec: seed %" PRIu64 ", %zu paths reached\n", seed, g_reached.size());
    return 0;
}
