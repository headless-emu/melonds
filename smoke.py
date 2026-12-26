"""Generate a small original DS ROM and exercise the controller without game files."""
from pathlib import Path
from tempfile import TemporaryDirectory
import struct
import subprocess
import sys
import zlib


def make_rom(path):
    rom = bytearray(128 * 1024)
    rom[:16] = b"INPUT TEST  ####"

    def program(cpu, address, code):
        offset = 0x200 if cpu == 9 else 0x400
        header = 0x20 if cpu == 9 else 0x30
        struct.pack_into("<4I", rom, header, offset, address, address, 4 * len(code))
        struct.pack_into(f"<{len(code)}I", rom, offset, *code)

    # Both CPUs poll hardware input registers into shared main RAM.
    # ARM9 sets display A to red and display B to blue using palette entry 0.
    program(9, 0x02000000, [
        0xE3A00301,  # mov r0, #0x04000000
        0xE3A01801,  # mov r1, #0x10000
        0xE5801000,  # str r1, [r0]
        0xE2800A01,  # add r0, r0, #0x1000
        0xE5801000,
        0xE3A00405,  # mov r0, #0x05000000
        0xE3A0101F,  # mov r1, #31
        0xE1C010B0,  # strh r1, [r0]
        0xE2800B01,  # add r0, r0, #0x400
        0xE3A01B1F,  # mov r1, #0x7c00
        0xE1C010B0,
        0xE59F000C,  # ldr r0, =KEYINPUT
        0xE59F100C,  # ldr r1, =0x02001000
        0xE1D020B0,  # ldrh r2, [r0]
        0xE1C120B0,  # strh r2, [r1]
        0xEAFFFFFC,  # b poll
        0x04000130, 0x02001000,
    ])
    program(7, 0x03800000, [
        0xE59F000C, 0xE59F100C, 0xE1D020B0, 0xE1C120B0, 0xEAFFFFFC,
        0x04000136, 0x02001002,
    ])
    struct.pack_into("<II", rom, 0x80, len(rom), 0x200)
    path.write_bytes(rom)


def make_eeprom_rom(path):
    # The test cartridge uses the core's default 8 KiB serial EEPROM.
    # No commercial program or firmware data is needed.
    rom = bytearray(128 * 1024)
    rom[:16] = b"EEPROM TEST Z9QX"
    struct.pack_into("<II", rom, 0x80, len(rom), 0x200)
    struct.pack_into("<4I", rom, 0x20, 0x8000, 0x02000000, 0x02000000, 4)
    struct.pack_into("<I", rom, 0x8000, 0xEAFFFFFE)  # ARM9 idle
    code = [
        0xE3A00301, 0xE2800E1A,  # r0 = AUXSPICNT
        0xE3A01A0A, 0xE2812040,  # r1 = SPI, r2 = SPI + hold
        0xE3A05402, 0xE2855A01,  # r5 = 0x02001000
    ]

    def transfer(byte, hold):
        code.extend([
            0xE1C020B0 if hold else 0xE1C010B0,  # select chip
            0xE3A03000 | byte, 0xE5C03002,      # send byte
            0xE1D040B0, 0xE3140080, 0x1AFFFFFC, # wait until ready
        ])

    for cmd in (3, 0, 42):  # read old byte at EEPROM address 42
        transfer(cmd, True)
    transfer(0, False)
    code.extend([0xE5D03002, 0xE5C53000])  # report to RAM
    transfer(6, False)  # enable writes
    for cmd in (2, 0, 42):
        transfer(cmd, True)
    transfer(0x5A, False)
    code.append(0xEAFFFFFE)
    struct.pack_into("<4I", rom, 0x30, 0x9000, 0x03800000, 0x03800000, len(code)*4)
    struct.pack_into(f"<{len(code)}I", rom, 0x9000, *code)
    path.write_bytes(rom)


def verify_png(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    offset = 8
    while offset < len(data):
        length, tag = struct.unpack_from(">I4s", data, offset)
        content = data[offset + 8:offset + 8 + length]
        crc, = struct.unpack_from(">I", data, offset + 8 + length)
        assert zlib.crc32(tag + content) == crc
        if tag == b"IHDR":
            assert struct.unpack(">IIBBBBB", content) == (256, 384, 8, 2, 0, 0, 0)
        if tag == b"IDAT":
            rows = zlib.decompress(content)
        offset += 12 + length
    assert tag == b"IEND" and len(rows) == 769 * 384
    top, bottom = rows[1:4], rows[769 * 192 + 1:769 * 192 + 4]
    # melonDS widens a 5-bit palette channel via 6-bit color (31 -> 62 -> 251).
    assert top == b"\xfb\0\0" and bottom == b"\0\0\xfb", (top, bottom)


def test(exe, root):
    default_rom = "input \u30c6\u30b9\u30c8.nds"

    def run(commands, status=0, rom=default_rom):
        result = subprocess.run([exe, "--home", "profiles", rom], cwd=root, input="\n".join(commands) + "\n",
                                encoding="utf-8", capture_output=True, timeout=20)
        replies = result.stdout.splitlines()
        assert result.returncode == status, (result.returncode, replies, result.stderr)
        assert replies[0] == "ready" and len(replies) == 1 + len(commands), replies
        return replies[1:]

    make_rom(root / "input \u30c6\u30b9\u30c8.nds")
    steps = [
        ("frame", "ok 0"), ("advance 4", "ok"), ("frame", "ok 4"),
        ("read16 0x02001000", "ok 0x03ff"),
        ("press A+START 2", "ok"), ("read16 0x02001000", "ok 0x03f6"),
        ("touch 120 90 1", "ok"), ("read16 0x02001002", "ok 0x003f"),
        ("advance 1", "ok"), ("read16 0x02001002", "ok 0x007f"),
        ("read16 0x02001000", "ok 0x03ff"),
        ("write32 0x02001100 0x12345678", "ok"), ("save 1", "ok"),
        ("write8 0x02001100 0", "ok"), ("read16 0x02001100", "ok 0x5600"),
        ("advance 2", "ok"), ("load 1", "ok"), ("frame", "ok 8"),
        ("read32 0x02001100", "ok 0x12345678"), ("advance 2", "ok"),
        ("screenshot first \u753b\u9762.png", "ok"), ("load 1", "ok"), ("advance 2", "ok"),
        ("screenshot second.png", "ok"), ("quit", "ok"),
    ]
    replies = run([cmd for cmd, _ in steps])
    for (cmd, expected), actual in zip(steps, replies):
        assert expected == actual, (cmd, expected, actual, replies)
    verify_png(root / "first \u753b\u9762.png")
    assert (root / "first \u753b\u9762.png").read_bytes() == (root / "second.png").read_bytes()

    assert run(["load 1", "frame", "read32 0x02001100"]) == ["ok", "ok 8", "ok 0x12345678"]
    profile = Path(run(["profile"])[0][3:])
    slot = profile / "slot1.state"
    with slot.open("r+b") as file:
        file.seek(512)
        original = file.read(1)[0]
        file.seek(512)
        file.write(bytes([original ^ 1]))
    assert run(["load 1", "frame"], 1) == ["error state checksum mismatch", "ok 0"]
    assert run(["save 1", "load 1", "frame"]) == ["ok", "ok", "ok 0"]

    # A second process cannot overwrite the same profile, even while paused.
    with subprocess.Popen([exe, "--home", "profiles", default_rom], cwd=root,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True) as first:
        assert first.stdout.readline().strip() == "ready"
        other = subprocess.run([exe, "--home", "profiles", default_rom], cwd=root,
                               input="", capture_output=True, text=True, timeout=10)
        first.communicate("quit\\n", timeout=10)
        assert other.returncode == 1 and "profile in use" in other.stderr

    checks = [
        ("reg arm9 pc", "ok 0x02000000"),
        ("opcode 9", "ok arm 0x02000000 0xe3a00301"),
        ("disasm 9", "ok 0x02000000 mov r0, #0x4000000"),
        ("peek 7 0x03800000 32", "ok 0xe59f000c"),
        ("reg 7 r8 123", "ok 0x0000007b"),
        ("reg 7 r8", "ok 0x0000007b"),
        ("step 9", "ok step arm9 pc=0x02000004"),
        ("reg 9 r0", "ok 0x04000000"),
        ("break 9 0x02000008", "ok 1"),
        ("continue 1", "ok break 1 arm9 pc=0x02000008"),
        ("reg 9 r1", "ok 0x00010000"),
        ("points", "ok 1=arm9:0x02000008"),
        ("delete 1", "ok"),
        ("step 7", "ok step arm7 pc=0x03800004"),
        ("break 7 0x03800008", "ok 2"),
        ("advance 1", "ok break 2 arm7 pc=0x03800008"),
        ("step 7 2", "ok step arm7 pc=0x03800010"),
        ("clear", "ok"), ("points", "ok none"),
        ("frame", "ok 0"), ("finish", "ok"), ("frame", "ok 1"),
    ]
    replies = run([cmd for cmd, _ in checks])
    for (cmd, expected), actual in zip(checks, replies):
        assert expected == actual, (cmd, expected, actual)
    replies = run(["watch 0x02001000 2", "continue", "read16 0x02001000", "save 2",
                   "load 1", "clear", "finish", "save 2", "load 2", "frame"], 1)
    assert replies[1].startswith("ok watch 1 addr=0x02001000 old=0x00000000 new=0x000003ff ")
    assert replies[2] == "ok 0x03ff" and replies[3] == replies[4] and "mid-frame" in replies[3]
    assert replies[5:] == ["ok", "ok", "ok", "ok", "ok 1"]
    # Thumb entry and two 16-bit instructions, followed by a self-branch.
    thumb = bytearray((root / default_rom).read_bytes())
    struct.pack_into("<I", thumb, 0x24, 0x02000001)
    struct.pack_into("<3H", thumb, 0x200, 0x202A, 0x3001, 0xE7FE)
    (root / "thumb.nds").write_bytes(thumb)
    replies = run(["opcode 9", "disasm 9 2", "step 9 2", "reg 9 r0", "quit"], rom="thumb.nds")
    assert replies[0] == "ok thumb 0x02000000 0x0000202a" and "movs r0" in replies[1], replies
    assert replies[2:4] == ["ok step arm9 pc=0x02000004", "ok 0x0000002b"], replies
    assert run(["load 1"], 1, "thumb.nds") == ["error empty slot"]

    make_eeprom_rom(root / "battery.nds")
    first = run(["profile", "save 3", "advance 1", "read8 0x02001000"], rom="battery.nds")
    assert first[3] == "ok 0xff", first
    battery = Path(first[0][3:]) / "cartridge.sav"
    assert battery.stat().st_size == 8192 and battery.read_bytes()[42] == 0x5a
    assert run(["load 3", "quit"], rom="battery.nds") == ["ok", "ok"]
    assert battery.read_bytes()[42] == 0x5a  # no disk rollback on state inspection
    second = run(["advance 1", "read8 0x02001000", "flush"], rom="battery.nds")
    assert second == ["ok", "ok 0x5a", "ok"], second
    battery.write_bytes(b"truncated")
    bad_save = subprocess.run([exe, "--home", "profiles", "battery.nds"], cwd=root,
                              capture_output=True, timeout=10)
    assert bad_save.returncode == 1 and battery.read_bytes() == b"truncated"

    bad = ["load 9", "advance -1", "read32 0x02000001", "touch 0 192", "press Q",
           "write8 0x02001100 256", "read8 0x02400000", "screenshot invalid.png"]
    bad += ["step 0", "reg 7 pc 0", "peek 9 0x02000001 16", "disasm 9 0", "step 9 0",
            "watch 0x023fffff 4", "delete 88", "break 7 1", "reg 9 cpsr 1"]
    replies = run(bad + ["frame"], status=1)
    assert all(x.startswith("error ") for x in replies[:-1]) and replies[-1] == "ok 0"
    (root / "input \u30c6\u30b9\u30c8.nds").write_bytes(bytes(4096))
    failed = subprocess.run([exe, "--home", "profiles", "input \u30c6\u30b9\u30c8.nds"], cwd=root, capture_output=True, timeout=10)
    assert failed.returncode == 1 and not failed.stdout


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        test(Path(sys.argv[1]).resolve(), Path(directory))
    print("PASS: DS boot, frames, buttons, stylus, RAM, disk states, EEPROM, profile lock, ARM/Thumb debugging, dual PNG, invalid requests")
