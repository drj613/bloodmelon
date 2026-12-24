// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <zlib.h>

#include "Args.h"
#include "GPU_Soft.h"
#include "NDSCart.h"
#include "Savestate.h"
#include "SPI.h"
#include "SPI_Firmware.h"
#include "SPU.h"
#include "RTC.h"
#include "peek.h"
#include "sha256.h"

using namespace melonDS;

namespace refcore
{

double NowMs()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

bool ReadWholeFile(const std::string& path, std::vector<u8>& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 0) { fclose(f); return false; }
    out.resize(len);
    bool ok = len == 0 || fread(out.data(), 1, len, f) == (size_t)len;
    fclose(f);
    return ok;
}

// Plain or gzip-compressed, decided by the gzip magic rather than the file name.
static bool Gunzip(std::vector<u8>& data, std::string& err)
{
    if (data.size() < 2 || data[0] != 0x1F || data[1] != 0x8B) return true;

    z_stream z {};
    if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK) { err = "zlib init failed"; return false; }
    std::vector<u8> out(data.size() * 4 + 65536);
    z.next_in = data.data();
    z.avail_in = data.size();
    int rc = Z_OK;
    size_t used = 0;
    while (rc != Z_STREAM_END)
    {
        if (used == out.size()) out.resize(out.size() * 2);
        z.next_out = out.data() + used;
        z.avail_out = out.size() - used;
        rc = inflate(&z, Z_NO_FLUSH);
        used = out.size() - z.avail_out;
        if (rc != Z_OK && rc != Z_STREAM_END)
        {
            inflateEnd(&z);
            err = "corrupt or truncated gzip stream";
            return false;
        }
    }
    inflateEnd(&z);
    out.resize(used);
    data.swap(out);
    return true;
}

bool ParseInput(const std::string& path, std::vector<InputEntry>& out, std::string& err)
{
    FILE* f = fopen(path.c_str(), "r");
    if (!f) { err = "cannot open input script " + path; return false; }
    char line[256];
    int lineno = 0;
    bool ok = true;
    while (ok && fgets(line, sizeof(line), f))
    {
        lineno++;
        if (char* hash = strchr(line, '#')) *hash = 0;
        char* tok[6];
        int n = 0;
        for (char* t = strtok(line, " \t\r\n"); t && n < 6; t = strtok(nullptr, " \t\r\n")) tok[n++] = t;
        if (n == 0) continue;

        InputEntry e {};
        char* end = nullptr;
        auto number = [&](const char* s, unsigned long long max) -> unsigned long long
        {
            unsigned long long v = strtoull(s, &end, 0);
            if (*end || end == s || *s == '-' || v > max) ok = false;
            return v;
        };
        if (n != 2 && !(n == 5 && !strcmp(tok[2], "touch"))) ok = false;
        if (ok)
        {
            e.frame = number(tok[0], ~0ULL >> 1);
            e.keys = number(tok[1], 0xFFF);
            if (n == 5)
            {
                e.touch = true;
                e.x = number(tok[3], 255);
                e.y = number(tok[4], 191);
            }
            if (!out.empty() && e.frame < out.back().frame) ok = false;
        }
        if (!ok) err = path + ":" + std::to_string(lineno) + ": expected 'frame keymask [touch x y]', frames ascending";
        else out.push_back(e);
    }
    fclose(f);
    return ok;
}

bool Machine::Setup(const Config& cfg, std::string& err)
{
    VerboseLog = cfg.verbose;
    if (!cfg.input.empty() && !ParseInput(cfg.input, Input, err)) return false;

    // Cart image and save copy. Save writes stay in memory.
    std::vector<u8> rom;
    if (!ReadWholeFile(cfg.rom, rom) || rom.empty()) { err = "cannot read ROM " + cfg.rom; return false; }
    NDSCart::NDSCartArgs cartargs {};
    if (!cfg.save.empty())
    {
        std::vector<u8> save;
        if (!ReadWholeFile(cfg.save, save)) { err = "cannot read save " + cfg.save; return false; }
        cartargs.SRAM = std::make_unique<u8[]>(save.size());
        memcpy(cartargs.SRAM.get(), save.data(), save.size());
        cartargs.SRAMLength = save.size();
    }
    auto romcopy = std::make_unique<u8[]>(rom.size());
    memcpy(romcopy.get(), rom.data(), rom.size());
    auto cart = NDSCart::ParseROM(std::move(romcopy), rom.size(), nullptr, std::move(cartargs));
    if (!cart) { err = "cannot parse ROM " + cfg.rom; return false; }
    std::vector<u8>().swap(rom);

    // Built-in FreeBIOS and generated firmware, with the melonDS default user settings.
    NDSArgs args;
    args.JIT = std::nullopt;
    args.OutputSampleRate = cfg.audioRate;
    {
        auto& user = args.Firmware.GetEffectiveUserData();
        const char16_t name[] = u"melonDS";
        user.NameLength = 7;
        memcpy(user.Nickname, name, 7 * sizeof(char16_t));
        user.Settings &= ~Firmware::Language::Reserved;
        user.Settings |= Firmware::Language::English;
        user.ExtendedSettings.ExtendedLanguage = Firmware::Language::English;
        user.FavoriteColor = 0;
        user.BirthdayMonth = 1;
        user.BirthdayDay = 1;
        args.Firmware.UpdateChecksums();
    }
    FirmwareImage.assign(args.Firmware.Buffer(), args.Firmware.Buffer() + args.Firmware.Length());
    FirmwareSha256 = Sha256Hex(FirmwareImage.data(), FirmwareImage.size());

    if (cfg.makeConsole) Console = cfg.makeConsole(std::move(args));
    else Console = std::make_unique<NDS>(std::move(args), nullptr);
    if (!Console) { err = "this build cannot make that console"; return false; }
    ClockSource = Console.get();
    Console->Reset();
    // The SPU constructor always starts with 16-bit output, whatever NDSArgs says.
    if (cfg.audio10bit) Console->SPU.SetDegrade10Bit(true);

    Console->SetRenderer(std::make_unique<SoftRenderer>(*Console));
    RendererSettings rs {};
    rs.ScaleFactor = 1;
    rs.Threaded = cfg.threaded3d;
    Console->GetRenderer().SetRenderSettings(rs);

    Console->SetNDSCart(std::move(cart));
    Console->Reset();
    size_t slash = cfg.rom.find_last_of('/');
    Console->SetupDirectBoot(cfg.rom.substr(slash == std::string::npos ? 0 : slash + 1));

    // Host time is never consulted: the RTC starts at a fixed instant.
    int y, mo, d, h, mi, s;
    if (sscanf(cfg.rtc.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6)
    {
        err = "bad --rtc, expected 'YYYY-MM-DD hh:mm:ss'";
        return false;
    }
    Console->RTC.SetDateTime(y, mo, d, h, mi, s);
    Console->Start();

    NdsPeek::ClearMathRegisters(*Console);

    if (!cfg.state.empty() && !LoadState(cfg.state, err)) return false;
    UnsavedAtStart = NdsPeek::Unsaved(*Console);
    return true;
}

bool Machine::LoadState(const std::string& path, std::string& err)
{
    double t0 = NowMs();
    std::vector<u8> data;
    if (!ReadWholeFile(path, data)) { err = "cannot read state " + path; return false; }
    if (!Gunzip(data, err)) { err += ": " + path; return false; }
    double t1 = NowMs();

    Savestate state(data.data(), data.size(), false);
    if (state.Error) { err = "not a compatible savestate (magic or version): " + path; return false; }
    CartSaveRestored = false;
    if (!Console->DoSavestate(&state) || state.Error) { err = "savestate rejected by the core: " + path; return false; }
    // The core skips the cart section without an error when the ROM does not
    // match; a restored cart save is the visible sign that it was applied.
    if (Console->GetNDSSaveLength() && !CartSaveRestored)
    {
        err = "cart state not restored (was the state made with another ROM?): " + path;
        return false;
    }
    double t2 = NowMs();
    StateReadMs = t1 - t0;
    StateLoadMs = t2 - t1;
    return true;
}

u64 Machine::SysTimestamp() const
{
    return PeekSysTimestamp(*Console);
}

u32 Machine::RunFrame()
{
    while (InputPos < Input.size() && Input[InputPos].frame <= Frame)
    {
        const InputEntry& e = Input[InputPos++];
        Keys = e.keys;
        Touch = e.touch;
        TouchX = e.x;
        TouchY = e.y;
    }
    // Same order as the Qt frontend: keys, touch, frame.
    Console->SetKeyMask(Keys);
    if (Touch) Console->TouchScreen(TouchX, TouchY);
    else Console->ReleaseScreen();

    u32 lines = Console->RunFrame();
    Frame++;

    int n = Console->SPU.GetOutputSize();
    Audio.resize(n * 2);
    if (n) Audio.resize(Console->SPU.ReadOutput(Audio.data(), n) * 2);
    return lines;
}

}
