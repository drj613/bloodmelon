// SPDX-License-Identifier: GPL-3.0-or-later
// Headless implementation of the core's Platform interface.
// No host clock, no host configuration files, no network, silent microphone.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#include <semaphore.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Platform.h"
#include "SPI_Firmware.h"
#include "console.h"
#include "link.h"

namespace lk
{
bool VerboseLog = false;
bool StopRequested = false;
}

namespace melonDS
{
namespace Platform
{

static constexpr u64 kSysClockHz = 33513982;

void SignalStop(StopReason reason, void*)
{
    fprintf(stderr, "linkcore: core requested stop, reason %d\n", (int)reason);
    lk::StopRequested = true;
}

struct FileHandle { FILE* f; };

std::string GetLocalFilePath(const std::string& filename) { return filename; }

FileHandle* OpenFile(const std::string& path, FileMode mode)
{
    const char* m;
    bool exists = access(path.c_str(), F_OK) == 0;
    if (!(mode & FileMode::Write)) m = "rb";
    else if (mode & FileMode::Append) m = "a+b";
    else if (mode & FileMode::Preserve)
    {
        if (!exists && (mode & FileMode::NoCreate)) return nullptr;
        m = exists ? "r+b" : "w+b";
    }
    else
    {
        if (!exists && (mode & FileMode::NoCreate)) return nullptr;
        m = (mode & FileMode::Read) ? "w+b" : "wb";
    }
    FILE* f = fopen(path.c_str(), m);
    return f ? new FileHandle{f} : nullptr;
}

// The host's melonDS configuration directory is deliberately never read.
FileHandle* OpenLocalFile(const std::string&, FileMode) { return nullptr; }
bool FileExists(const std::string& name) { return access(name.c_str(), F_OK) == 0; }
bool LocalFileExists(const std::string&) { return false; }
bool CheckFileWritable(const std::string&) { return false; }
bool CheckLocalFileWritable(const std::string&) { return false; }

bool CloseFile(FileHandle* file)
{
    if (!file) return false;
    bool ok = fclose(file->f) == 0;
    delete file;
    return ok;
}

bool IsEndOfFile(FileHandle* file) { return feof(file->f) != 0; }
bool FileReadLine(char* str, int count, FileHandle* file) { return fgets(str, count, file->f) != nullptr; }
u64 FilePosition(FileHandle* file) { return ftell(file->f); }

bool FileSeek(FileHandle* file, s64 offset, FileSeekOrigin origin)
{
    int whence = origin == FileSeekOrigin::Start ? SEEK_SET
               : origin == FileSeekOrigin::Current ? SEEK_CUR : SEEK_END;
    return fseek(file->f, offset, whence) == 0;
}

void FileRewind(FileHandle* file) { rewind(file->f); }
u64 FileRead(void* data, u64 size, u64 count, FileHandle* file) { return fread(data, size, count, file->f); }
bool FileFlush(FileHandle* file) { return fflush(file->f) == 0; }
u64 FileWrite(const void* data, u64 size, u64 count, FileHandle* file) { return fwrite(data, size, count, file->f); }

u64 FileWriteFormatted(FileHandle* file, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(file->f, fmt, ap);
    va_end(ap);
    return n < 0 ? 0 : n;
}

u64 FileLength(FileHandle* file)
{
    struct stat st;
    fflush(file->f);
    return fstat(fileno(file->f), &st) == 0 ? st.st_size : 0;
}

void Log(LogLevel level, const char* fmt, ...)
{
    if (!lk::VerboseLog && level < LogLevel::Error) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

struct Thread { std::thread t; };

Thread* Thread_Create(std::function<void()> func) { return new Thread{std::thread(func)}; }
void Thread_Wait(Thread* thread) { if (thread->t.joinable()) thread->t.join(); }
void Thread_Free(Thread* thread)
{
    if (thread->t.joinable()) thread->t.detach();
    delete thread;
}

struct Semaphore { sem_t s; };

Semaphore* Semaphore_Create()
{
    auto* s = new Semaphore;
    sem_init(&s->s, 0, 0);
    return s;
}
void Semaphore_Free(Semaphore* sema) { sem_destroy(&sema->s); delete sema; }
void Semaphore_Reset(Semaphore* sema) { while (sem_trywait(&sema->s) == 0) {} }
void Semaphore_Wait(Semaphore* sema) { while (sem_wait(&sema->s) != 0) {} }

bool Semaphore_TryWait(Semaphore* sema, int timeout_ms)
{
    if (!timeout_ms) return sem_trywait(&sema->s) == 0;
    timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += timeout_ms / 1000;
    t.tv_nsec += (timeout_ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    return sem_timedwait(&sema->s, &t) == 0;
}

void Semaphore_Post(Semaphore* sema, int count) { for (int i = 0; i < count; i++) sem_post(&sema->s); }

struct Mutex { std::mutex m; };

Mutex* Mutex_Create() { return new Mutex; }
void Mutex_Free(Mutex* mutex) { delete mutex; }
void Mutex_Lock(Mutex* mutex) { mutex->m.lock(); }
void Mutex_Unlock(Mutex* mutex) { mutex->m.unlock(); }
bool Mutex_TryLock(Mutex* mutex) { return mutex->m.try_lock(); }

void Sleep(u64) {}

// Time is emulated time, so anything that asks for it behaves the same every run.
u64 GetUSCount()
{
    u64 t = lk::ThreadClock();
    return t / kSysClockHz * 1000000 + t % kSysClockHz * 1000000 / kSysClockHz;
}
u64 GetMSCount() { return GetUSCount() / 1000; }

// Nothing is written to disk. The save lives in the cart's memory and in states.
void WriteNDSSave(const u8*, u32, u32, u32, void* ud) { if (ud) static_cast<lk::Console*>(ud)->CartSaveWritten = true; }
void WriteGBASave(const u8*, u32, u32, u32, void*) {}
void WriteFirmware(const Firmware&, u32, u32, void*) {}
void WriteDateTime(int, int, int, int, int, int, void*) {}

static int Id(void* ud) { return static_cast<lk::Console*>(ud)->Id; }

void MP_Begin(void* ud) { lk::TheLink().Begin(Id(ud)); }
void MP_End(void* ud) { lk::TheLink().End(Id(ud)); }
int MP_SendPacket(u8* d, int len, u64 ts, void* ud) { return lk::TheLink().Send(Id(ud), lk::Call::SendPacket, d, len, ts, 0); }
int MP_SendCmd(u8* d, int len, u64 ts, void* ud) { return lk::TheLink().Send(Id(ud), lk::Call::SendCmd, d, len, ts, 0); }
int MP_SendReply(u8* d, int len, u64 ts, u16 aid, void* ud) { return lk::TheLink().Send(Id(ud), lk::Call::SendReply, d, len, ts, aid); }
int MP_SendAck(u8* d, int len, u64 ts, void* ud) { return lk::TheLink().Send(Id(ud), lk::Call::SendAck, d, len, ts, 0); }
int MP_RecvPacket(u8* d, u64* ts, void* ud) { return lk::TheLink().RecvPacket(Id(ud), d, ts); }
int MP_RecvHostPacket(u8* d, u64* ts, void* ud) { return lk::TheLink().RecvHostPacket(Id(ud), d, ts); }
u16 MP_RecvReplies(u8* d, u64 ts, u16 mask, void* ud) { return lk::TheLink().RecvReplies(Id(ud), d, ts, mask); }

int Net_SendPacket(u8*, int, void*) { return 0; }
int Net_RecvPacket(u8*, void*) { return 0; }

void Camera_Start(int, void*) {}
void Camera_Stop(int, void*) {}
void Camera_CaptureFrame(int, u32* frame, int width, int height, bool, void*)
{
    memset(frame, 0, (size_t)width * height * 4);
}

void Mic_Start(void*) {}
void Mic_Stop(void*) {}
int Mic_ReadInput(s16* data, int maxlength, void*)
{
    memset(data, 0, maxlength * sizeof(s16));
    return maxlength;
}

AACDecoder* AAC_Init() { return nullptr; }
void AAC_DeInit(AACDecoder*) {}
bool AAC_Configure(AACDecoder*, int, int) { return false; }
bool AAC_DecodeFrame(AACDecoder*, const void*, int, void*, int) { return false; }

bool Addon_KeyDown(KeyType, void*) { return false; }
void Addon_RumbleStart(u32, void*) {}
void Addon_RumbleStop(void*) {}
float Addon_MotionQuery(MotionQueryType, void*) { return 0.f; }

DynamicLibrary* DynamicLibrary_Load(const char*) { return nullptr; }
void DynamicLibrary_Unload(DynamicLibrary*) {}
void* DynamicLibrary_LoadFunction(DynamicLibrary*, const char*) { return nullptr; }

}
}
