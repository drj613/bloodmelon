// SPDX-License-Identifier: GPL-3.0-or-later
// `bench` (no hashing, hardware counters) and `profile` (sampling by component).
#include "commands.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstring>
#include <map>

#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <linux/perf_event.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <ucontext.h>
#include <unistd.h>

#include "NDS.h"
#include "procinfo.h"

using namespace melonDS;

namespace refcore
{
extern double ProcessStartMs;

static int PerfOpen(u32 type, u64 config, u64 period, bool inherit)
{
    perf_event_attr a {};
    a.size = sizeof(a);
    a.type = type;
    a.config = config;
    a.disabled = 1;
    a.inherit = inherit;              // threads created later (3D renderer) are included
    a.exclude_kernel = 1;
    a.exclude_hv = 1;
    a.sample_period = period;
    if (period) a.wakeup_events = 1;
    a.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
    return syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
}

struct Counter
{
    int fd = -1;
    u64 value = 0;
    bool multiplexed = false;

    void Read()
    {
        u64 v[3];
        if (fd < 0 || read(fd, v, sizeof(v)) != sizeof(v)) return;
        multiplexed = v[2] < v[1];
        value = multiplexed && v[2] ? (u64)((double)v[0] * v[1] / v[2]) : v[0];
    }
};

static double Seconds(const timeval& t) { return t.tv_sec + t.tv_usec / 1e6; }

static bool Prepare(const Options& o, Machine& m)
{
    std::string err;
    if (!m.Setup(o.cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return false; }
    return true;
}

static std::string Basename(const std::string& p)
{
    size_t s = p.find_last_of('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

static std::string JsonEscape(const std::string& s)
{
    std::string out;
    for (char c : s)
    {
        if (c == '"' || c == '\\') out += '\\';
        if ((unsigned char)c >= 0x20) out += c;
    }
    return out;
}

int CmdBench(const Options& o)
{
    Counter instr, cycles, clock;
    instr.fd = PerfOpen(PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS, 0, true);
    cycles.fd = PerfOpen(PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, 0, true);
    clock.fd = PerfOpen(PERF_TYPE_SOFTWARE, PERF_COUNT_SW_TASK_CLOCK, 0, true);
    if (instr.fd < 0 || cycles.fd < 0)
        fprintf(stderr, "refcore: perf_event_open failed (%s); counters will be null\n", strerror(errno));

    Machine m;
    if (!Prepare(o, m)) return 1;
    double startupMs = NowMs() - ProcessStartMs;
    MemoryUse loaded = ReadMemoryUse();

    for (u64 i = 0; i < o.warmup && !StopRequested; i++) m.RunFrame();

    std::string load0 = LoadAverage();
    rusage r0, r1;
    getrusage(RUSAGE_SELF, &r0);
    double t0 = NowMs();
    for (int fd : {instr.fd, cycles.fd, clock.fd})
        if (fd >= 0) { ioctl(fd, PERF_EVENT_IOC_RESET, 0); ioctl(fd, PERF_EVENT_IOC_ENABLE, 0); }

    for (u64 i = 0; i < o.frames && !StopRequested; i++) m.RunFrame();

    for (int fd : {instr.fd, cycles.fd, clock.fd})
        if (fd >= 0) ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    double wall = (NowMs() - t0) / 1e3;
    getrusage(RUSAGE_SELF, &r1);
    std::string load1 = LoadAverage();
    instr.Read();
    cycles.Read();
    clock.Read();
    MemoryUse end = ReadMemoryUse();
    if (StopRequested) return 1;

    FILE* out = OpenOutput(o.out);
    if (!out) return 1;
    double user = Seconds(r1.ru_utime) - Seconds(r0.ru_utime);
    double sys = Seconds(r1.ru_stime) - Seconds(r0.ru_stime);
    fprintf(out, "{\"mode\":\"bench\",\"state\":\"%s\",\"threaded_3d\":%s,\"warmup_frames\":%" PRIu64 ",\"frames\":%" PRIu64,
            JsonEscape(Basename(o.cfg.state)).c_str(), o.cfg.threaded3d ? "true" : "false", o.warmup, o.frames);
    fprintf(out, ",\"firmware_sha256\":\"%s\"", m.FirmwareSha256.c_str());
    fprintf(out, ",\"startup_ms\":%.2f,\"state_read_ms\":%.2f,\"state_load_ms\":%.2f", startupMs, m.StateReadMs, m.StateLoadMs);
    fprintf(out, ",\"wall_s\":%.4f,\"user_s\":%.4f,\"sys_s\":%.4f", wall, user, sys);
    if (instr.fd >= 0 && cycles.fd >= 0)
    {
        double tc = clock.value / 1e9;
        fprintf(out, ",\"instructions\":%" PRIu64 ",\"cycles\":%" PRIu64 ",\"multiplexed\":%s",
                instr.value, cycles.value, (instr.multiplexed || cycles.multiplexed) ? "true" : "false");
        fprintf(out, ",\"ipc\":%.3f,\"task_clock_s\":%.4f,\"avg_ghz\":%.3f",
                cycles.value ? (double)instr.value / cycles.value : 0, tc, tc ? cycles.value / tc / 1e9 : 0);
        fprintf(out, ",\"instructions_per_frame\":%.0f,\"cycles_per_frame\":%.0f",
                (double)instr.value / o.frames, (double)cycles.value / o.frames);
    }
    else fputs(",\"instructions\":null,\"cycles\":null", out);
    fprintf(out, ",\"fps_wall\":%.2f", wall ? o.frames / wall : 0);
    fprintf(out, ",\"peak_rss_kb\":%" PRIu64 ",\"pss_kb_after_load\":%" PRIu64 ",\"pss_kb_end\":%" PRIu64 ",\"rss_kb_end\":%" PRIu64,
            end.peakRssKb, loaded.pssKb, end.pssKb, end.rssKb);
    fprintf(out, ",\"loadavg_before\":[%s],\"loadavg_after\":[%s]}\n", load0.c_str(), load1.c_str());
    return (out != stdout ? fclose(out) : fflush(out)) ? 1 : 0;
}

// ---- profile ------------------------------------------------------------

static u64* Samples;
static size_t SampleCap, SampleCount;
static const volatile int* CurCpu;

static void OnSample(int, siginfo_t*, void* ctx)
{
    auto* u = static_cast<ucontext_t*>(ctx);
#if defined(__x86_64__)
    u64 ip = u->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    u64 ip = u->uc_mcontext.pc;
#else
#error "profile: unsupported architecture"
#endif
    // Bit 63 records which emulated CPU was current; user addresses never set it.
    if (SampleCount < SampleCap) Samples[SampleCount++] = ip | ((u64)(*CurCpu & 1) << 63);
}

struct Sym { u64 addr, size; std::string name; };

static std::vector<Sym> LoadSymbols()
{
    std::vector<Sym> syms;
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return syms;
    exe[n] = 0;
    std::string cmd = "nm -n -S --defined-only -C '" + std::string(exe) + "'";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return syms;
    static char line[16384];
    while (fgets(line, sizeof(line), p))
    {
        line[strcspn(line, "\n")] = 0;
        char* s = line;
        char* end;
        u64 addr = strtoull(s, &end, 16);
        if (end == s || *end != ' ') continue;
        s = end + 1;
        u64 size = 0;
        if (strlen(s) > 2 && s[1] != ' ')
        {
            size = strtoull(s, &end, 16);
            s = end + 1;
        }
        char type = *s;
        if (!strchr("tTwW", type) || s[1] != ' ') continue;
        syms.push_back({addr, size, s + 2});
    }
    pclose(p);
    return syms;
}

static bool Has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

// Component of one sampled function. cpu: 0 = ARM9, 1 = ARM7 (only used for shared code).
static std::string Bucket(const std::string& full, int cpu)
{
    // Classify on the qualified name, not on argument types.
    std::string n = full.substr(0, full.find('('));
    if (n.empty()) n = full;
    const char* arm = cpu ? "arm7" : "arm9";

    if (Has(full, "SoftRenderer3D")) return "gpu3d_raster";
    if (Has(full, "melonDS::GPU3D::")) return "gpu3d_geometry";
    if (Has(full, "SoftRenderer") || Has(full, "GPU2D") || Has(full, "melonDS::Color")) return "gpu2d";
    if (Has(full, "SPU") || Has(full, "blip_")) return "spu";
    bool mem = Has(n, "Read8") || Has(n, "Read16") || Has(n, "Read32") ||
               Has(n, "Write8") || Has(n, "Write16") || Has(n, "Write32") ||
               Has(n, "ReadVRAM") || Has(n, "WriteVRAM") || Has(n, "DataRead") || Has(n, "DataWrite") ||
               Has(n, "CodeRead");
    if (mem) return std::string("memory_access_") + arm;
    if (Has(n, "melonDS::ARMv5::")) return "arm9_interpreter";
    if (Has(n, "melonDS::ARMv4::")) return "arm7_interpreter";
    if (Has(full, "ARMInterpreter") || Has(n, "melonDS::ARM::")) return std::string(arm) + "_interpreter";
    if (Has(full, "melonDS::DMA") || Has(full, "melonDS::NDS::") || Has(full, "Timer")) return "dma_timers_scheduler";
    if (Has(full, "melonDS::GPU::")) return "gpu_other";
    return "other";
}

int CmdProfile(const Options& o)
{
    if (o.cfg.threaded3d) { fprintf(stderr, "refcore: profile samples one thread; drop --threaded-3d\n"); return 2; }
    Machine m;
    if (!Prepare(o, m)) return 1;
    for (u64 i = 0; i < o.warmup && !StopRequested; i++) m.RunFrame();

    SampleCap = 4u << 20;
    std::vector<u64> buf(SampleCap);
    Samples = buf.data();
    SampleCount = 0;
    CurCpu = &m.Nds().CurCPU;

    struct sigaction sa {};
    sa.sa_sigaction = OnSample;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGRTMIN, &sa, nullptr);

    int fd = PerfOpen(PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, o.samplePeriod, false);
    if (fd < 0) { fprintf(stderr, "refcore: perf_event_open failed: %s\n", strerror(errno)); return 1; }
    f_owner_ex owner {F_OWNER_TID, (pid_t)syscall(SYS_gettid)};
    fcntl(fd, F_SETFL, O_ASYNC);
    fcntl(fd, F_SETSIG, SIGRTMIN);
    fcntl(fd, F_SETOWN_EX, &owner);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    for (u64 i = 0; i < o.frames && !StopRequested; i++) m.RunFrame();
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    close(fd);
    if (StopRequested) return 1;

    std::vector<Sym> syms = LoadSymbols();
    if (syms.empty()) { fprintf(stderr, "refcore: could not read symbols with nm\n"); return 1; }
    u64 bias = 0;
    dl_iterate_phdr([](dl_phdr_info* i, size_t, void* p) { *(u64*)p = i->dlpi_addr; return 1; }, &bias);

    std::map<std::string, u64> buckets, symbols;
    for (size_t k = 0; k < SampleCount; k++)
    {
        u64 ip = Samples[k] & ~(1ULL << 63);
        int cpu = Samples[k] >> 63;
        u64 rel = ip - bias;
        auto it = std::upper_bound(syms.begin(), syms.end(), rel, [](u64 v, const Sym& s) { return v < s.addr; });
        if (it != syms.begin() && rel < (it - 1)->addr + std::max<u64>((it - 1)->size, 1))
        {
            const std::string& name = (it - 1)->name;
            buckets[Bucket(name, cpu)]++;
            symbols[name.substr(0, name.find('('))]++;
        }
        else
        {
            Dl_info info {};
            std::string lib = dladdr((void*)ip, &info) && info.dli_fname ? Basename(info.dli_fname) : "unknown";
            buckets["library:" + lib]++;
            symbols["library:" + lib]++;
        }
    }

    FILE* out = OpenOutput(o.out);
    if (!out) return 1;
    auto sorted = [](const std::map<std::string, u64>& mp)
    {
        std::vector<std::pair<std::string, u64>> v(mp.begin(), mp.end());
        std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
        return v;
    };
    double total = SampleCount ? SampleCount : 1;
    fprintf(out, "{\"mode\":\"profile\",\"state\":\"%s\",\"warmup_frames\":%" PRIu64 ",\"frames\":%" PRIu64
            ",\"samples\":%zu,\"cycles_per_sample\":%" PRIu64 ",\"buckets\":{",
            JsonEscape(Basename(o.cfg.state)).c_str(), o.warmup, o.frames, SampleCount, o.samplePeriod);
    bool first = true;
    for (auto& b : sorted(buckets))
    {
        fprintf(out, "%s\"%s\":%.2f", first ? "" : ",", JsonEscape(b.first).c_str(), 100.0 * b.second / total);
        first = false;
    }
    fputs("},\"top_symbols\":[", out);
    auto top = sorted(symbols);
    for (size_t i = 0; i < top.size() && i < 30; i++)
        fprintf(out, "%s{\"symbol\":\"%s\",\"percent\":%.2f}", i ? "," : "",
                JsonEscape(top[i].first).c_str(), 100.0 * top[i].second / total);
    fputs("]}\n", out);
    return (out != stdout ? fclose(out) : fflush(out)) ? 1 : 0;
}

}
