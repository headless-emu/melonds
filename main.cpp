#include "screenshot.h"
#include "debugger.h"
#include <cstdlib>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>

namespace control {
using namespace melonDS;
namespace fs = std::filesystem;
using std::string;
using std::runtime_error;

constexpr char help[] =
    "frame | advance N | press BUTTON[+BUTTON] [N] | touch X Y [N] | "
    "save SLOT | load SLOT | profile | flush | screenshot PATH.png | read8/16/32 ADDR | "
    "regs CPU | reg CPU REG [VALUE] | opcode CPU | disasm CPU [N [ADDR [arm|thumb]]] | peek CPU ADDR BITS | "
    "step CPU [N] | break CPU ADDR | watch ADDR BYTES | points | delete ID | "
    "clear | continue [N] | finish | "
    "write8/16/32 ADDR VALUE | quit";

u32 number(std::string_view s, u32 max) {
    int base = 10;
    if (s.substr(0, 2) == "0x" || s.substr(0, 2) == "0X") {
        base = 16;
        s.remove_prefix(2);
    }
    u32 value = 0;
    auto result = std::from_chars(s.data(), s.data() + s.size(), value, base);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size() || value > max)
        throw runtime_error("invalid number or out of range");
    return value;
}

u32 buttons(const string& names) {
    static constexpr std::string_view keys[] = {
        "A","B","SELECT","START","RIGHT","LEFT","UP","DOWN","R","L","X","Y"
    };
    u32 result = 0;
    size_t start = 0;
    for (;;) {
        const auto end = names.find('+', start);
        const auto key = names.substr(start, end - start);
        const auto found = std::find(std::begin(keys), std::end(keys), key);
        if (found == std::end(keys)) throw runtime_error("unknown button");
        result |= 1u << (found - std::begin(keys));
        if (end == string::npos) return result;
        start = end + 1;
    }
}

void boot(NDS& nds, const fs::path& path, Saves& saves, const fs::path& home) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw runtime_error("cannot open ROM");
    const std::streamoff size = file.tellg();
    if (size < 4096 || size > 512 * 1024 * 1024) throw runtime_error("invalid ROM size");
    auto data = std::make_unique<u8[]>(size);
    if (!file.seekg(0).read(reinterpret_cast<char*>(data.get()), size))
        throw runtime_error("cannot read ROM");
    // Check both program ranges before handing the image to the core.
    for (int base : {0x20, 0x30}) {
        u32 start, length;
        std::memcpy(&start, data.get() + base, 4);
        std::memcpy(&length, data.get() + base + 12, 4);
        if (start < 512 || start >= size || length == 0 || length > size - start)
            throw runtime_error("invalid ROM program range");
    }
    saves.open(home, data.get(), u32(size));
    auto cart = NDSCart::ParseROM(std::move(data), u32(size), &saves);
    if (!cart) throw runtime_error("invalid DS cartridge");
    nds.SetNDSCart(std::move(cart));
    if (!nds.CartInserted()) throw runtime_error("cartridge rejected");
    nds.Reset();
    saves.restoreCartridge(nds);
    nds.NumFrames = nds.NumLagFrames = 0;
    nds.RTC.SetDateTime(2000, 1, 1, 12, 0, 0);
    nds.SetupDirectBoot(path.filename().u8string());
    nds.Start();
}

class Controller {
    NDS& ds;
    Saves& saves;
    Debugger debug;

    string memory(const string& op, const std::vector<string>& args) {
        const bool write = op.substr(0, 5) == "write";
        const string width = op.substr(write ? 5 : 4);
        const int size = width == "8" ? 1 : width == "16" ? 2 : width == "32" ? 4 : 0;
        if (!size || args.size() != (write ? 2u : 1u))
            throw runtime_error("expected read8/16/32 ADDR or write8/16/32 ADDR VALUE");
        const u32 address = number(args[0]);
        if (address < 0x02000000 || address > 0x02400000u - size || address % size)
            throw runtime_error("expected aligned DS main RAM address");
        auto* p = ds.MainRAM + (address - 0x02000000);
        if (write) {
            const u32 value = number(args[1], UINT32_MAX >> (32 - 8 * size));
            for (int i = 0; i < size; ++i) p[i] = u8(value >> (8 * i));
            return {};
        }
        u32 value = 0;
        for (int i = 0; i < size; ++i) value |= u32(p[i]) << (8 * i);
        std::ostringstream text;
        text << "0x" << std::hex << std::setw(2 * size) << std::setfill('0') << value;
        return text.str();
    }

public:
    Controller(NDS& nds, Saves& profile) : ds(nds), saves(profile), debug(nds, profile) {}
    string execute(const string& op, std::istringstream& line) {
        if (op == "screenshot") {
            string path;
            std::getline(line >> std::ws, path);
            if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
                path = path.substr(1, path.size() - 2);
            auto out = fs::u8path(path);
            if (out.extension() != ".png") throw runtime_error("expected a .png path");
            if (!debug.rendered) throw runtime_error("advance before screenshot");
            capture::screenshot(ds, out);
            return {};
        }
        std::vector<string> args;
        for (string arg; line >> arg;) args.push_back(arg);
        if (op == "help" && args.empty()) return help;
        if (op == "frame" && args.empty()) return std::to_string(ds.NumFrames);
        if (op.rfind("read", 0) == 0 || op.rfind("write", 0) == 0) return memory(op, args);
        if ((op == "save" || op == "load") && args.size() == 1) {
            if (debug.inFrame()) throw runtime_error("mid-frame stop, run finish before save/load");
            saves.slot(ds, number(args[0], 9), op == "save");
            if (op == "load") debug.rendered = false;
        } else if (op == "profile" && args.empty()) {
            return saves.path();
        } else if (op == "flush" && args.empty()) {
            saves.flush(ds);
        } else if (op == "advance" && args.size() == 1) {
            return debug.advance(number(args[0], 1000000));
        } else if (op == "press" || op == "touch") {
            const size_t required = op == "press" ? 1 : 2;
            if (args.size() != required && args.size() != required + 1)
                throw runtime_error("expected press BUTTON [N] or touch X Y [N]");
            u32 count = args.size() == required ? 2 : number(args.back(), 1000000);
            if (!count) throw runtime_error("hold must last at least one frame");
            if (op == "press") ds.SetKeyMask(0xfff ^ buttons(args[0]));
            else ds.TouchScreen(number(args[0], 255), number(args[1], 191));
            struct Release {
                NDS& ds;
                ~Release() { ds.SetKeyMask(0xfff); ds.ReleaseScreen(); }
            } release{ds};
            return debug.advance(count);
        } else return debug.command(op, args);
        return {};
    }
};
} // namespace control

using namespace control;

int wmain(int argc, wchar_t** argv) {
    const bool custom = argc > 1 && fs::path(argv[1]) == "--home";
    const bool showHelp = argc == 2 && fs::path(argv[1]) == "--help";
    if (argc != (custom ? 4 : 2) || showHelp) {
        std::cout << "Usage: melonDS-AI [--home DIR] game.nds\n" << help << '\n';
        return showHelp ? 0 : 2;
    }
    try {
        const auto local = _wgetenv(L"LOCALAPPDATA");
        const auto home = custom ? fs::path(argv[2]) :
            (local ? fs::path(local) : fs::current_path()) / "melonDS-AI";
        Saves saves;
        auto nds = std::make_unique<NDS>();
        boot(*nds, fs::path(argv[argc-1]), saves, home);
        Controller controller(*nds, saves);
        std::cout << "ready" << std::endl;
        bool errors = false;
        for (string input; std::getline(std::cin, input);) {
            if (!input.empty() && input.back() == '\r') input.pop_back();
            std::istringstream line(input);
            string op;
            if (!(line >> op)) continue;
            if (op == "quit" && (line >> std::ws).eof()) {
                std::cout << "ok" << std::endl;
                break;
            }
            try {
                const string value = controller.execute(op, line);
                saves.flush(*nds);
                std::cout << "ok" << (value.empty() ? "" : " ") << value << std::endl;
            } catch (const runtime_error& ex) {
                std::cout << "error " << ex.what() << std::endl;
                errors = true;
                if (!nds->IsRunning()) break;
            }
        }
        saves.flush(*nds);
        nds->Stop();
        return errors ? 1 : 0;
    } catch (const std::exception& ex) {
        std::cerr << "melonDS-AI: " << ex.what() << '\n';
        return 1;
    }
}
