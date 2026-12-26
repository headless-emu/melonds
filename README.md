# melonDS-AI

melonDS-AI is a standalone headless frontend for Windows x64. It supports
frame stepping, button and stylus input, dual-screen PNG capture, persistent
saves, and ARM9 and ARM7 debugging over standard input and output.

It boots a raw .nds file at frame zero using the
melonDS interpreter, software renderer, FreeBIOS and generated firmware.
The DS clock starts at noon on 2000-01-01. The game waits between commands.

## Run

After building, run the following in PowerShell from the frontend directory.
Substitute your own ROM path.

~~~powershell
$exe = '.\build\melonDS-AI.exe'
'advance 120','press START 3','advance 30','screenshot screens.png','quit' |
    & $exe 'D:\Games\game.nds'
~~~

For interactive use, run the executable with the ROM as its only argument.
Wait for **ready**, then send one command per line on stdin. Each nonempty
line returns **ok**, **ok VALUE** or **error MESSAGE** on stdout. Flush
writes when driving it from a script. Use UTF-8 for the command stream.
Logs go to stderr. EOF and **quit** end the session. Exit codes are 0 on
success, 1 on boot failure or any command error and 2 for a bad argument
count. You can continue after a rejected command.

| Command | Behavior |
| --- | --- |
| frame | Report the frame counter. |
| advance N | Run N frames, up to 1,000,000 per command. |
| press A+RIGHT 4 | Hold one or more buttons for 4 frames, then release. |
| touch 128 96 3 | Hold the stylus on the lower screen for 3 frames, then lift. X ranges from 0 to 255 and Y from 0 to 191. |
| screenshot screens.png | Write a 256 by 384 PNG with the top screen above the bottom one. Paths may contain spaces. Existing PNG files are overwritten. |
| save 1 | Write the current state to disk. Slots 0 through 9 survive restarts. |
| load 1 | Restore the slot, including the frame counter. Advance at least one frame before capturing. |
| profile | Show the active save folder. |
| flush | Retry any pending cartridge save write. |
| read32 0x02001000 | Read an aligned little-endian value. Also supports read8 and read16. |
| write16 0x02001000 0x1234 | Update main RAM. Also supports write8 and write32. |
| help | Show the command summary. |
| quit | End this process. |

Button names are A, B, X, Y, L, R, START, SELECT, LEFT, RIGHT, UP and DOWN.
Press and touch default to two frames. Advance one more frame for the game
to observe a release. Use decimal or 0x-prefixed hexadecimal numbers.
RAM access covers 0x02000000 through 0x023fffff.

## Persistent saves

The default root is `%LOCALAPPDATA%\melonDS-AI`. To use a separate profile,
run the following command with a folder of your choice.

~~~powershell
& $exe --home '.\test profiles' 'D:\Games\game.nds'
~~~

The controller identifies a ROM by its CRC32 and byte length. Renaming a
file keeps the same profile. Editing its contents normally selects a new
profile. Only one instance can open the same profile at a time. Use another
root for parallel runs. The desktop melonDS configuration is independent.

* **In-game saves** use raw `cartridge.sav` data for cartridges with save
  memory. The controller restores it at boot. It flushes pending writes
  before replying to successful commands, every 60 frames during long runs
  and on normal exit. To use an existing save, close the process and copy
  a matching raw file into the folder shown by `profile`. Keep a backup.
  The controller rejects an unexpected file size.
* **State slots** use `slot0.state` through `slot9.state`. They contain
  the core state plus a ROM identifier and checksum. Use trusted files
  made with the same build. Save and load at frame boundaries. Loading
  rewinds cartridge memory in the emulator. The on-disk cartridge file
  stays unchanged until the game writes again, at which point the restored
  timeline supplies the new save. Slot and battery updates replace the
  destination only after writing a temporary file.

## CPU debugger

The debugger uses the same command stream. CPU arguments accept `9` or
`arm9` and `7` or `arm7`. No TCP server or external debugger is required.
For example, to inspect the first instructions, step once and save after
the frame completes, send these lines after `ready`.

~~~text
regs 9
disasm 9 5
step 9
reg 9 pc
disasm 7 3
finish
save 0
~~~

| Command | Behavior |
| --- | --- |
| regs 9 | Show r0 through r15, CPSR and halt status. The PC is pipeline-corrected. |
| reg 7 pc | Read a register. Aliases include sp, lr and pc. |
| reg 9 r3 0x1234 | Write r0 through r14. PC and CPSR are read-only. |
| opcode 9 | Show the next instruction's mode, address and raw opcode. |
| disasm 9 5 | Decode up to five instructions from the PC. Count defaults to one and has a maximum of 32. |
| disasm 7 8 0x03800000 thumb | Decode a specified address. Omit arm or thumb to use the current mode. |
| peek 7 0x03800000 32 | Read an aligned 8, 16 or 32-bit value through that CPU's bus. I/O register reads may have device side effects. |
| step 9 3 | Execute three instructions on the selected CPU while the scheduler keeps both CPUs running. Defaults to one. |
| break 9 0x02000008 | Stop before executing this address on ARM9. Use even addresses for Thumb. Returns a point ID. |
| watch 0x02001000 2 | Watch 1, 2 or 4 bytes of main RAM for value changes. Returns a point ID. |
| points | List active points. |
| delete 1 | Remove the specified point. |
| clear | Remove all points. |
| continue 60 | Resume until a stop or the frame budget expires. Defaults to 60 frames. |
| finish | Complete a partial frame ignoring points. At a frame boundary this does nothing. |

A stop reports its reason, CPU and next PC. For example,
`ok break 1 arm9 pc=0x02000008` means that instruction has yet to run.
Resume to execute it. A step has a 60-frame limit in case the CPU stays
halted. A limit reply reports how many instructions ran. Breakpoints and
watches also apply during advance, press, touch and step. Input releases
when the command returns, including at an early stop. Resuming a partial
frame counts its completion against the next frame budget.

A watch compares RAM before each CPU instruction. The reported PC is where
the change was observed. Reads, same-value writes and changes reversed
between samples are invisible. Breakpoints and watches last for one session.
Normal frame runs skip instruction callbacks when no points are set.

Audio is discarded. DSi mode, SD cards, networking, external peripherals
and microphone input are unavailable.

## Build and verify

Use CMake, MinGW-w64 with POSIX threads and Python 3.8+ for testing.
CMake fetches the pinned Capstone 5.0.6 source on the first build and
links its ARM decoder statically. The core comes from a separate,
unmodified checkout of
[melonDS](https://github.com/melonDS-emu/melonDS/tree/068ef39083b4983819ee4ee25c748ff4be59f049).
Clone the frontend and core into separate sibling directories. Use the
directory names below so the two repositories stay distinct on Windows.

~~~powershell
git clone https://github.com/headless-emu/melonds.git melonDS-AI
git clone https://github.com/melonDS-emu/melonDS.git melonDS
git -C melonDS checkout --detach 068ef39083b4983819ee4ee25c748ff4be59f049
Set-Location melonDS-AI
cmake -S . -B build -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
cmake --build build --parallel 6
ctest --test-dir build --output-on-failure
~~~

If you already have the core elsewhere, pass its absolute path to CMake
with the MELONDS_ROOT cache variable. For example, append
-DMELONDS_ROOT=C:/src/melonDS to the configure command.

Tests generate original DS programs in a temporary folder. They check
input, screenshots, cross-process EEPROM and state persistence, profile
locking, corrupted files, ARM and Thumb debugging, and Unicode paths.
To test the executable directly, run

~~~powershell
python smoke.py .\build\melonDS-AI.exe
~~~

The frontend links against melonDS by the melonDS team. See LICENSE for
the GNU General Public License, version 3. Keep LICENSE-capstone.txt and
LICENSE-capstone-LLVM.txt from the build folder alongside the executable.
