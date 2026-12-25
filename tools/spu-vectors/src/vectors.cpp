// SPDX-License-Identifier: GPL-3.0-or-later
#include "vectors.h"

#include <cstdlib>
#include <cstring>

#include "NDS.h"
#include "Savestate.h"

using namespace melonDS;
using refcore::StreamRec;
using namespace refcore_hooks;

// The patched core calls these; refcore's tracer defines them, and nothing here
// sets them.
namespace refcore_hooks
{
void (*Insn)(ARM*) = nullptr;
void (*Event)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
void (*Audio)(int16_t, int16_t) = nullptr;
void (*Turn)(uint32_t, bool) = nullptr;
}

namespace spuvec
{

// Savestate header and section header.
constexpr u32 kBodyStart = 32;

std::vector<u8> SoundState(NDS& nds)
{
    std::vector<u8> buffer(1 << 16);
    Savestate state(buffer.data(), buffer.size(), true);
    nds.SPU.DoSavestate(&state);
    state.Finish();
    return std::vector<u8>(buffer.begin() + kBodyStart, buffer.begin() + state.Length());
}

void LoadSoundState(NDS& nds, const std::vector<u8>& body)
{
    std::vector<u8> buffer(1 << 16);
    Savestate save(buffer.data(), buffer.size(), true);
    nds.SPU.DoSavestate(&save);
    save.Finish();
    const u32 length = save.Length();
    if (length != body.size() + kBodyStart)
    {
        fprintf(stderr, "spuvec: the sound section holds %zu bytes, not %u\n", body.size(), length - kBodyStart);
        exit(1);
    }
    memcpy(&buffer[kBodyStart], body.data(), body.size());
    Savestate load(buffer.data(), length, false);
    nds.SPU.DoSavestate(&load);
}

bool Writer::Open(const std::string& path)
{
    File = fopen(path.c_str(), "wb");
    if (!File) return false;
    Failed = fwrite("SPUVEC01", 8, 1, File) != 1;
    return !Failed;
}

void Writer::Chunk(const char* tag, const void* data, size_t length)
{
    u32 len = length;
    Failed |= fwrite(tag, 4, 1, File) != 1 || fwrite(&len, 4, 1, File) != 1;
    if (len) Failed |= fwrite(data, len, 1, File) != 1;
}

void Writer::State(NDS& nds)
{
    std::vector<u8> state = SoundState(nds);
    Chunk("STAT", state.data(), state.size());
}

void Writer::Records(std::vector<StreamRec>& records)
{
    Chunk("RECS", records.data(), records.size() * sizeof(StreamRec));
    records.clear();
}

bool Writer::Close()
{
    Failed |= fclose(File) != 0;
    return !Failed;
}

namespace
{
struct
{
    refcore::StreamNDS* nds = nullptr;
    Recorder* recorder = nullptr;
    // A record is complete once the outermost call around it has closed.
    std::vector<StreamRec> pending;
    std::vector<size_t> open;
} R;

bool OnEnter(Kind kind, Tag to, u32 a, u32 b, u32 c, u32 d)
{
    StreamRec rec = R.nds->Stack.Record(*R.nds, kind, to, a, b, c, d);
    R.nds->Stack.open.push_back(to);
    R.open.push_back(R.pending.size());
    R.pending.push_back(rec);
    return false;
}

void OnLeave()
{
    R.nds->Stack.open.pop_back();
    R.open.pop_back();
    if (!R.open.empty()) return;
    for (const StreamRec& r : R.pending)
        if (r.from == Tag_SPU || r.to == Tag_SPU) R.recorder->kept.push_back(r);
    R.pending.clear();
}

void OnResult(u32 value) { R.pending[R.open.back()].d = value; }
}

void Recorder::Attach(refcore::StreamNDS& nds)
{
    R.nds = &nds;
    R.recorder = this;
    R.pending.clear();
    R.open.clear();
    Enter = OnEnter;
    Leave = OnLeave;
    Result = OnResult;
}

void Recorder::Detach()
{
    Enter = nullptr;
    Leave = nullptr;
    Result = nullptr;
}

void Recorder::EndFrame(u64 frame)
{
    StreamRec r {};
    r.kind = Kind_Frame;
    r.from = r.to = Tag_Host;
    r.a = frame;
    kept.push_back(r);
}

}
