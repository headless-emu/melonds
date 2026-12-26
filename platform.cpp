// Offline host for the melonDS core. Only the controller handles host files.
#include "Platform.h"
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <thread>

namespace melonDS::Platform {
using namespace std::chrono;

void Log(LogLevel level, const char* fmt, ...) {
    if (level < Warn) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
}

void SignalStop(StopReason reason, void*) {
    if (reason != External) std::fprintf(stderr, "Core stopped (%d)\n", int(reason));
}

struct Thread { std::thread worker; };
Thread* Thread_Create(std::function<void()> f) { return new Thread{std::thread(std::move(f))}; }
void Thread_Wait(Thread* t) { if (t->worker.joinable()) t->worker.join(); }
void Thread_Free(Thread* t) { if (t) Thread_Wait(t); delete t; }

struct Mutex { std::mutex m; };
Mutex* Mutex_Create() { return new Mutex; }
void Mutex_Free(Mutex* p) { delete p; }
void Mutex_Lock(Mutex* p) { p->m.lock(); }
void Mutex_Unlock(Mutex* p) { p->m.unlock(); }
bool Mutex_TryLock(Mutex* p) { return p->m.try_lock(); }

struct Semaphore {
    std::mutex mutex;
    std::condition_variable cv;
    int available = 0;
};
Semaphore* Semaphore_Create() { return new Semaphore; }
void Semaphore_Free(Semaphore* s) { delete s; }
void Semaphore_Reset(Semaphore* s) {
    std::lock_guard lock(s->mutex);
    s->available = 0;
}
void Semaphore_Wait(Semaphore* s) {
    std::unique_lock lock(s->mutex);
    s->cv.wait(lock, [&]{ return s->available > 0; });
    --s->available;
}
bool Semaphore_TryWait(Semaphore* s, int ms) {
    std::unique_lock lock(s->mutex);
    if (!s->cv.wait_for(lock, milliseconds(ms), [&]{ return s->available > 0; })) return false;
    --s->available;
    return true;
}
void Semaphore_Post(Semaphore* s, int count) {
    std::lock_guard lock(s->mutex);
    s->available += count;
    s->cv.notify_all();
}

void Sleep(u64 us) { std::this_thread::sleep_for(microseconds(us)); }
u64 GetUSCount() { return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count(); }
u64 GetMSCount() { return GetUSCount() / 1000; }

// No SD, NAND or automatic profile access. No FileHandle can be opened.
std::string GetLocalFilePath(const std::string& path) { return path; }
FileHandle* OpenFile(const std::string&, FileMode) { return nullptr; }
FileHandle* OpenLocalFile(const std::string&, FileMode) { return nullptr; }
bool FileExists(const std::string&) { return false; }
bool LocalFileExists(const std::string&) { return false; }
bool CheckFileWritable(const std::string&) { return false; }
bool CheckLocalFileWritable(const std::string&) { return false; }
bool CloseFile(FileHandle*) { return false; }
bool IsEndOfFile(FileHandle*) { return true; }
bool FileReadLine(char*, int, FileHandle*) { return false; }
u64 FilePosition(FileHandle*) { return 0; }
bool FileSeek(FileHandle*, s64, FileSeekOrigin) { return false; }
void FileRewind(FileHandle*) {}
u64 FileRead(void*, u64, u64, FileHandle*) { return 0; }
bool FileFlush(FileHandle*) { return false; }
u64 FileWrite(const void*, u64, u64, FileHandle*) { return 0; }
u64 FileWriteFormatted(FileHandle*, const char*, ...) { return 0; }
u64 FileLength(FileHandle*) { return 0; }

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
void Camera_CaptureFrame(int, u32*, int, int, bool, void*) {}
void Mic_Start(void*) {}
void Mic_Stop(void*) {}
int Mic_ReadInput(s16*, int, void*) { return 0; }
AACDecoder* AAC_Init() { return nullptr; }
void AAC_DeInit(AACDecoder*) {}
bool AAC_Configure(AACDecoder*, int, int) { return false; }
bool AAC_DecodeFrame(AACDecoder*, const void*, int, void*, int) { return false; }
bool Addon_KeyDown(KeyType, void*) { return false; }
void Addon_RumbleStart(u32, void*) {}
void Addon_RumbleStop(void*) {}
float Addon_MotionQuery(MotionQueryType, void*) { return 0; }
DynamicLibrary* DynamicLibrary_Load(const char*) { return nullptr; }
void DynamicLibrary_Unload(DynamicLibrary*) {}
void* DynamicLibrary_LoadFunction(DynamicLibrary*, const char*) { return nullptr; }
} // namespace melonDS::Platform
