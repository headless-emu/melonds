#include "screenshot.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>

namespace {
using namespace melonDS;
namespace fs = std::filesystem;
using std::string;
using std::runtime_error;

constexpr char help[] =
    "frame | advance N | press BUTTON[+BUTTON] [N] | touch X Y [N] | "
    "save SLOT | load SLOT | screenshot PATH.png | read8/16/32 ADDR | "
    "write8/16/32 ADDR VALUE | quit";

u32 number(std::string_view s, u32 max = UINT32_MAX) {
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

void boot(NDS& nds, const fs::path& path) {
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
    auto cart = NDSCart::ParseROM(std::move(data), u32(size));
    if (!cart) throw runtime_error("invalid DS cartridge");
    nds.SetNDSCart(std::move(cart));
    if (!nds.CartInserted()) throw runtime_error("cartridge rejected");
    nds.Reset();
    nds.NumFrames = nds.NumLagFrames = 0;
    nds.RTC.SetDateTime(2000, 1, 1, 12, 0, 0);
    nds.SetupDirectBoot(path.filename().u8string());
    nds.Start();
}

class Controller {
    NDS& ds;
    std::array<std::unique_ptr<Savestate>, 10> slots;
    bool rendered = false;

    void advance(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            ds.RunFrame();
            ds.SPU.DrainOutput();
            if (!ds.IsRunning()) throw runtime_error("emulator stopped");
            rendered = true;
        }
    }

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
    explicit Controller(NDS& nds) : ds(nds) {}
    string execute(const string& op, std::istringstream& line) {
        if (op == "screenshot") {
            string path;
            std::getline(line >> std::ws, path);
            if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
                path = path.substr(1, path.size() - 2);
            auto out = fs::u8path(path);
            if (out.extension() != ".png") throw runtime_error("expected a .png path");
            if (!rendered) throw runtime_error("advance before screenshot");
            capture::screenshot(ds, out);
            return {};
        }
        std::vector<string> args;
        for (string arg; line >> arg;) args.push_back(arg);
        if (op == "help" && args.empty()) return help;
        if (op == "frame" && args.empty()) return std::to_string(ds.NumFrames);
        if (op.rfind("read", 0) == 0 || op.rfind("write", 0) == 0) return memory(op, args);
        if ((op == "save" || op == "load") && args.size() == 1) {
            auto& slot = slots[number(args[0], 9)];
            if (op == "save") {
                auto state = std::make_unique<Savestate>();
                if (state->Error || !ds.DoSavestate(state.get()) || state->Error)
                    throw runtime_error("cannot save state");
                slot = std::move(state);
            } else {
                if (!slot) throw runtime_error("empty slot");
                Savestate state(slot->Buffer(), slot->Length(), false);
                if (state.Error || !ds.DoSavestate(&state) || state.Error)
                    throw runtime_error("cannot load state");
                ds.SetKeyMask(0xfff);
                ds.ReleaseScreen();
                rendered = false;
            }
        } else if (op == "advance" && args.size() == 1) {
            advance(number(args[0], 1000000));
        } else if (op == "press" || op == "touch") {
            const size_t required = op == "press" ? 1 : 2;
            if (args.size() != required && args.size() != required + 1)
                throw runtime_error("expected press BUTTON [N] or touch X Y [N]");
            u32 count = args.size() == required ? 2 : number(args.back(), 1000000);
            if (!count) throw runtime_error("hold must last at least one frame");
            if (op == "press") ds.SetKeyMask(0xfff ^ buttons(args[0]));
            else ds.TouchScreen(number(args[0], 255), number(args[1], 191));
            advance(count);
            ds.SetKeyMask(0xfff);
            ds.ReleaseScreen();
        } else throw runtime_error("unknown command or argument count (try help)");
        return {};
    }
};
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 2 || fs::path(argv[1]) == "--help") {
        std::cout << "Usage: melonDS-AI game.nds\n" << help << '\n';
        return argc == 2 ? 0 : 2;
    }
    try {
        auto nds = std::make_unique<NDS>();
        boot(*nds, fs::path(argv[1]));
        Controller controller(*nds);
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
                std::cout << "ok" << (value.empty() ? "" : " ") << value << std::endl;
            } catch (const runtime_error& ex) {
                std::cout << "error " << ex.what() << std::endl;
                errors = true;
                if (!nds->IsRunning()) break;
            }
        }
        nds->Stop();
        return errors ? 1 : 0;
    } catch (const std::exception& ex) {
        std::cerr << "melonDS-AI: " << ex.what() << '\n';
        return 1;
    }
}
