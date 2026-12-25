// SPDX-License-Identifier: GPL-3.0-or-later
// A recorded boundary stream (tools/refcore/STREAM.md) as a case: the calls it
// makes into the Wi-Fi unit, run again on the reference from the savestate the
// recording starts at. Reads and effects must come out as recorded.
#include <cstring>
#include <map>
#include <sstream>

#include "rig.h"
#include "stream.h"

namespace wifivec
{

namespace
{

bool ReadFile(const std::string& path, Bytes& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    u8 buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

u32 Word(const Bytes& b, size_t at) { u32 v; memcpy(&v, b.data() + at, 4); return v; }

// The body of a savestate section, or null.
const u8* Section(const Bytes& state, const char* tag, size_t need)
{
    for (size_t at = 16; at + 16 <= state.size();)
    {
        u32 len = Word(state, at + 4);
        if (len < 16) break;
        if (!memcmp(state.data() + at, tag, 4))
            return len - 16 >= need && state.size() - at - 16 >= need ? state.data() + at + 16 : nullptr;
        at += len;
    }
    return nullptr;
}

std::map<std::string, u8> Names(const std::string& line)
{
    std::map<std::string, u8> ids;
    std::istringstream in(line);
    std::string name;
    for (int i = 0; in >> name; i++) ids[name] = (u8)i;
    return ids;
}

}

bool ReplayStream(Rig& rig, const std::string& name, const std::string& stream, const std::string& state,
                  std::string& error)
{
    Bytes s, m;
    if (!ReadFile(stream, s)) { error = "cannot read " + stream; return false; }
    if (!ReadFile(state, m)) { error = "cannot read " + state; return false; }
    refcore::StreamHeader header;
    if (s.size() < sizeof(header) || memcmp(s.data(), "RCSTRM01", 8) != 0)
    {
        error = stream + " is not a boundary stream";
        return false;
    }
    memcpy(&header, s.data(), sizeof(header));
    std::string names((const char*)s.data() + sizeof(header), header.namesSize);
    size_t line = names.find('\n');
    std::map<std::string, u8> kinds = Names(names.substr(0, line)), tags = Names(names.substr(line + 1));

    constexpr size_t kPowCntAt = 0x101802E;
    const u8* wifi = Section(m, "WIFI", at::Length);
    const u8* console = Section(m, "NDSG", kPowCntAt + 2);
    if (!wifi || !console) { error = state + " has no WIFI and NDSG sections of a DS savestate"; return false; }

    FirmwareSetup recorder;
    recorder.generated = true;      // the firmware of every refcore console
    rig.Begin(name, 1, recorder);
    u16 powcnt = (u16)(console[kPowCntAt] | console[kPowCntAt + 1] << 8);
    rig.c[0].nds->SetPowCnt2(powcnt);
    rig.Load(Bytes(wifi, wifi + at::Length));
    if (wifi[at::PowerOn]) rig.Schedule();

    u64 calls = 0, fired = 0;
    u64 want[3] = {0, 0, 0};    // schedules, cancels, interrupts
    u64 before[3] = {rig.seen[0], rig.seen[1], rig.seen[2]};
    size_t at = sizeof(header) + header.namesSize;
    for (; at + sizeof(refcore::StreamRec) <= s.size(); at += sizeof(refcore::StreamRec))
    {
        refcore::StreamRec r;
        memcpy(&r, s.data() + at, sizeof(r));
        bool own = r.from == tags["Wifi"] || r.to == tags["Wifi"];
        if ((r.kind == kinds["Read"] || r.kind == kinds["Write"]) && r.to == tags["Wifi"] && r.c == 1)
        {
            if (r.kind == kinds["Write"]) rig.Write(r.a, r.d, (int)r.b);
            else
            {
                u32 got = rig.Read(r.a, (int)r.b);
                if (got != r.d)
                {
                    char text[120];
                    snprintf(text, sizeof(text), ": call %llu reads %X from %08X, the recording %X",
                             (unsigned long long)calls, got, r.a, r.d);
                    error = stream + text;
                    return false;
                }
            }
            calls++;
        }
        else if (r.kind == kinds["WifiPower"])
        {
            rig.PowCnt((u16)((rig.c[0].nds->PowCnt2() & ~2) | (r.a & 2)));
            calls++;
        }
        else if (r.kind == kinds["Fire"] && r.a == melonDS::Event_Wifi)
        {
            if (!rig.c[0].nds->Scheduled()) { error = stream + ": the event fires and is not scheduled"; return false; }
            rig.Tick(1);
            fired++;
        }
        else if (own && r.kind == kinds["Schedule"] && (r.a & 0xFF) == melonDS::Event_Wifi) want[0]++;
        else if (own && r.kind == kinds["Cancel"] && r.a == melonDS::Event_Wifi) want[1]++;
        else if (own && r.kind == kinds["SetIRQ"] && r.from == tags["Wifi"]) want[2]++;
    }
    const char* what[3] = {"schedules", "cancels", "interrupts"};
    for (int i = 0; i < 3; i++)
    {
        if (rig.seen[i] - before[i] == want[i]) continue;
        char text[120];
        snprintf(text, sizeof(text), ": the replay %s %llu times, the recording %llu", what[i],
                 (unsigned long long)(rig.seen[i] - before[i]), (unsigned long long)want[i]);
        error = stream + text;
        return false;
    }
    fprintf(stderr, "wifivec: %s: %llu calls and %llu events\n", name.c_str(), (unsigned long long)calls,
            (unsigned long long)fired);
    rig.End();
    return true;
}

}
