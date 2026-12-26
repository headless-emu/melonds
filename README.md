# melonDS-AI

This Windows x64 controller boots a raw .nds file at frame zero using the
melonDS interpreter, software renderer, FreeBIOS and generated firmware.
The DS clock starts at noon on 2000-01-01. The game waits between commands.

## Run

From PowerShell in a writable folder, substitute your own ROM path.

~~~powershell
$exe = 'E:\Emu\melonDS-AI\melonDS-AI.exe'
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
| save 1 | Store the current state in an in-memory slot from 0 to 9. |
| load 1 | Restore the slot, including the frame counter. Advance at least one frame before capturing. |
| read32 0x02001000 | Read an aligned little-endian value. Also supports read8 and read16. |
| write16 0x02001000 0x1234 | Update main RAM. Also supports write8 and write32. |
| help | Show the command summary. |
| quit | End this process. |

Button names are A, B, X, Y, L, R, START, SELECT, LEFT, RIGHT, UP and DOWN.
Press and touch default to two frames. Advance one more frame for the game
to observe a release. Use decimal or 0x-prefixed hexadecimal numbers.
RAM access covers 0x02000000 through 0x023fffff.

**All save slots and in-game save data are lost on exit.** The controller
leaves desktop settings and saves alone. Audio is discarded. DSi mode, SD
cards, networking, external peripherals and microphone input are unavailable.

## Build and verify

Use CMake, MinGW-w64 with POSIX threads and Python 3.8+ for testing.
The dependency is a separate, unmodified checkout of
[melonDS](https://github.com/melonDS-emu/melonDS/tree/068ef39083b4983819ee4ee25c748ff4be59f049).
The local copy is in E:\Projects\melonDS. On a fresh machine, clone that
revision next to this project or set -DMELONDS_ROOT to its directory.
From the frontend directory run

~~~powershell
cmake -S . -B build -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
cmake --build build --parallel 6
ctest --test-dir build --output-on-failure
~~~

The test generates a DS program in a temporary directory. Its ARM9 and ARM7
loops report hardware button and pen states in RAM. It also checks both
screen colors, PNG integrity, state replay, Unicode paths and error handling.
To verify the deployed binary run

~~~powershell
python smoke.py E:\Emu\melonDS-AI\melonDS-AI.exe
~~~

The frontend links against melonDS by the melonDS team. See LICENSE for
the GNU General Public License, version 3.
