// SPDX-License-Identifier: GPL-3.0-or-later
// linkrun: two consoles in one process, linked by local wireless.
#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>

#include <sys/stat.h>

#include <zlib.h>

#include "SPI_Firmware.h"
#include "console.h"
#include "link.h"
#include "private.h"
#include "xxhash/xxhash.h"

#ifdef LINKCORE_COUNT
extern thread_local unsigned long long lk_insns[2];
#endif

using namespace lk;

namespace
{
const char* kUsage =
    "linkrun --rom FILE --out DIR --frames N [options]\n"
    "  --save0/--save1 FILE    cart save per console (read only)\n"
    "  --input0/--input1 FILE  input script per console: 'frame keymask [touch x y]'\n"
    "  --state0/--state1 FILE  core savestate to start a console from\n"
    "  --nick0/--nick1 NAME    firmware nickname (default P1, P2)\n"
    "  --fw0/--fw1 N           firmware instance number, picks the MAC (default 0, 1)\n"
    "  --rtc 'YYYY-MM-DD hh:mm:ss'\n"
    "  --consoles 1|2          default 2\n"
    "  --load DIR              continue from a pair state\n"
    "  --save-at F:DIR         write a pair state when both consoles have run F frames\n"
    "  --shot F[,F...]         write both screens as PNG after those frames\n"
    "  --shot-every N\n"
    "  --state-hash N          also hash each console's whole state every N frames\n"
    "  --transport minclock|stock   stock: melonDS LocalMP, free threads at 60 frames/s\n"
    "  --stock-timeout MS      LocalMP's host-time timeout (default 25)\n"
    "  --frame-bytes           put whole frames into the log\n"
    "  --reply-deadline CYC    --host-timeout CYC\n"
    "  --verbose\n";

struct SaveAt
{
    u64 frame;
    std::string dir;
    std::vector<u8> state[kMaxConsoles];
    u64 clockBase[kMaxConsoles] = {};
    int taken = 0;
};

struct PerConsole
{
    Console con;
    Config cfg;
    FILE* tsv = nullptr;
    FILE* audio = nullptr;
    bool done = false;
    u64 insns[2] = {}, firstFrame = 0, countedFrames = 0;
    std::vector<u32> perFrame[2];
};

struct Run
{
    int consoles = 2;
    u64 frames = 0, shotEvery = 0, stateHash = 0;
    bool stock = false;
    std::string out;
    std::set<u64> shots;
    std::vector<SaveAt> saves;
    PerConsole c[kMaxConsoles];
    std::mutex m;
};

[[noreturn]] void Die(const std::string& msg)
{
    fprintf(stderr, "linkrun: %s\n", msg.c_str());
    exit(1);
}

FILE* Open(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) Die("cannot write " + path);
    return f;
}

void WritePng(const std::string& path, const u32* top, const u32* bottom)
{
    const int w = 256, h = 384;
    std::vector<u8> raw;
    raw.reserve((w * 3 + 1) * h);
    for (int y = 0; y < h; y++)
    {
        const u32* line = y < 192 ? top + y * w : bottom + (y - 192) * w;
        raw.push_back(0);
        for (int x = 0; x < w; x++)
        {
            u32 v = line[x];
            raw.push_back(v >> 16);
            raw.push_back(v >> 8);
            raw.push_back(v);
        }
    }
    uLongf n = compressBound(raw.size());
    std::vector<u8> z(n);
    compress2(z.data(), &n, raw.data(), raw.size(), 6);

    std::vector<u8> png = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    auto be = [&](std::vector<u8>& v, u32 x) { v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x); };
    auto chunk = [&](const char* name, const u8* data, size_t len)
    {
        be(png, len);
        size_t at = png.size();
        png.insert(png.end(), name, name + 4);
        png.insert(png.end(), data, data + len);
        be(png, crc32(0, png.data() + at, len + 4));
    };
    std::vector<u8> head;
    be(head, w);
    be(head, h);
    head.insert(head.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", head.data(), head.size());
    chunk("IDAT", z.data(), n);
    chunk("IEND", nullptr, 0);
    if (!WriteWholeFile(path, png.data(), png.size())) Die("cannot write " + path);
}

u64 Hash(const void* p, size_t n) { return XXH64(p, n, 0); }

u64 Combine(std::initializer_list<std::pair<const void*, size_t>> parts)
{
    XXH64_state_t* st = XXH64_createState();
    XXH64_reset(st, 0);
    for (auto& p : parts) XXH64_update(st, p.first, p.second);
    u64 h = XXH64_digest(st);
    XXH64_freeState(st);
    return h;
}

void Record(Run& r, PerConsole& pc)
{
    Console& c = pc.con;
    melonDS::NDS& n = *c.Nds;
    auto& g = n.GPU;
    void *top = nullptr, *bottom = nullptr;
    g.GetFramebuffers(&top, &bottom);

    u64 ram = Hash(n.MainRAM, (size_t)n.MainRAMMask + 1);
    u64 vram = Combine({{g.VRAM_A, sizeof(g.VRAM_A)}, {g.VRAM_B, sizeof(g.VRAM_B)}, {g.VRAM_C, sizeof(g.VRAM_C)},
                        {g.VRAM_D, sizeof(g.VRAM_D)}, {g.VRAM_E, sizeof(g.VRAM_E)}, {g.VRAM_F, sizeof(g.VRAM_F)},
                        {g.VRAM_G, sizeof(g.VRAM_G)}, {g.VRAM_H, sizeof(g.VRAM_H)}, {g.VRAM_I, sizeof(g.VRAM_I)},
                        {g.Palette, sizeof(g.Palette)}, {g.OAM, sizeof(g.OAM)}});
    auto wifi = WifiMemory(n);
    u64 wh = Combine({{wifi.first.first, wifi.first.second}, {wifi.second.first, wifi.second.second}});
    u64 fb = top && bottom ? Combine({{top, 256 * 192 * 4}, {bottom, 256 * 192 * 4}}) : 0;
    u64 au = Hash(c.Audio.data(), c.Audio.size() * sizeof(s16));
    u64 i9 = 0, i7 = 0;
#ifdef LINKCORE_COUNT
    i9 = lk_insns[0] - pc.insns[0];
    i7 = lk_insns[1] - pc.insns[1];
    pc.insns[0] = lk_insns[0];
    pc.insns[1] = lk_insns[1];
    pc.perFrame[0].push_back(i9);
    pc.perFrame[1].push_back(i7);
#endif
    fprintf(pc.tsv, "%" PRIu64 "\t%" PRIu64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64
                    "\t%zu\t%016" PRIx64,
            c.Frame, c.Clock(), ram, vram, wh, fb, c.Audio.size() / 2, au);
    if (r.stateHash)
    {
        std::vector<u8> s;
        if (c.Frame % r.stateHash == 0 && c.SaveState(s)) fprintf(pc.tsv, "\t%016" PRIx64, Hash(s.data(), s.size()));
        else fputs("\t-", pc.tsv);
    }
#ifdef LINKCORE_COUNT
    fprintf(pc.tsv, "\t%" PRIu64 "\t%" PRIu64, i9, i7);
#endif
    fputc('\n', pc.tsv);
    fwrite(c.Audio.data(), sizeof(s16), c.Audio.size(), pc.audio);

    if (top && bottom && (r.shots.count(c.Frame) || (r.shotEvery && c.Frame % r.shotEvery == 0)))
    {
        char name[64];
        snprintf(name, sizeof(name), "/shots/c%d_%06" PRIu64 ".png", c.Id, c.Frame);
        WritePng(r.out + name, (const u32*)top, (const u32*)bottom);
    }
}

void WriteEnd(Run& r, PerConsole& pc)
{
    Console& c = pc.con;
    std::vector<u8> s;
    if (!c.SaveState(s)) Die("cannot save the end state");
    std::string base = r.out + "/c" + std::to_string(c.Id);
    if (!WriteWholeFile(base + ".end.state", s.data(), s.size())) Die("cannot write " + base);
    if (c.Nds->GetNDSSaveLength()) WriteWholeFile(base + ".end.sav", c.Nds->GetNDSSave(), c.Nds->GetNDSSaveLength());
}

void Snapshot(Run& r, int id)
{
    PerConsole& pc = r.c[id];
    for (SaveAt& s : r.saves)
    {
        if (s.frame != pc.con.Frame) continue;
        if (!pc.con.SaveState(s.state[id])) Die("cannot save a state");
        s.clockBase[id] = pc.con.ClockBase;
        if (++s.taken < r.consoles)
        {
            TheLink().StartRecording(id);
            continue;
        }
        mkdir(s.dir.c_str(), 0777);
        std::vector<u8> link;
        TheLink().Write(link, id);
        TheLink().StopRecording();
        std::string meta;
        for (int i = 0; i < r.consoles; i++)
        {
            std::string base = s.dir + "/c" + std::to_string(i);
            if (!WriteWholeFile(base + ".state", s.state[i].data(), s.state[i].size())) Die("cannot write " + base);
            meta += std::to_string(s.frame) + " " + std::to_string(s.clockBase[i]) + "\n";
            s.state[i].clear();
        }
        if (!WriteWholeFile(s.dir + "/link.bin", link.data(), link.size())
            || !WriteWholeFile(s.dir + "/pair.txt", meta.data(), meta.size()))
            Die("cannot write " + s.dir);
    }
}

void Thread(Run& r, int id)
{
    PerConsole& pc = r.c[id];
    Console& c = pc.con;
    SetThreadConsole(&c);
    Link& link = TheLink();
    link.Enter(id);
    auto start = std::chrono::steady_clock::now();
    u64 ran = 0;
    while (!link.Quitting())
    {
        c.RunFrame();
        if (link.Quitting()) break;
        if (c.Frame <= r.frames)
        {
            Record(r, pc);
            if (!r.saves.empty())
            {
                std::lock_guard<std::mutex> g(r.m);
                Snapshot(r, id);
            }
        }
        if (c.Frame == r.frames)
        {
            std::lock_guard<std::mutex> g(r.m);
            WriteEnd(r, pc);
            pc.done = true;
            bool all = true;
            for (int i = 0; i < r.consoles; i++) all &= r.c[i].done;
            if (all) { link.Quit(); break; }
        }
        if (r.stock)
            std::this_thread::sleep_until(start + std::chrono::microseconds(16715) * ++ran);
        link.FrameGate(id);
    }
    link.Leave(id);
}

void Stats(Run& r)
{
    FILE* f = Open(r.out + "/stats.txt");
    Link& l = TheLink();
    fprintf(f, "host_timeouts %" PRIu64 "\nreply_timeouts %" PRIu64 "\ndeadlocks %" PRIu64 "\nreplay_mismatches %" PRIu64 "\n",
            l.HostTimeouts, l.ReplyTimeouts, l.Deadlocks, l.ReplayMismatches);
    for (int i = 0; i < r.consoles; i++)
    {
        PerConsole& pc = r.c[i];
        fprintf(f, "console %d frames %" PRIu64 " clock %" PRIu64 "\n", i, pc.con.Frame, pc.con.Clock());
        for (int k = 0; k < 9; k++)
            fprintf(f, "console %d calls %s %" PRIu64 "\n", i, CallName((Call)k), l.Calls(i, (Call)k));
        for (int k = 0; k < Link::kReasons; k++)
        {
            WaitStats w = l.Waits(i, k);
            std::sort(w.samples.begin(), w.samples.end());
            auto pct = [&](double p) { return w.samples.empty() ? 0u : w.samples[(size_t)(p * (w.samples.size() - 1))]; };
            fprintf(f, "console %d wait %s count %" PRIu64 " total_cycles %" PRIu64 " mean %.0f p50 %u p95 %u p99 %u max %" PRIu64 "\n",
                    i, Link::ReasonName(k), w.count, w.total, w.count ? (double)w.total / w.count : 0.0,
                    pct(0.5), pct(0.95), pct(0.99), w.max);
        }
    }
    fclose(f);
}

}

int main(int argc, char** argv)
{
    static Run r;
    std::string rom, load, rtc = "2000-01-01 00:00:00";
    Params params;
    bool frameBytes = false;
    u64 firmwareHash[kMaxConsoles] = {};
    for (int i = 0; i < kMaxConsoles; i++)
    {
        r.c[i].con.Id = i;
        r.c[i].cfg.nickname = "P" + std::to_string(i + 1);
        r.c[i].cfg.firmwareId = i;
    }

    for (int a = 1; a < argc; a++)
    {
        std::string o = argv[a];
        auto next = [&]() -> std::string
        {
            if (a + 1 >= argc) Die("missing value for " + o);
            return argv[++a];
        };
        auto num = [&]() { return strtoull(next().c_str(), nullptr, 0); };
        int side = !o.empty() && (o.back() == '0' || o.back() == '1') ? o.back() - '0' : -1;
        std::string stem = side >= 0 ? o.substr(0, o.size() - 1) : o;
        if (o == "--rom") rom = next();
        else if (o == "--out") r.out = next();
        else if (o == "--frames") r.frames = num();
        else if (side >= 0 && stem == "--save") r.c[side].cfg.save = next();
        else if (side >= 0 && stem == "--input") r.c[side].cfg.input = next();
        else if (side >= 0 && stem == "--state") r.c[side].cfg.state = next();
        else if (side >= 0 && stem == "--nick") r.c[side].cfg.nickname = next();
        else if (side >= 0 && stem == "--fw") r.c[side].cfg.firmwareId = num();
        else if (o == "--rtc") rtc = next();
        else if (o == "--consoles") r.consoles = num();
        else if (o == "--load") load = next();
        else if (o == "--save-at")
        {
            std::string v = next();
            size_t colon = v.find(':');
            if (colon == std::string::npos) Die("--save-at needs FRAME:DIR");
            r.saves.push_back({strtoull(v.c_str(), nullptr, 0), v.substr(colon + 1)});
        }
        else if (o == "--shot")
        {
            std::string v = next();
            for (char* t = strtok(v.data(), ","); t; t = strtok(nullptr, ",")) r.shots.insert(strtoull(t, nullptr, 0));
        }
        else if (o == "--shot-every") r.shotEvery = num();
        else if (o == "--state-hash") r.stateHash = num();
        else if (o == "--transport")
        {
            std::string v = next();
            if (v != "minclock" && v != "stock") Die("unknown transport " + v);
            r.stock = v == "stock";
        }
        else if (o == "--frame-bytes") frameBytes = true;
        else if (o == "--stock-timeout") params.stockTimeoutMs = num();
        else if (o == "--reply-deadline") params.replyDeadline = num();
        else if (o == "--host-timeout") params.hostTimeout = num();
        else if (o == "--verbose") VerboseLog = true;
        else Die("unknown option " + o + "\n" + kUsage);
    }
    if (rom.empty() || r.out.empty() || !r.frames) Die(std::string("missing --rom, --out or --frames\n") + kUsage);
    if (r.consoles < 1 || r.consoles > kMaxConsoles) Die("--consoles is 1 or 2");
    if (r.stock && !r.saves.empty()) Die("a pair state cannot be taken from the stock transport");

    std::vector<u8> romData;
    if (!ReadWholeFile(rom, romData) || romData.empty()) Die("cannot read ROM " + rom);

    Link& link = TheLink();
    params.consoles = r.consoles;
    params.stock = r.stock;
    link.Configure(params);

    for (int i = 0; i < r.consoles; i++)
    {
        PerConsole& pc = r.c[i];
        pc.cfg.rom = rom;
        pc.cfg.rtc = rtc;
        link.Attach(&pc.con);
        std::string err;
        SetThreadConsole(&pc.con);
        if (!pc.con.Setup(pc.cfg, romData, err)) Die(err);
        auto& fw = pc.con.Nds->GetFirmware();
        firmwareHash[i] = Hash(fw.Buffer(), fw.Length());
    }
    u64 romHash = Hash(romData.data(), romData.size());
    std::vector<u8>().swap(romData);

    if (!load.empty())
    {
        std::vector<u8> meta, data;
        std::string err;
        if (!ReadWholeFile(load + "/pair.txt", meta)) Die("cannot read " + load + "/pair.txt");
        meta.push_back(0);
        const char* p = (const char*)meta.data();
        for (int i = 0; i < r.consoles; i++)
        {
            Console& c = r.c[i].con;
            unsigned long long frame, base;
            int used;
            if (sscanf(p, "%llu %llu %n", &frame, &base, &used) != 2) Die("damaged pair.txt");
            p += used;
            SetThreadConsole(&c);
            if (!ReadWholeFile(load + "/c" + std::to_string(i) + ".state", data)) Die("cannot read a console state");
            if (!c.LoadState(data.data(), data.size(), err)) Die(err);
            c.Frame = frame;
            c.ClockBase = base;
        }
        if (!ReadWholeFile(load + "/link.bin", data)) Die("cannot read link.bin");
        if (!link.Read(data.data(), data.size(), err)) Die(err);
    }
    SetThreadConsole(nullptr);

    mkdir(r.out.c_str(), 0777);
    mkdir((r.out + "/shots").c_str(), 0777);
    FILE* log = Open(r.out + "/link.jsonl");
    link.SetLog(log, frameBytes);

    // What the trace depends on besides the inputs. First line of the log.
    fprintf(log, "{\"format\":1,\"order\":\"%s\",\"reply_deadline_cycles\":%" PRIu64 ",\"host_timeout_cycles\":%" PRIu64
                 ",\"rtc\":\"%s\",\"rom_xxh64\":\"%016" PRIx64 "\",\"consoles\":[",
            r.stock ? "stock" : "min-clock", params.replyDeadline, params.hostTimeout, rtc.c_str(), romHash);
    for (int i = 0; i < r.consoles; i++)
    {
        auto& fw = r.c[i].con.Nds->GetFirmware();
        auto mac = fw.GetHeader().MacAddr;
        fprintf(log, "%s{\"nick\":\"%s\",\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"firmware_xxh64\":\"%016" PRIx64 "\"}",
                i ? "," : "", r.c[i].cfg.nickname.c_str(), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                firmwareHash[i]);
    }
    fputs("]}\n", log);
    for (int i = 0; i < r.consoles; i++)
    {
        std::string base = r.out + "/c" + std::to_string(i);
        r.c[i].tsv = Open(base + ".tsv");
        r.c[i].audio = Open(base + ".audio.raw");
    }

    link.Start();
    std::vector<std::thread> threads;
    for (int i = 0; i < r.consoles; i++) threads.emplace_back(Thread, std::ref(r), i);
    for (auto& t : threads) t.join();

    Stats(r);
    fclose(log);
    for (int i = 0; i < r.consoles; i++) { fclose(r.c[i].tsv); fclose(r.c[i].audio); }
    for (SaveAt& s : r.saves)
        if (s.taken < r.consoles) fprintf(stderr, "linkrun: pair state at frame %" PRIu64 " was not completed\n", s.frame);
    for (int i = 0; i < r.consoles; i++) r.c[i].con.Nds.reset();
    return StopRequested || link.ReplayMismatches ? 2 : 0;
}
