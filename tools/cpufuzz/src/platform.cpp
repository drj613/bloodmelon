// SPDX-License-Identifier: GPL-3.0-or-later
// Headless implementation of the core's Platform interface (from tools/refcore).
// Nothing is read from or written to the host; the log is only used to see
// which exceptions the interpreter raised.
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
#include "format.h"
#include "platform.h"

namespace cpufuzz
{
static std::uint32_t g_raised = 0;
void ClearRaised() { g_raised = 0; }
std::uint32_t Raised() { return g_raised; }
}

namespace melonDS
{
namespace Platform
{

void SignalStop(StopReason reason, void*)
{
    fprintf(stderr, "cpufuzz: the core asked to stop, reason %d\n", (int)reason);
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
    if (!strncmp(fmt, "undefined ", 10)) cpufuzz::g_raised |= cpufuzz::ExUndefined;
    else if (!strncmp(fmt, "ARM9: data abort", 16)) cpufuzz::g_raised |= cpufuzz::ExDataAbort;
    else if (!strncmp(fmt, "ARM9: prefetch abort", 20)) cpufuzz::g_raised |= cpufuzz::ExPrefetchAbort;
    if (level < LogLevel::Error) return;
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

u64 GetUSCount() { return 0; }
u64 GetMSCount() { return 0; }

void WriteNDSSave(const u8*, u32, u32, u32, void*) {}
void WriteGBASave(const u8*, u32, u32, u32, void*) {}
void WriteFirmware(const Firmware&, u32, u32, void*) {}
void WriteDateTime(int, int, int, int, int, int, void*) {}

void MP_Begin(void*) {}
void MP_End(void*) {}
int MP_SendPacket(u8*, int, u64, void*) { return 0; }
int MP_RecvPacket(u8*, u64*, void*) { return 0; }
int MP_SendCmd(u8*, int, u64, void*) { return 0; }
int MP_SendReply(u8*, int, u64, u16, void*) { return 0; }
int MP_SendAck(u8*, int, u64, void*) { return 0; }
int MP_RecvHostPacket(u8*, u64*, void*) { return 0; }
u16 MP_RecvReplies(u8*, u64, u16, void*) { return 0; }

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
