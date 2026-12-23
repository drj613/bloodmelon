// SPDX-License-Identifier: GPL-3.0-or-later
// `mem`: where the process's memory goes.
#include "commands.h"

#include <cinttypes>
#include <cstring>
#include <map>

#include <link.h>
#include <malloc.h>
#include <sys/mman.h>
#include <unistd.h>

#include "DMA.h"
#include "GPU.h"
#include "GPU_Soft.h"
#include "GPU2D_Soft.h"
#include "GPU3D_Soft.h"
#include "NDS.h"
#include "NDSCart.h"
#include "SPU.h"
#include "procinfo.h"

using namespace melonDS;

namespace refcore
{

struct Item { const char* name; size_t bytes; };

static void PrintItems(FILE* out, const char* key, size_t total, const std::vector<Item>& items)
{
    size_t sum = 0;
    fprintf(out, "\"%s\":{\"total\":%zu", key, total);
    for (auto& i : items) { fprintf(out, ",\"%s\":%zu", i.name, i.bytes); sum += i.bytes; }
    if (total >= sum) fprintf(out, ",\"rest\":%zu", total - sum);
    fputc('}', out);
}

// Bytes of [p, p+n) that are in memory, counted in whole pages.
static size_t Resident(const void* p, size_t n)
{
    if (!p || !n) return 0;
    size_t page = sysconf(_SC_PAGESIZE);
    uintptr_t lo = (uintptr_t)p & ~(page - 1), hi = ((uintptr_t)p + n + page - 1) & ~(page - 1);
    std::vector<unsigned char> in((hi - lo) / page);
    if (mincore((void*)lo, hi - lo, in.data())) return 0;
    size_t count = 0;
    for (unsigned char v : in) count += v & 1;
    return count * page;
}

// Resident and proportional size per kind of mapping.
static void PrintMappings(FILE* out)
{
    char exe[4096] = {};
    if (readlink("/proc/self/exe", exe, sizeof(exe) - 1) <= 0) exe[0] = 0;
    std::map<std::string, std::pair<u64, u64>> kinds;
    FILE* f = fopen("/proc/self/smaps", "r");
    char line[4608];
    std::string kind = "anonymous";
    while (f && fgets(line, sizeof(line), f))
    {
        unsigned long long lo, hi, v;
        char perms[8];
        if (sscanf(line, "%llx-%llx %7s", &lo, &hi, perms) == 3)
        {
            line[strcspn(line, "\n")] = 0;
            const char* path = strchr(line, '/');
            const char* bracket = strchr(line, '[');
            std::string p = path ? path : "";
            if (p == exe) kind = strchr(perms, 'x') ? "harness_code" : "harness_data_and_bss";
            else if (p.find(".so") != std::string::npos) kind = strchr(perms, 'x') ? "library_code" : "library_data";
            else if (p.find("memfd:") != std::string::npos || p.find("/dev/shm/") != std::string::npos) kind = "shared_memory_emulated_ram";
            else if (path) kind = "other_files";
            else if (bracket && !strncmp(bracket, "[heap]", 6)) kind = "heap_brk";
            else if (bracket && !strncmp(bracket, "[stack", 6)) kind = "stack";
            else kind = "anonymous";
        }
        else if (sscanf(line, "Rss: %llu", &v) == 1) kinds[kind].first += v;
        else if (sscanf(line, "Pss: %llu", &v) == 1) kinds[kind].second += v;
    }
    if (f) fclose(f);
    fputs("\"mappings_kb\":{", out);
    bool first = true;
    for (auto& k : kinds)
    {
        fprintf(out, "%s\"%s\":{\"rss\":%" PRIu64 ",\"pss\":%" PRIu64 "}", first ? "" : ",",
                k.first.c_str(), k.second.first, k.second.second);
        first = false;
    }
    fputc('}', out);
}

int CmdMemory(const Options& o)
{
    Machine m;
    std::string err;
    if (!m.Setup(o.cfg, err)) { fprintf(stderr, "refcore: %s\n", err.c_str()); return 1; }
    for (u64 i = 0; i < o.frames && !StopRequested; i++) m.RunFrame();
    NDS& nds = m.Nds();

    FILE* out = OpenOutput(o.out);
    if (!out) return 1;
    MemoryUse use = ReadMemoryUse();
    struct mallinfo2 mi = mallinfo2();
    fprintf(out, "{\"mode\":\"mem\",\"frames\":%" PRIu64 ",\"rss_kb\":%" PRIu64 ",\"pss_kb\":%" PRIu64 ",\"peak_rss_kb\":%" PRIu64 ",",
            o.frames, use.rssKb, use.pssKb, use.peakRssKb);
    fprintf(out, "\"malloc_bytes\":{\"in_use_arena\":%zu,\"in_use_mmapped\":%zu},", mi.uordblks, mi.hblkhd);

    // sizeof of the console object and its members (bytes reserved, not necessarily resident).
    PrintItems(out, "nds_object", sizeof(NDS), {
        {"arm9_mem_timings", sizeof(nds.ARM9MemTimings)}, {"arm9_regions", sizeof(nds.ARM9Regions)},
        {"arm7_mem_timings", sizeof(nds.ARM7MemTimings)}, {"arm7_regions", sizeof(nds.ARM7Regions)},
        {"arm9_cpu", sizeof(nds.ARM9)}, {"arm7_cpu", sizeof(nds.ARM7)}, {"jit", sizeof(nds.JIT)},
        {"gpu", sizeof(nds.GPU)}, {"spu", sizeof(nds.SPU)}, {"spi", sizeof(nds.SPI)}, {"rtc", sizeof(nds.RTC)},
        {"wifi", sizeof(nds.Wifi)}, {"mic", sizeof(nds.Mic)}, {"nds_cart_slot", sizeof(nds.NDSCartSlot)},
        {"gba_cart_slot", sizeof(nds.GBACartSlot)}, {"ar_engine", sizeof(nds.AREngine)},
        {"timers", sizeof(nds.Timers)}, {"sched_list", sizeof(nds.SchedList)},
        {"bios_images", ARM9BIOSSize + ARM7BIOSSize}});
    const auto* cart = nds.GetNDSCart();
    fprintf(out, ",\"resident_bytes\":{\"nds_object\":%zu,\"jit\":%zu,\"gpu\":%zu,\"arm9_cpu\":%zu,"
            "\"main_ram\":%zu,\"rom_image\":%zu}",
            Resident(&nds, sizeof(NDS)), Resident(&nds.JIT, sizeof(nds.JIT)), Resident(&nds.GPU, sizeof(nds.GPU)),
            Resident(&nds.ARM9, sizeof(nds.ARM9)), Resident(nds.MainRAM, nds.MainRAMMaxSize),
            cart ? Resident(cart->GetROM(), cart->GetROMLength()) : 0);
    fputc(',', out);
    PrintItems(out, "gpu_object", sizeof(GPU), {
        {"vram_banks", sizeof(nds.GPU.VRAM_A) * 4 + sizeof(nds.GPU.VRAM_E) + sizeof(nds.GPU.VRAM_F) +
                       sizeof(nds.GPU.VRAM_G) + sizeof(nds.GPU.VRAM_H) + sizeof(nds.GPU.VRAM_I)},
        {"palette_and_oam", sizeof(nds.GPU.Palette) + sizeof(nds.GPU.OAM)},
        {"gpu3d", sizeof(nds.GPU.GPU3D)}, {"gpu2d_both", sizeof(nds.GPU.GPU2D_A) * 2}});
    fputc(',', out);
    PrintItems(out, "cpu9_object", sizeof(nds.ARM9), {
        {"itcm", sizeof(nds.ARM9.ITCM)}, {"icache_data_tags", sizeof(nds.ARM9.ICache) + sizeof(nds.ARM9.ICacheTags)}});

    // Emulated memories allocated outside the console object.
    fprintf(out, ",\"emulated_ram_bytes\":{\"main_ram_allocated\":%u,\"main_ram_used\":%u,\"shared_wram\":%u,\"arm7_wram\":%u,\"dtcm\":%u}",
            nds.MainRAMMaxSize, nds.MainRAMMask + 1, nds.SharedWRAMSize, nds.ARM7WRAMSize, DTCMPhysicalSize);
    fprintf(out, ",\"renderer_objects_bytes\":{\"soft_renderer\":%zu,\"soft_renderer_2d\":%zu,\"soft_renderer_3d\":%zu,\"framebuffers\":%d}",
            sizeof(SoftRenderer), sizeof(SoftRenderer2D), sizeof(SoftRenderer3D), 2 * 2 * 256 * 192 * 4);
    fprintf(out, ",\"cart_bytes\":{\"rom_image\":%u,\"save\":%u},",
            nds.GetNDSCart() ? nds.GetNDSCart()->GetROMLength() : 0, nds.GetNDSSaveLength());
    PrintMappings(out);
    fputs("}\n", out);
    return (out != stdout ? fclose(out) : fflush(out)) ? 1 : 0;
}

}
