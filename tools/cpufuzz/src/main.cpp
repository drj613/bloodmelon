// SPDX-License-Identifier: GPL-3.0-or-later
// cpufuzz: write vector files, check them against the reference, and prove that
// the check notices wrong values.
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include "gen.h"

using namespace cpufuzz;

namespace
{
FILE* out_;  // our own output; the core's handlers also printf to fd 1

struct File
{
    Header header {};
    std::vector<Profile> profiles;
    std::vector<Vector> vectors;
};

[[noreturn]] void Die(const std::string& why)
{
    fprintf(stderr, "cpufuzz: %s\n", why.c_str());
    exit(2);
}

void Save(const char* path, const File& f)
{
    FILE* out = fopen(path, "wb");
    if (!out) Die(std::string(path) + ": " + strerror(errno));
    auto put = [&](const void* data, size_t bytes)
    {
        if (bytes && fwrite(data, 1, bytes, out) != bytes) Die(std::string(path) + ": write failed");
    };
    put(&f.header, sizeof(f.header));
    for (const std::string& name : HandlerNames())
    {
        char slot[kHandlerNameBytes] = {};
        if (name.size() >= sizeof(slot)) Die("handler name too long: " + name);
        memcpy(slot, name.data(), name.size());
        put(slot, sizeof(slot));
    }
    put(f.profiles.data(), f.profiles.size() * sizeof(Profile));
    put(f.vectors.data(), f.vectors.size() * sizeof(Vector));
    if (fclose(out)) Die(std::string(path) + ": write failed");
}

// Empty string if the bytes are a vector file this build can check.
std::string Parse(const std::vector<u8>& bytes, File& f)
{
    size_t at = 0;
    auto get = [&](void* data, size_t n)
    {
        if (n > bytes.size() - at) return false;
        if (n) memcpy(data, bytes.data() + at, n);
        at += n;
        return true;
    };
    Header& h = f.header;
    if (!get(&h, sizeof(h)) || memcmp(h.magic, kMagic, 8)) return "not a vector file";
    if (h.header_bytes != sizeof(Header) || h.handler_name_bytes != kHandlerNameBytes ||
        h.profile_bytes != sizeof(Profile) || h.vector_bytes != sizeof(Vector))
        return "record sizes differ from this build's format";
    if (h.handler_count != HandlerNames().size()) return "handler count differs from the core's";
    for (const std::string& name : HandlerNames())
    {
        char slot[kHandlerNameBytes];
        if (!get(slot, sizeof(slot)) || strncmp(slot, name.c_str(), sizeof(slot)))
            return "handler names differ from the core's";
    }
    u64 rest = static_cast<u64>(h.profile_count) * sizeof(Profile) + static_cast<u64>(h.vector_count) * sizeof(Vector);
    if (!h.profile_count || h.profile_count > 256 || rest != bytes.size() - at) return "file size does not match the header";
    f.profiles.resize(h.profile_count);
    f.vectors.resize(h.vector_count);
    get(f.profiles.data(), h.profile_count * sizeof(Profile));
    get(f.vectors.data(), h.vector_count * sizeof(Vector));
    return "";
}

std::vector<u8> Slurp(const char* path)
{
    FILE* in = fopen(path, "rb");
    if (!in) Die(std::string(path) + ": " + strerror(errno));
    std::vector<u8> bytes;
    u8 buffer[1 << 16];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), in)) > 0) bytes.insert(bytes.end(), buffer, buffer + n);
    if (ferror(in)) Die(std::string(path) + ": read failed");
    fclose(in);
    return bytes;
}

File Load(const char* path)
{
    File f;
    std::string why = Parse(Slurp(path), f);
    if (!why.empty()) Die(std::string(path) + ": " + why);
    return f;
}

void Prepare(Ref& ref, File& f)
{
    std::string err;
    if (!ref.Setup(f.profiles, false, err)) Die(err);
}

std::string HandlerName(u16 handler)
{
    if (handler == kNoHandler) return "(condition failed)";
    return handler < HandlerNames().size() ? HandlerNames()[handler] : "?";
}

std::string Differences(const Vector& want, const Vector& got)
{
    std::string text;
    auto cmp = [&](const char* name, u32 a, u32 b, int index = -1)
    {
        if (a == b || text.size() > 400) return;
        char line[96];
        if (index < 0) snprintf(line, sizeof(line), " %s file=%08x ref=%08x;", name, a, b);
        else snprintf(line, sizeof(line), " %s[%d] file=%08x ref=%08x;", name, index, a, b);
        text += line;
    };
#define F(x) cmp(#x, want.x, got.x)
#define A(x, n) for (u32 i = 0; i < n; i++) cmp(#x, want.x[i], got.x[i], static_cast<int>(i))
    F(cpu); F(thumb); F(profile); F(exception); F(handler); F(reserved0); F(opcode); F(address);
    F(cycles); F(halted); F(ignore_mask); F(ub_mask); F(n_pre_mem); F(n_post_mem);
    A(post.r, 16); F(post.cpsr); A(post.r_fiq, 8); A(post.r_svc, 3); A(post.r_abt, 3); A(post.r_irq, 3);
    A(post.r_und, 3); F(post.cur_instr); A(post.next_instr, 2); F(post.code_cycles); F(post.code_region);
    F(post.data_cycles); F(post.data_region); F(post.region_code_cycles);
    F(cp15.control); F(cp15.dtcm_setting); F(cp15.itcm_setting); F(cp15.code_cacheable); F(cp15.data_cacheable);
    F(cp15.data_cache_write); F(cp15.code_rw); F(cp15.data_rw); A(cp15.region, 8); F(cp15.itcm_size);
    F(cp15.dtcm_base); F(cp15.dtcm_mask); F(cp15.exception_base); F(cp15.trace_process_id);
    for (u32 i = 0; i < kPostMem; i++)
    {
        cmp("post_mem.where", want.post_mem[i].where, got.post_mem[i].where, static_cast<int>(i));
        cmp("post_mem.value", want.post_mem[i].value, got.post_mem[i].value, static_cast<int>(i));
    }
#undef F
#undef A
    if (text.empty() && memcmp(&want, &got, sizeof(Vector))) text = " inputs or reserved bytes differ";
    return text;
}

// Reruns one vector. Empty string if every byte is what the reference gives.
std::string CheckVector(Ref& ref, const File& f, const Vector& v)
{
    if ((v.cpu != 9 && v.cpu != 7) || v.thumb > 1 || v.profile >= f.profiles.size() || v.n_pre_mem > kPreMem)
        return " malformed";

    // The fetched words and fetch timing must be those of a jump to `address`.
    Vector filled = v;
    if (!ref.FillPipeline(filled)) return " no instruction can be fetched at this address";
    const State &a = v.pre, &b = filled.pre;
    if (a.r[15] != b.r[15] || a.cpsr != b.cpsr || a.next_instr[0] != b.next_instr[0] ||
        a.next_instr[1] != b.next_instr[1] || a.code_cycles != b.code_cycles || a.code_region != b.code_region ||
        a.region_code_cycles != b.region_code_cycles)
        return " pre pipeline is not what the address holds";
    u32 fetched = v.thumb ? a.next_instr[0] & 0xFFFF : a.next_instr[0];
    if (fetched != v.opcode) return " opcode is not the next fetched word";

    Vector got;
    if (!ref.Run(v, got)) return " the reference changes more words than a vector holds";
    u32 ignore_mask, ub_mask;
    if (!Marks(got, ignore_mask, ub_mask)) return " result is not defined";
    if (ignore_mask != v.ignore_mask) return " ignore_mask is wrong";
    got.ub_mask = ub_mask;
    return Differences(v, got);
}

// Runs the whole file, last vector first: any state the file does not record
// then differs from what it was when the vector was made.
size_t CheckAll(Ref& ref, const File& f, bool forward, size_t show)
{
    size_t failed = 0;
    for (size_t k = 0; k < f.vectors.size(); k++)
    {
        size_t i = forward ? k : f.vectors.size() - 1 - k;
        const Vector& v = f.vectors[i];
        std::string why = CheckVector(ref, f, v);
        if (why.empty()) continue;
        if (failed++ < show)
            fprintf(out_, "vector %zu (ARM%u %s %08x %s):%s\n", i, v.cpu, v.thumb ? "thumb" : "arm", v.opcode,
                    HandlerName(v.handler).c_str(), why.c_str());
    }
    return failed;
}

// ---- planted errors ----------------------------------------------------------

struct Plant
{
    const char* group;
    std::function<bool(const Vector&)> applies;
    std::function<void(Vector&)> break_it;
};

std::vector<Plant> Plants()
{
    auto any = [](const Vector&) { return true; };
    auto wrote = [](const Vector& v) { return v.n_post_mem > 0; };
    return {
        {"result register", any, [](Vector& v) { v.post.r[v.ignore_mask & 1 ? 1 : 0] ^= 1; }},
        {"next PC (post R15)", any, [](Vector& v) { v.post.r[15] += 4; }},
        {"flags (CPSR 31-27)", any, [](Vector& v) { v.post.cpsr ^= 0x20000000; }},
        {"mode (CPSR 4-0)", any, [](Vector& v) { v.post.cpsr ^= 0x02; }},
        {"Thumb bit (CPSR 5)", any, [](Vector& v) { v.post.cpsr ^= 0x20; }},
        {"banked register", any, [](Vector& v) { v.post.r_irq[0] ^= 0x100; }},
        {"SPSR", any, [](Vector& v) { v.post.r_svc[2] ^= 0x80000000; }},
        {"FIQ bank", any, [](Vector& v) { v.post.r_fiq[3] ^= 1; }},
        {"memory value", wrote, [](Vector& v) { v.post_mem[0].value ^= 0x00010000; }},
        {"memory address", wrote, [](Vector& v) { v.post_mem[0].where ^= 4; }},
        {"memory write missing", wrote,
         [](Vector& v) { v.n_post_mem--; v.post_mem[v.n_post_mem] = MemWord {}; }},
        {"memory write added", [](const Vector& v) { return v.n_post_mem < kPostMem; },
         [](Vector& v) { v.post_mem[v.n_post_mem] = {MainRam << 24 | 0x1234 * 4, 1}; v.n_post_mem++; }},
        {"pipeline after", any, [](Vector& v) { v.post.next_instr[1] ^= 1; }},
        {"cycle count", any, [](Vector& v) { v.cycles += 1; }},
        {"data access timing", any, [](Vector& v) { v.post.data_cycles += 1; }},
        {"code fetch timing", any, [](Vector& v) { v.post.code_cycles += 1; }},
        {"data region", any, [](Vector& v) { v.post.data_region ^= 0x01000000; }},
        {"halted", any, [](Vector& v) { v.halted ^= 1; }},
        {"exception raised", any, [](Vector& v) { v.exception ^= ExDataAbort; }},
        {"handler id", [](const Vector& v) { return v.handler != kNoHandler; }, [](Vector& v) { v.handler ^= 1; }},
        {"CP15 register after", any, [](Vector& v) { v.cp15.region[7] ^= 2; }},
        {"ignore mask", any, [](Vector& v) { v.ignore_mask ^= 1u << 5; }},
        {"compiler-dependence mark", any, [](Vector& v) { v.ub_mask ^= UbShift31; }},
        // A register the instruction overwrites without reading does not matter:
        // the vector stays true whatever it held. So only registers that survive.
        {"input register", [](const Vector& v) { return v.pre.r[2] == v.post.r[2]; },
         [](Vector& v) { v.pre.r[2] ^= 0x00400000; }},
        {"input memory word", any, [](Vector& v) { v.pre_mem[0].value ^= 0x00100000; }},
        {"input pipeline", any, [](Vector& v) { v.pre.next_instr[1] ^= 0x10; }},
        {"input opcode", any, [](Vector& v) { v.opcode ^= 0x1; }},
        {"input fetch timing", any, [](Vector& v) { v.pre.code_cycles += 1; }},
    };
}

int RunPlants(Ref& ref, const File& f)
{
    int bad = 0;
    fprintf(out_, "%-28s %9s %9s\n", "planted error", "planted", "detected");
    for (const Plant& plant : Plants())
    {
        // Every vector at a fixed stride, so all profiles and both CPUs are hit.
        size_t planted = 0, detected = 0, stride = std::max<size_t>(1, f.vectors.size() / 997);
        for (size_t i = 0; i < f.vectors.size(); i += stride)
        {
            Vector v = f.vectors[i];
            if (!plant.applies(v)) continue;
            plant.break_it(v);
            if (!memcmp(&v, &f.vectors[i], sizeof(v))) continue;
            planted++;
            if (!CheckVector(ref, f, v).empty()) detected++;
        }
        fprintf(out_, "%-28s %9zu %9zu\n", plant.group, planted, detected);
        if (!planted || detected != planted) bad++;
    }

    // Damage to the file around the vectors.
    File copy = f;
    copy.header.vector_count = static_cast<u32>(std::min<size_t>(copy.vectors.size(), 4));
    copy.vectors.resize(copy.header.vector_count);
    std::vector<u8> image;
    auto append = [&](const void* data, size_t n)
    {
        const u8* p = static_cast<const u8*>(data);
        image.insert(image.end(), p, p + n);
    };
    append(&copy.header, sizeof(copy.header));
    for (const std::string& name : HandlerNames())
    {
        char slot[kHandlerNameBytes] = {};
        memcpy(slot, name.data(), std::min(name.size(), sizeof(slot) - 1));
        append(slot, sizeof(slot));
    }
    size_t profiles_at = image.size();
    append(copy.profiles.data(), copy.profiles.size() * sizeof(Profile));
    append(copy.vectors.data(), copy.vectors.size() * sizeof(Vector));

    auto file_plant = [&](const char* what, std::vector<u8> damaged)
    {
        File g;
        std::string why = Parse(damaged, g), err;
        bool caught = !why.empty();
        if (!caught)
        {
            Ref other;  // only one Ref may track main RAM at a time
            caught = !other.Setup(g.profiles, false, err);
        }
        fprintf(out_, "%-28s %9d %9d\n", what, 1, caught ? 1 : 0);
        if (!caught) bad++;
    };
    File probe;
    if (!Parse(image, probe).empty()) Die("the intact image does not parse");
    auto damaged = image;
    damaged.pop_back();
    file_plant("file: truncated", damaged);
    damaged = image;
    damaged[0] ^= 1;
    file_plant("file: magic", damaged);
    damaged = image;
    damaged[sizeof(Header) + 1] ^= 1;
    file_plant("file: handler name", damaged);
    damaged = image;
    damaged[profiles_at + offsetof(Profile, cp15) + offsetof(Cp15, dtcm_base) + 1] ^= 0x40;
    file_plant("file: profile CP15", damaged);
    return bad;
}

// ---- commands ----------------------------------------------------------------

void Coverage(Ref& ref, const File& f)
{
    size_t failed_condition[2] = {}, total[2] = {};
    for (const Vector& v : f.vectors)
    {
        Vector got;
        ref.Run(v, got);
        total[v.cpu == 9 ? 0 : 1]++;
        if (got.handler == kNoHandler) failed_condition[v.cpu == 9 ? 0 : 1]++;
    }
    std::vector<size_t> order(HandlerNames().size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::sort(order.begin(), order.end(), [](size_t a, size_t b) { return HandlerNames()[a] < HandlerNames()[b]; });
    fprintf(out_, "%-24s %8s %8s\n", "handler", "ARM9", "ARM7");
    size_t missing[2] = {};
    for (size_t i : order)
    {
        u64 a = ref.Hits(9)[i], b = ref.Hits(7)[i];
        missing[0] += !a;
        missing[1] += !b;
        fprintf(out_, "%-24s %8llu %8llu\n", HandlerNames()[i].c_str(), (unsigned long long)a, (unsigned long long)b);
    }
    fprintf(out_, "%-24s %8zu %8zu\n", "(condition failed)", failed_condition[0], failed_condition[1]);
    fprintf(out_, "%-24s %8zu %8zu\n", "vectors", total[0], total[1]);
    fprintf(out_, "%-24s %8zu %8zu  of %zu\n", "handlers never run", missing[0], missing[1], order.size());
}

// Counts of what the vectors contain, beyond which handler ran.
void Summary(const File& f)
{
    const char* ub[] = {"shift count >= 32", "1<<31 on int", "signed 64-bit overflow", "TCM size shift overflow",
                        "unwritten load value"};
    const char* ex[] = {"undefined", "SWI", "data abort", "prefetch abort"};
    size_t ubs[5] = {}, exs[4] = {}, halted = 0, wrote = 0, thumb = 0, cpu7 = 0;
    std::vector<size_t> per_profile(f.profiles.size());
    for (const Vector& v : f.vectors)
    {
        for (int i = 0; i < 5; i++) ubs[i] += v.ub_mask >> i & 1;
        for (int i = 0; i < 4; i++) exs[i] += v.exception >> i & 1;
        halted += v.halted != 0;
        wrote += v.n_post_mem != 0;
        thumb += v.thumb;
        cpu7 += v.cpu == 7;
        per_profile[v.profile]++;
    }
    fprintf(out_, "vectors %zu: ARM7 %zu, Thumb %zu, wrote memory %zu, halted %zu\n", f.vectors.size(), cpu7, thumb,
            wrote, halted);
    for (size_t i = 0; i < f.profiles.size(); i++)
        fprintf(out_, "  profile %zu %-10.16s %zu\n", i, f.profiles[i].name, per_profile[i]);
    for (int i = 0; i < 4; i++) fprintf(out_, "  exception %-24s %zu\n", ex[i], exs[i]);
    for (int i = 0; i < 5; i++) fprintf(out_, "  depends on %-23s %zu\n", ub[i], ubs[i]);
}

// Sums a reader in another language can be compared with.
void Totals(const File& f)
{
    u64 arm7 = 0, thumb = 0, exceptions = 0, cycles = 0, pc_sum = 0, pre_words = 0, post_words = 0;
    for (const Vector& v : f.vectors)
    {
        arm7 += v.cpu == 7;
        thumb += v.thumb;
        exceptions += v.exception != 0;
        cycles += v.cycles;
        pc_sum += v.post.r[15];
        pre_words += v.n_pre_mem;
        post_words += v.n_post_mem;
    }
    fprintf(out_, "vectors=%zu arm7=%llu thumb=%llu exceptions=%llu cycles=%llu pc_sum=%llu pre_words=%llu post_words=%llu\n",
            f.vectors.size(), (unsigned long long)arm7, (unsigned long long)thumb, (unsigned long long)exceptions,
            (unsigned long long)cycles, (unsigned long long)pc_sum, (unsigned long long)pre_words,
            (unsigned long long)post_words);
}

void Show(const File& f, size_t i)
{
    if (i >= f.vectors.size()) Die("no such vector");
    const Vector& v = f.vectors[i];
    fprintf(out_, "vector %zu: ARM%u %s opcode %08x at %08x, profile %.16s, handler %s\n", i, v.cpu,
            v.thumb ? "thumb" : "arm", v.opcode, v.address, f.profiles[v.profile].name,
            HandlerName(v.handler).c_str());
    fprintf(out_, "cycles %u halted %u exception %x ignore %04x ub %x\n", v.cycles, v.halted, v.exception,
            v.ignore_mask, v.ub_mask);
    for (u32 r = 0; r < 16; r++) fprintf(out_, "  r%-2u %08x -> %08x\n", r, v.pre.r[r], v.post.r[r]);
    fprintf(out_, "  cpsr %08x -> %08x\n", v.pre.cpsr, v.post.cpsr);
    fprintf(out_, "  data_cycles %u -> %u, data_region %08x -> %08x\n", v.pre.data_cycles, v.post.data_cycles,
            v.pre.data_region, v.post.data_region);
    for (u32 m = 0; m < v.n_pre_mem && m < kPreMem; m++)
        fprintf(out_, "  before [%u:%06x] %08x\n", v.pre_mem[m].where >> 24, v.pre_mem[m].where & 0xFFFFFF,
                v.pre_mem[m].value);
    for (u32 m = 0; m < v.n_post_mem && m < kPostMem; m++)
        fprintf(out_, "  wrote  [%u:%06x] %08x\n", v.post_mem[m].where >> 24, v.post_mem[m].where & 0xFFFFFF,
                v.post_mem[m].value);
}

const char* const kUsage =
    "usage: cpufuzz gen FILE [--seed N] [--scale K]   write vectors (seed 1, scale 1)\n"
    "       cpufuzz check FILE [--forward]            rerun every vector on the reference\n"
    "       cpufuzz plant FILE                        plant errors and see them detected\n"
    "       cpufuzz coverage FILE                     dispatches per handler, counted in the core\n"
    "       cpufuzz summary FILE                      what the vectors contain\n"
    "       cpufuzz totals FILE                       sums to compare another reader with\n"
    "       cpufuzz show FILE INDEX\n"
    "       cpufuzz timings                           the reference's bus timing tables\n";

u64 Number(const char* text)
{
    char* end;
    errno = 0;
    u64 n = strtoull(text, &end, 0);
    if (errno || end == text || *end) Die(std::string("not a number: ") + text);
    return n;
}
}

int main(int argc, char** argv)
{
    // Keep our own handle on stdout and send the core's printf calls away.
    int saved = dup(1);
    int null = open("/dev/null", O_WRONLY);
    if (saved < 0 || null < 0 || dup2(null, 1) < 0 || !(out_ = fdopen(saved, "w"))) Die("cannot redirect stdout");
    close(null);

    if (argc == 2 && std::string(argv[1]) == "timings")
    {
        std::vector<Profile> profiles = BuiltinProfiles();
        Ref ref;
        std::string err;
        if (!ref.Setup(profiles, true, err)) Die(err);
        fputs(ref.BusTimings().c_str(), out_);
        return fflush(out_) ? 2 : 0;
    }
    if (argc < 3) { fputs(kUsage, stderr); return 2; }
    std::string command = argv[1];
    const char* path = argv[2];

    u64 seed = 1;
    u32 scale = 1;
    bool forward = false;
    size_t index = 0;
    for (int i = 3; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "--seed" && command == "gen" && i + 1 < argc) seed = Number(argv[++i]);
        else if (a == "--scale" && command == "gen" && i + 1 < argc)
        {
            u64 n = Number(argv[++i]);
            if (n < 1 || n > 64) Die("scale is 1 to 64");
            scale = static_cast<u32>(n);
        }
        else if (a == "--forward" && command == "check") forward = true;
        else if (command == "show" && i == 3) index = Number(argv[i]);
        else { fputs(kUsage, stderr); return 2; }
    }

    int status = 0;
    if (command == "gen")
    {
        File f;
        f.profiles = BuiltinProfiles();
        Ref ref;
        std::string err;
        if (!ref.Setup(f.profiles, true, err)) Die(err);
        if (!Generate(ref, f.profiles, seed, scale, f.vectors, err)) Die(err);
        memcpy(f.header.magic, kMagic, 8);
        f.header.header_bytes = sizeof(Header);
        f.header.handler_count = static_cast<u32>(HandlerNames().size());
        f.header.handler_name_bytes = kHandlerNameBytes;
        f.header.profile_count = static_cast<u32>(f.profiles.size());
        f.header.profile_bytes = sizeof(Profile);
        f.header.vector_count = static_cast<u32>(f.vectors.size());
        f.header.vector_bytes = sizeof(Vector);
        f.header.scale = scale;
        f.header.seed = seed;
        Save(path, f);
        fprintf(out_, "%zu vectors, seed %llu, scale %u\n", f.vectors.size(), (unsigned long long)seed, scale);
    }
    else
    {
        File f = Load(path);
        if (command == "summary") Summary(f);
        else if (command == "totals") Totals(f);
        else if (command == "show") Show(f, index);
        else if (command == "check" || command == "plant" || command == "coverage")
        {
            Ref ref;
            Prepare(ref, f);
            if (command == "check")
            {
                size_t failed = CheckAll(ref, f, forward, 20);
                fprintf(out_, "%zu vectors, %zu failed\n", f.vectors.size(), failed);
                status = failed || f.vectors.empty() ? 1 : 0;
            }
            else if (command == "plant")
            {
                if (CheckAll(ref, f, forward, 5)) Die("the file does not pass before planting");
                int bad = RunPlants(ref, f);
                fprintf(out_, "%d kinds of planted error not fully detected\n", bad);
                status = bad ? 1 : 0;
            }
            else Coverage(ref, f);
        }
        else { fputs(kUsage, stderr); return 2; }
    }
    if (fflush(out_)) status = 2;
    return status;
}
