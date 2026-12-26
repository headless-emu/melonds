#pragma once
#include "NDS.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace capture {
using namespace melonDS;
using Bytes = std::vector<u8>;

inline void bigEndian(Bytes& out, u32 n) {
    for (int shift : {24, 16, 8, 0}) out.push_back(u8(n >> shift));
}

inline void chunk(Bytes& png, const char* tag, const Bytes& data) {
    bigEndian(png, u32(data.size()));
    const auto start = png.size();
    png.insert(png.end(), tag, tag + 4);
    png.insert(png.end(), data.begin(), data.end());
    bigEndian(png, CRC32(png.data() + start, int(data.size() + 4)));
}

// One stored DEFLATE block per RGB row keeps encoding dependency-free.
inline void screenshot(NDS& nds, const std::filesystem::path& path) {
    void* screens[2]{};
    if (!nds.GPU.GetFramebuffers(&screens[0], &screens[1]) || !screens[0] || !screens[1])
        throw std::runtime_error("no software framebuffer");

    Bytes png{137, 80, 78, 71, 13, 10, 26, 10};
    Bytes header;
    bigEndian(header, 256);
    bigEndian(header, 384);
    header.insert(header.end(), {8, 2, 0, 0, 0});
    chunk(png, "IHDR", header);

    Bytes data{0x78, 0x01};
    data.reserve(300000);
    u32 a = 1, b = 0;
    auto put = [&](u8 byte) {
        data.push_back(byte);
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    };
    constexpr unsigned len = 1 + 256 * 3;
    for (int y = 0; y < 384; ++y) {
        data.insert(data.end(), {u8(y == 383), u8(len), u8(len >> 8), u8(~len), u8(~len >> 8)});
        put(0); // PNG filter None
        const auto row = static_cast<const u32*>(screens[y / 192]) + 256 * (y % 192);
        for (int x = 0; x < 256; ++x) {
            put(u8(row[x] >> 16));
            put(u8(row[x] >> 8));
            put(u8(row[x]));
        }
    }
    bigEndian(data, (b << 16) | a);
    chunk(png, "IDAT", data);
    chunk(png, "IEND", {});
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(png.data()), png.size());
    file.close();
    if (!file) throw std::runtime_error("cannot write PNG");
}
} // namespace capture
