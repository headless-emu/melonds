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
    def run(commands, status=0):
        result = subprocess.run([exe, "input \u30c6\u30b9\u30c8.nds"], cwd=root, input="\n".join(commands) + "\n",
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

    bad = ["load 9", "advance -1", "read32 0x02000001", "touch 0 192", "press Q",
           "write8 0x02001100 256", "read8 0x02400000", "screenshot invalid.png"]
    replies = run(bad + ["frame"], status=1)
    assert all(x.startswith("error ") for x in replies[:-1]) and replies[-1] == "ok 0"
    (root / "input \u30c6\u30b9\u30c8.nds").write_bytes(bytes(4096))
    failed = subprocess.run([exe, "input \u30c6\u30b9\u30c8.nds"], cwd=root, capture_output=True, timeout=10)
    assert failed.returncode == 1 and not failed.stdout


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        test(Path(sys.argv[1]).resolve(), Path(directory))
    print("PASS: DS boot, frames, buttons, stylus, RAM, state replay, dual PNG, invalid requests")
