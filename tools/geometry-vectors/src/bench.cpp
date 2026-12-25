// SPDX-License-Identifier: GPL-3.0-or-later
#include "bench.h"

#include <memory>

#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "vectors.h"

using melonDS::GPU3D;

namespace g3dvec
{
namespace
{
// The FIFO read and FinishWork are private. See constructed.cpp.
template <typename Tag, typename Tag::type Member> struct Expose
{
    friend typename Tag::type Get(Tag) { return Member; }
};
using Entry = decltype(std::declval<GPU3D&>().CmdPIPE.Read());
struct FifoReadTag
{
    using type = Entry (GPU3D::*)() noexcept;
    friend type Get(FifoReadTag);
};
struct FinishTag
{
    using type = void (GPU3D::*)(s32) noexcept;
    friend type Get(FinishTag);
};
template struct Expose<FifoReadTag, &GPU3D::CmdFIFORead>;
template struct Expose<FinishTag, &GPU3D::FinishWork>;

struct Op
{
    u32 kind, a, b;
};

// The records of one file without their expected values. A snapshot keeps the place
// of its state.
std::vector<Op> Operations(const std::vector<u32>& words)
{
    std::vector<Op> ops;
    size_t at = 2; // magic
    while (at < words.size())
    {
        const u32 kind = words[at++];
        Op op{kind, 0, 0};
        switch (kind)
        {
        case kPowerOn:
            continue;
        case kSnapshot:
            op.a = at + 1;
            at += 1 + words[at];
            break;
        case kCommand:
            op.a = words[at];
            op.b = words[at + 1];
            at += 2 + kExpectedWords;
            break;
        case kPoke:
            op.a = words[at];
            op.b = words[at + 1];
            at += 2;
            break;
        case kFinishWork:
            op.a = words[at];
            at += 1 + kExpectedWords;
            break;
        case kVBlank:
        {
            op.a = words[at];
            at += 1 + kExpectedWords;
            const u32 render = words[at++];
            at += render;
            const u32 vertices = words[at++];
            at += vertices * kVertexWords;
            const u32 polygons = words[at++];
            at += polygons * kPolygonWords + 1;
            break;
        }
        case kClipRead:
            at += kExpectedWords;
            break;
        case kReset:
            at += kExpectedWords + 1;
            break;
        }
        ops.push_back(op);
    }
    return ops;
}

// With `run` false the commands only pass through the FIFO, which is the part of this
// loop that core/geometry does not have.
void Replay(GPU3D& gpu, const std::vector<Op>& ops, bool run)
{
    for (const Op& op : ops)
    {
        switch (op.kind)
        {
        case kCommand:
        {
            Entry entry{};
            entry.Command = op.a;
            entry.Param = op.b;
            gpu.CmdPIPE.Write(entry);
            if (run) gpu.ExecuteCommand();
            else (gpu.*Get(FifoReadTag{}))();
            break;
        }
        case kPoke:
            WriteField(gpu, static_cast<Field>(op.a), op.b);
            break;
        case kFinishWork:
            if (run) (gpu.*Get(FinishTag{}))(op.a);
            break;
        case kVBlank:
            if (!run) break;
            gpu.RenderingEnabled = op.a;
            gpu.VBlank();
            break;
        case kClipRead:
            if (run) gpu.Read32(0x04000640);
            break;
        case kReset:
            if (!run) break;
            gpu.Reset();
            gpu.SetEnabled(true, true);
            break;
        case kSnapshot:
            break;
        }
    }
}

int Counter(u64 event, int group)
{
    perf_event_attr attr{};
    attr.size = sizeof attr;
    attr.type = PERF_TYPE_HARDWARE;
    attr.config = event;
    attr.disabled = group < 0;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    attr.read_format = PERF_FORMAT_GROUP;
    return syscall(SYS_perf_event_open, &attr, 0, -1, group, 0);
}
}

int Bench(const std::vector<std::string>& files, int repeat)
{
    int leaders[2], followers[2];
    for (int i = 0; i < 2; i++)
    {
        leaders[i] = Counter(PERF_COUNT_HW_INSTRUCTIONS, -1);
        followers[i] = leaders[i] < 0 ? -1 : Counter(PERF_COUNT_HW_CPU_CYCLES, leaders[i]);
        if (followers[i] < 0)
        {
            std::perror("perf_event_open");
            return 1;
        }
    }
    auto console = std::make_unique<melonDS::NDS>();
    GPU3D& gpu = console->GPU.GPU3D;
    u64 commands = 0, vblanks = 0;
    std::vector<u32> words;
    for (const std::string& file : files)
    {
        if (!ReadWords(file, words)) return 1;
        const std::vector<Op> ops = Operations(words);
        if (ops.empty() || ops[0].kind != kSnapshot) return 1;
        for (const Op& op : ops)
        {
            commands += op.kind == kCommand ? repeat : 0;
            vblanks += op.kind == kVBlank ? repeat : 0;
        }
        for (int round = 0; round < repeat; round++)
        {
            for (int run = 0; run < 2; run++)
            {
                gpu.Reset();
                LoadState(gpu, &words[ops[0].a]);
                ioctl(leaders[run], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
                Replay(gpu, ops, run);
                ioctl(leaders[run], PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
            }
        }
    }
    u64 values[2][3]{};
    for (int i = 0; i < 2; i++)
        if (read(leaders[i], values[i], sizeof values[i]) != sizeof values[i]) return 1;
    if (!commands) return 1;
    std::printf("commands %llu vblanks %llu instructions %llu cycles %llu\n",
                static_cast<unsigned long long>(commands),
                static_cast<unsigned long long>(vblanks),
                static_cast<unsigned long long>(values[1][1] - values[0][1]),
                static_cast<unsigned long long>(values[1][2] - values[0][2]));
    return 0;
}
}
