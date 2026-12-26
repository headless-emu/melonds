#include "saves.h"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace fs = std::filesystem;
using namespace melonDS;
using std::runtime_error;

namespace {
using Bytes = std::vector<u8>;

Bytes readFile(const fs::path& path, u32 limit) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > limit) throw runtime_error("missing or invalid save file");
    Bytes data(static_cast<size_t>(length));
    if (!file.seekg(0).read(reinterpret_cast<char*>(data.data()), length))
        throw runtime_error("cannot read save file");
    return data;
}

// The exclusive profile lock covers both the temporary file and its destination.
void replaceFile(const fs::path& path, const void* data, u32 length,
                 const void* header = nullptr, u32 headerSize = 0) {
    auto tmp = path;
    tmp += ".tmp";
    std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
    if (headerSize) file.write(static_cast<const char*>(header), headerSize);
    file.write(static_cast<const char*>(data), length);
    file.close();
    if (!file || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        throw runtime_error("cannot replace save file");
    }
}

u32 word(const u8* p) {
    u32 n;
    std::memcpy(&n, p, 4);
    return n;
}

void validateState(const u8* data, u32 len) {
    if (len < 32 || std::memcmp(data, "MELN", 4) || word(data + 8) != len)
        throw runtime_error("invalid state header");
    // The core's section scanner assumes every record has a nonzero length.
    for (u32 pos = 16; pos < len;) {
        if (len - pos < 16) throw runtime_error("truncated state section");
        u32 size = word(data + pos + 4);
        if (size < 16 || size > len - pos) throw runtime_error("invalid state section");
        pos += size;
    }
}
}

Saves::~Saves() {
    if (lock && lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
}

void Saves::open(const fs::path& root, const u8* data, u32 size) {
    romCRC = CRC32(data, size);
    romSize = size;
    std::ostringstream name;
    name << std::hex << std::setfill('0') << std::setw(8) << romCRC << '-' << size;
    directory = fs::absolute(root) / name.str();
    fs::create_directories(directory);
    lock = CreateFileW((directory / "session.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) throw runtime_error("save profile in use or unwritable");
}

void Saves::restoreCartridge(NDS& ds) {
    auto path = directory / "cartridge.sav";
    if (!fs::exists(path)) return;
    const u32 len = ds.GetNDSSaveLength();
    auto data = readFile(path, len);
    if (data.size() != len) throw runtime_error("incorrect cartridge save size");
    ds.SetNDSSave(data.data(), len);
    dirty = false;
}

void Saves::flush(NDS& ds) {
    if (!dirty) return;
    if (ds.GetNDSSaveLength() && ds.GetNDSSave())
        replaceFile(directory / "cartridge.sav", ds.GetNDSSave(), ds.GetNDSSaveLength());
    dirty = false;
}

void Saves::slot(NDS& ds, unsigned index, bool save) {
    const auto path = directory / ("slot" + std::to_string(index) + ".state");
    constexpr u32 magic = 0x3149414d; // MAI1
    if (save) {
        Savestate state;
        if (state.Error || !ds.DoSavestate(&state) || state.Error)
            throw runtime_error("cannot save state");
        const u32 header[] = {magic, romCRC, romSize,
                              CRC32(static_cast<const u8*>(state.Buffer()), state.Length())};
        replaceFile(path, state.Buffer(), state.Length(), header, sizeof(header));
        return;
    }

    flush(ds);
    if (!fs::exists(path)) throw runtime_error("empty slot");
    auto file = readFile(path, 128 * 1024 * 1024);
    if (file.size() < 32 || word(file.data()) != magic || word(file.data()+4) != romCRC ||
        word(file.data()+8) != romSize)
        throw runtime_error("wrong ROM or state format");
    auto* payload = file.data() + 16;
    const u32 length = u32(file.size() - 16);
    if (CRC32(payload, length) != word(file.data()+12)) throw runtime_error("state checksum mismatch");
    validateState(payload, length);
    Savestate state(payload, length, false);
    if (state.Error) throw runtime_error("incompatible state version");
    Savestate backup;
    if (backup.Error || !ds.DoSavestate(&backup) || backup.Error)
        throw runtime_error("cannot back up current state");
    if (!ds.DoSavestate(&state) || state.Error) {
        Savestate previous(backup.Buffer(), backup.Length(), false);
        if (previous.Error || !ds.DoSavestate(&previous) || previous.Error) ds.Stop();
        dirty = false;
        throw runtime_error("cannot restore state");
    }
    // Loading an old slot invokes WriteNDSSave too. Preserve the disk battery
    // until the game actually writes again on this timeline.
    dirty = false;
    ds.SetKeyMask(0xfff);
    ds.ReleaseScreen();
    ds.SPU.DrainOutput();
}

void melonDS::Platform::WriteNDSSave(const u8*, u32, u32, u32, void* userdata) {
    if (userdata) static_cast<Saves*>(userdata)->changed();
}
