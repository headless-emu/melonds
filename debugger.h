#pragma once
#include "NDS.h"
#include "saves.h"
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace control {
using melonDS::u32;
using std::string;
u32 number(std::string_view text, u32 max = UINT32_MAX);

class Debugger {
    struct Point {
        u32 id, cpu, addr, bytes, previous;
    };
    melonDS::NDS& ds;
    Saves& saves;
    void* host = nullptr;
    void* guest = nullptr;
    std::exception_ptr failure;
    std::vector<Point> points;
    u32 nextId = 1;
    u32 stepCPU = 0, remaining = 0;
    bool ignore = false, mid = false;
    string reason;

    static void __stdcall guestLoop(void* context);
    u32 sample(const Point& point) const;
    string run(u32 frames, u32 cpu = 0, u32 steps = 0, bool finish = false);
public:
    Debugger(melonDS::NDS& machine, Saves& profile);
    ~Debugger();
    Debugger(const Debugger&) = delete;
    Debugger& operator=(const Debugger&) = delete;
    bool inFrame() const { return mid; }
    bool rendered = false;
    void before(u32 cpu, u32 pc);
    string advance(u32 frames) { return run(frames); }
    string command(const string& op, const std::vector<string>& args);
};
}
