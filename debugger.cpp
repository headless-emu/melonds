#include "debugger.h"
#include "Args.h"
#include <capstone/capstone.h>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
thread_local control::Debugger* active = nullptr;
}

// Supply the interpreter callback interface without linking the socket server.
namespace Gdb {
GdbStub::GdbStub(StubCallbacks* cb) : Cb(cb), SockFd(-1), ConnFd(-1) {}
GdbStub::~GdbStub() = default;
bool GdbStub::Init(int) { return true; }
void GdbStub::Close() {}
StubState GdbStub::Enter(bool, TgtStatus, u32, bool) { return StubState::Continue; }
StubState GdbStub::CheckBkpt(u32 pc, bool, bool) {
    if (active) active->before(Cb->GetCPU(), pc);
    return StubState::CheckNoHit;
}
}

namespace control {
using namespace melonDS;
using std::runtime_error;

static string hex32(u32 n) {
    std::ostringstream s;
    s << "0x" << std::hex << std::setw(8) << std::setfill('0') << n;
    return s.str();
}

static u32 cpuId(const string& name) {
    if (name == "9" || name == "arm9") return 9;
    if (name == "7" || name == "arm7") return 7;
    throw runtime_error("expected arm9 or arm7");
}

static Gdb::Register regId(const string& name) {
    using R = Gdb::Register;
    if (name == "pc") return R::pc;
    if (name == "lr") return R::lr;
    if (name == "sp") return R::sp;
    if (name == "cpsr") return R::cpsr;
    if (name.size() >= 2 && name[0] == 'r') return R(number(name.substr(1), 15));
    throw runtime_error("expected r0-r15, sp, lr, pc or cpsr");
}

static string disassemble(ARM& cpu, const std::vector<string>& args) {
    const u32 count = args.size() > 1 ? number(args[1], 32) : 1;
    const u32 pc = cpu.ReadReg(Gdb::Register::pc);
    const u32 start = args.size() > 2 ? number(args[2]) : pc;
    bool thumb = (cpu.CPSR & 32) != 0;
    if (args.size() > 3) {
        if (args[3] != "arm" && args[3] != "thumb") throw runtime_error("expected arm or thumb");
        thumb = args[3] == "thumb";
    }
    if (!count || start % (thumb ? 2 : 4))
        throw runtime_error("expected 1-32 instructions at an aligned address");

    // Read only code regions. Looking ahead through I/O could consume FIFO data.
    u8 buffer[32 * 4];
    size_t used = 0;
    for (u32 i = 0; i < count * 4; i += 2) {
        u32 addr = start + i;
        if (addr < start || (addr >= 0x04000000 && addr < 0xffff0000)) break;
        const u16 half = cpu.ReadMem(addr, 16);
        std::memcpy(buffer + used, &half, 2);
        used += 2;
    }
    if (!used) throw runtime_error("expected a BIOS, TCM or RAM code address");
    if (args.size() <= 2) {
        // CPU prefetch may still hold older code after a RAM edit.
        std::memcpy(buffer, &cpu.NextInstr[0], thumb ? 2 : 4);
        if (thumb && used >= 4) std::memcpy(buffer + 2, &cpu.NextInstr[1], 2);
    }
    csh handle;
    if (cs_open(CS_ARCH_ARM, thumb ? CS_MODE_THUMB : CS_MODE_ARM, &handle) != CS_ERR_OK)
        throw runtime_error("cannot initialize disassembler");
    cs_insn* decoded = nullptr;
    const auto n = cs_disasm(handle, buffer, used, start, count, &decoded);
    cs_close(&handle);
    if (!n) throw runtime_error("cannot decode instruction");
    const auto release = [n](cs_insn* ptr){ cs_free(ptr, n); };
    std::unique_ptr<cs_insn, decltype(release)> instructions(decoded, release);
    std::ostringstream text;
    for (size_t i = 0; i < n; ++i) {
        const auto& ins = decoded[i];
        if (i) text << " | ";
        text << hex32(u32(ins.address)) << " " << ins.mnemonic;
        if (*ins.op_str) text << " " << ins.op_str;
    }
    return text.str();
}

// Both fibers run on one thread. Yielding inside CheckBkpt preserves the
// scheduler, CPU pipeline and the other ARM's timing until the next command.
Debugger::Debugger(NDS& machine, Saves& profile) : ds(machine), saves(profile) {
    host = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    if (!host) throw runtime_error("cannot initialize controller fiber");
    guest = CreateFiberEx(0, 4 * 1024 * 1024, FIBER_FLAG_FLOAT_SWITCH, guestLoop, this);
    if (!guest) {
        ConvertFiberToThread();
        throw runtime_error("cannot initialize emulator fiber");
    }
    active = this;
}

Debugger::~Debugger() {
    active = nullptr;
    DeleteFiber(guest);
    ConvertFiberToThread();
}

void __stdcall Debugger::guestLoop(void* context) {
    auto& self = *static_cast<Debugger*>(context);
    for (;;) {
        try {
            self.ds.RunFrame();
            self.ds.SPU.DrainOutput();
            self.rendered = true;
            self.mid = false;
        } catch (...) {
            self.failure = std::current_exception();
        }
        SwitchToFiber(self.host);
    }
}

u32 Debugger::sample(const Point& p) const {
    u32 value = 0;
    std::memcpy(&value, ds.MainRAM + (p.addr - 0x02000000), p.bytes);
    return value;
}

void Debugger::before(u32 cpu, u32 pc) {
    if (ignore) return;
    // Leave the point iteration before yielding. A paused client may delete it.
    for (const auto& p : points) {
        if (p.bytes) {
            const u32 value = sample(p);
            if (value == p.previous) continue;
            reason = "watch " + std::to_string(p.id) + " addr=" + hex32(p.addr)
                   + " old=" + hex32(p.previous) + " new=" + hex32(value);
        } else {
            if (cpu != p.cpu || pc != p.addr) continue;
            reason = "break " + std::to_string(p.id);
        }
        break;
    }
    if (reason.empty() && cpu == stepCPU && !remaining) reason = "step";
    if (!reason.empty()) {
        reason += " arm" + std::to_string(cpu) + " pc=" + hex32(pc);
        mid = true;
        SwitchToFiber(host);
    }
    // The instruction at this stop will execute only after resumption.
    if (cpu == stepCPU && remaining) --remaining;
}

string Debugger::run(u32 frames, u32 cpu, u32 steps, bool finish) {
    stepCPU = cpu;
    remaining = steps;
    ignore = finish;
    reason.clear();
    for (auto& p : points) if (p.bytes) p.previous = sample(p);
    const bool inspect = !ignore && (cpu || !points.empty());
    for (u32 i = 0; i < frames; ++i) {
        if (!mid) ds.SetGdbArgs(inspect ? std::optional<GDBArgs>(GDBArgs{}) : std::nullopt);
        SwitchToFiber(guest);
        if (failure) {
            ds.Stop();
            std::rethrow_exception(failure);
        }
        if (!ds.IsRunning()) throw runtime_error("emulator stopped");
        if (mid) return reason;
        if ((ds.NumFrames % 60) == 0) saves.flush(ds);
    }
    if (cpu) return "limit arm" + std::to_string(cpu) + " executed=" + std::to_string(steps - remaining);
    return {};
}

string Debugger::command(const string& op, const std::vector<string>& args) {
    const size_t n = args.size();
    if (op == "finish" && !n) return mid ? run(1, 0, 0, true) : "";
    if (op == "continue" && n <= 1) return run(n ? number(args[0], 1000000) : 60);
    if (op == "step" && (n == 1 || n == 2)) {
        u32 steps = n == 2 ? number(args[1], 1000000) : 1;
        if (!steps) throw runtime_error("step count must be positive");
        return run(60, cpuId(args[0]), steps);
    }
    if (op == "break" && n == 2) {
        auto cpu = cpuId(args[0]);
        auto addr = number(args[1]);
        if (addr & 1) throw runtime_error("use an even instruction address");
        points.push_back({nextId++, cpu, addr, 0, 0});
        return std::to_string(points.back().id);
    }
    if (op == "watch" && n == 2) {
        const auto addr = number(args[0]), bytes = number(args[1], 4);
        if ((bytes != 1 && bytes != 2 && bytes != 4) || addr < 0x02000000 ||
            addr > 0x02400000 - bytes) throw runtime_error("expected watch RAM_ADDRESS 1|2|4");
        points.push_back({nextId++, 0, addr, bytes, 0});
        return std::to_string(points.back().id);
    }
    if (op == "points" && !n) {
        string result;
        for (const auto& p : points) {
            if (!result.empty()) result += " ";
            result += std::to_string(p.id) + "=";
            if (p.bytes) result += "watch:" + hex32(p.addr) + "/" + std::to_string(p.bytes);
            else result += "arm" + std::to_string(p.cpu) + ":" + hex32(p.addr);
        }
        return result.empty() ? "none" : result;
    }
    if (op == "clear" && !n) { points.clear(); return {}; }
    if (op == "delete" && n == 1) {
        u32 id = number(args[0]);
        auto it = std::find_if(points.begin(), points.end(), [=](auto& p){ return p.id == id; });
        if (it == points.end()) throw runtime_error("no such point");
        points.erase(it);
        return {};
    }
    if (n && (op == "regs" || op == "reg" || op == "peek" || op == "opcode" || op == "disasm")) {
        ARM& cpu = cpuId(args[0]) == 9 ? static_cast<ARM&>(ds.ARM9) : static_cast<ARM&>(ds.ARM7);
        if (op == "disasm" && n <= 4) return disassemble(cpu, args);
        if (op == "regs" && n == 1) {
            string text;
            for (int i = 0; i < 16; ++i)
                text += "r" + std::to_string(i) + "=" + hex32(cpu.ReadReg(Gdb::Register(i))) + " ";
            return text + "cpsr=" + hex32(cpu.CPSR) + " halted=" + std::to_string(cpu.Halted);
        }
        if (op == "reg" && (n == 2 || n == 3)) {
            auto r = regId(args[1]);
            if (n == 3) {
                if (r >= Gdb::Register::pc) throw runtime_error("pc and cpsr are read-only");
                cpu.WriteReg(r, number(args[2]));
            }
            return hex32(cpu.ReadReg(r));
        }
        if (op == "opcode" && n == 1) {
            bool thumb = (cpu.CPSR & 32) != 0;
            return string(thumb ? "thumb " : "arm ") + hex32(cpu.ReadReg(Gdb::Register::pc))
                 + " " + hex32(cpu.NextInstr[0] & (thumb ? 0xffffu : 0xffffffffu));
        }
        if (op == "peek" && n == 3) {
            u32 address = number(args[1]), bits = number(args[2]);
            if ((bits != 8 && bits != 16 && bits != 32) || address % (bits / 8))
                throw runtime_error("expected peek CPU ALIGNED_ADDRESS 8|16|32");
            return hex32(cpu.ReadMem(address, bits));
        }
    }
    throw runtime_error("unknown command or argument count (try help)");
}
} // namespace control
