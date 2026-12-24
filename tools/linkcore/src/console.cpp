// SPDX-License-Identifier: GPL-3.0-or-later
#include "console.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <zlib.h>

#include "Args.h"
#include "GPU_Soft.h"
#include "NDSCart.h"
#include "RTC.h"
#include "Savestate.h"
#include "SPI_Firmware.h"
#include "private.h"

using namespace melonDS;

namespace lk
{

static thread_local Console* ThreadConsole = nullptr;
void SetThreadConsole(Console* c) { ThreadConsole = c; }
u64 ThreadClock() { return ThreadConsole && ThreadConsole->Nds ? ThreadConsole->Nds->GetSysClockCycles(0) : 0; }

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

bool WriteWholeFile(const std::string& path, const void* data, size_t n)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = n == 0 || fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

// Plain or gzip-compressed, decided by the gzip magic rather than the file name.
bool Gunzip(std::vector<u8>& data, std::string& err)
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

bool Console::Setup(const Config& cfg, const std::vector<u8>& rom, std::string& err)
{
    if (!cfg.input.empty() && !ParseInput(cfg.input, Input, err)) return false;

    // Cart save: a private copy. Writes stay in the cart's memory.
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
    auto cart = NDSCart::ParseROM(std::move(romcopy), rom.size(), this, std::move(cartargs));
    if (!cart) { err = "cannot parse ROM " + cfg.rom; return false; }

    // Built-in FreeBIOS and generated firmware. Each console gets its own
    // nickname and MAC address.
    NDSArgs args;
    args.JIT = std::nullopt;
    {
        auto& user = args.Firmware.GetEffectiveUserData();
        std::u16string name(cfg.nickname.begin(), cfg.nickname.end());
        if (name.size() > 10) name.resize(10);
        user.NameLength = name.size();
        memset(user.Nickname, 0, sizeof(user.Nickname));
        memcpy(user.Nickname, name.data(), name.size() * sizeof(char16_t));
        user.Settings &= ~Firmware::Language::Reserved;
        user.Settings |= Firmware::Language::English;
        user.ExtendedSettings.ExtendedLanguage = Firmware::Language::English;
        user.FavoriteColor = cfg.firmwareId;
        user.BirthdayMonth = 1;
        user.BirthdayDay = 1;

        // The rule the melonDS frontend uses to tell its instances apart.
        auto& header = args.Firmware.GetHeader();
        MacAddress mac = header.MacAddr;
        mac[3] += cfg.firmwareId;
        mac[4] += cfg.firmwareId * 0x44;
        mac[5] += cfg.firmwareId * 0x10;
        mac[0] &= 0xFC;
        header.MacAddr = mac;
        header.UpdateChecksum();
        args.Firmware.UpdateChecksums();
    }

    Nds = std::make_unique<NDS>(std::move(args), this);
    Nds->Reset();

    Nds->SetRenderer(std::make_unique<SoftRenderer>(*Nds));
    RendererSettings rs {};
    rs.ScaleFactor = 1;
    rs.Threaded = false;
    Nds->GetRenderer().SetRenderSettings(rs);

    Nds->SetNDSCart(std::move(cart));
    Nds->Reset();
    size_t slash = cfg.rom.find_last_of('/');
    Nds->SetupDirectBoot(cfg.rom.substr(slash == std::string::npos ? 0 : slash + 1));

    // Host time is never consulted: the RTC starts at a fixed instant.
    int y, mo, d, h, mi, s;
    if (sscanf(cfg.rtc.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6)
    {
        err = "bad --rtc, expected 'YYYY-MM-DD hh:mm:ss'";
        return false;
    }
    Nds->RTC.SetDateTime(y, mo, d, h, mi, s);
    Nds->Start();
    ZeroMathRegisters(*Nds);

    if (!cfg.state.empty())
    {
        std::vector<u8> data;
        if (!ReadWholeFile(cfg.state, data)) { err = "cannot read state " + cfg.state; return false; }
        if (!Gunzip(data, err) || !LoadCoreState(data, err)) { err += ": " + cfg.state; return false; }
    }
    ClockBase = Nds->GetSysClockCycles(0);
    return true;
}

u64 Console::Clock() const { return Nds->GetSysClockCycles(0) - ClockBase; }

void Console::RunFrame()
{
    u32 keys = 0xFFF;
    bool touch = false;
    u16 x = 0, y = 0;
    for (const InputEntry& e : Input)
    {
        if (e.frame > Frame) break;
        keys = e.keys;
        touch = e.touch;
        x = e.x;
        y = e.y;
    }
    // Same order as the Qt frontend: keys, touch, frame.
    Nds->SetKeyMask(keys);
    if (touch) Nds->TouchScreen(x, y);
    else Nds->ReleaseScreen();

    Nds->RunFrame();
    Frame++;

    int n = Nds->SPU.GetOutputSize();
    Audio.resize(n * 2);
    if (n) Audio.resize(Nds->SPU.ReadOutput(Audio.data(), n) * 2);
}

bool Console::SaveState(std::vector<u8>& out)
{
    ZeroFifoPadding(*Nds);
    std::vector<u8> buf(Savestate::DEFAULT_SIZE);
    Savestate st(buf.data(), buf.size(), true);
    if (!Nds->DoSavestate(&st) || st.Error) return false;
    st.Finish();
    u32 len = st.Length();
    std::vector<u8> extra;
    SaveExtras(*Nds, extra);
    out.clear();
    out.insert(out.end(), (u8*)&len, (u8*)&len + 4);
    out.insert(out.end(), buf.begin(), buf.begin() + len);
    out.insert(out.end(), extra.begin(), extra.end());
    return true;
}

bool Console::LoadCoreState(std::vector<u8>& data, std::string& err)
{
    Savestate st(data.data(), data.size(), false);
    if (st.Error) { err = "not a compatible savestate (magic or version)"; return false; }
    if (!Nds->DoSavestate(&st) || st.Error) { err = "savestate rejected by the core"; return false; }
    return true;
}

bool Console::LoadState(const u8* data, size_t len, std::string& err)
{
    u32 core;
    if (len < 4 || (memcpy(&core, data, 4), (size_t)core + 4 > len)) { err = "truncated console state"; return false; }
    std::vector<u8> buf(data + 4, data + 4 + core);
    if (!LoadCoreState(buf, err)) return false;
    if (!LoadExtras(*Nds, data + 4 + core, len - 4 - core)) { err = "console state extras do not match this build"; return false; }
    return true;
}

}
