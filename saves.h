#pragma once
#include "NDS.h"
#include <filesystem>

class Saves {
    std::filesystem::path directory;
    void* lock = nullptr;
    melonDS::u32 romCRC = 0, romSize = 0;
    bool dirty = false;
public:
    Saves() = default;
    ~Saves();
    Saves(const Saves&) = delete;
    Saves& operator=(const Saves&) = delete;
    void open(const std::filesystem::path& root, const melonDS::u8* data, melonDS::u32 size);
    void restoreCartridge(melonDS::NDS& ds);
    void changed() { dirty = true; }
    void flush(melonDS::NDS& ds);
    void slot(melonDS::NDS& ds, unsigned index, bool save);
    std::string path() const { return directory.u8string(); }
};
