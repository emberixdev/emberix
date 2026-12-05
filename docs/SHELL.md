# The Hearth shell

The command line of the desktop, in the window titled Hearth Shell. This is the record of what
it does, so the behaviour is written down and not remembered.

## Keys

| key | what it does |
| --- | --- |
| Tab | complete a command name; with nothing typed, move to the next window |
| Up / Down | walk the history of the last 8 commands |
| Enter | run the line |
| Backspace | delete a character |

Tab on a prefix that matches one command completes it and adds a space. A prefix that matches
several lists them and leaves the line as it was, so nothing typed is ever lost.

## Commands

`help` prints every command with a one-line summary; `help <command>` explains one. The list is
kept in a single table in `kernel/gui/shell.c`, and the same table is what Tab completes from,
so a new command is one row and nothing else.

- files and folders: `ls`, `cd`, `pwd`, `cat`, `write <file> <text>`, `mkdir <path>`
- opening things: `open <path>`, `files`, `settings`
- the look: `theme [name]`, `glass [on|off]`, `anim [on|off]`
- games: `mines`, `snake`, `lights`
- the system: `ver`, `ntver [name]`, `dlls`, `resolve <dll> <function>`, `pe <file>`,
  `exe [file]`, `icons`, `mem`, `date`, `theme [name]`
- windows: `win`, `focus <n>`, `close <n>`
- this session: `history`, `which <command>`, `echo`, `msgbox`, `cls`

## Errors

Every failure names its command and says what was wrong, in the window and, where it matters,
in a dialog: `write: no such folder: /Home/logs`, `theme: no such theme. Try Ember, Luna or
Graphite.` An unknown command suggests the command it is a prefix of, and points at `help`.

## The driver commands (0.5.15-m5)

| command | what it does |
| --- | --- |
| `pci` | every device on the bus: address, vendor:device, class, IRQ, BAR0 |
| `drivers` | the driver files in /System/Drivers with their keys, what bound to what, and what each driver found; also the modules this kernel carries |
| `driver install <file>` | parse a file, refuse it if it names a module the kernel does not have, write it to /System/Drivers, rebind |
| `driver remove <name>` | unlink that driver's file and rebind |
| `display` | the display driver, its mode, the firmware's mode, whether it can set modes |
| `display mode <WxH>` | write the mode into the display driver's file; it applies at the next boot, because the desktop's surface is built once |

## The shell language (0.5.18-m5)

`shell_exec` is the front end and `exec_one` runs one command. The front end understands:

| syntax | meaning |
| --- | --- |
| `a \| b` | the first command's output becomes the second's input (`wc`, `grep` read it) |
| `cmd > file`, `cmd >> file` | write or append the output to a file; a bad path names the command |
| `$NAME` | a variable, set with `set NAME value`; an unset one expands to nothing |
| `alias x=y` | `x` runs `y`; `source <file>` runs a file of command lines |
| `wc`, `grep <text>` | count lines, words and bytes; keep lines containing the text |

Each nesting level has its own capture buffer of 8192 bytes. Output past that is cut and the
command says so; it is never silently dropped. `peimports` is a host-test command only.

## Personality, 3D, network and sound commands

| command | what it does | how far it goes |
| --- | --- | --- |
| `personality [name]` | win32 (default), win32-7 or winxp: the Windows the DLL layer answers for | host-tested; `resolve` says why a call was refused |
| `gl [pause]` | opens the software rasteriser: a turning, depth-tested cube | host-tested and host-rendered; not booted |
| `ping <ip>` | ARP then ICMP echo through the netstack | host build: a SIMULATED peer at 10.0.2.2 (the output says so). On the machine: prints `unsupported` because there is no transmit or receive ring for the e1000 or 8139 |
| `beep [hz]` | renders 50 ms of a sine and reports its peak and cycle count | the samples are real and tested; playing them is `unsupported` (no stream path in the audio driver) |

The packet layer (`kernel/drivers/netstack.c`) and the tone generator (`kernel/drivers/pcm.c`) are
pure code with their own tests (`tests/test_netstack.c`, 61 checks: RFC 1071 checksum, exact ARP
bytes, every byte of an echo frame covered by a checksum, a ping against a simulated peer that can
stay silent, corrupt replies, answer with the wrong id or refuse the send, and a 440 Hz tone against
an independent series). What is missing is the driver half: rings, DMA and interrupts.

`exe [file]` runs a windowed PE in ring 0 (not isolated), in the same personality the host test bed uses; click and type in its window afterwards. `smoke` runs the self-test including that program.

`exe3 [file]` runs the same program in its own Cup, ring 3, with every system call going through a
stub that the kernel dispatches (`0x10000 + 1 + binding index`). A bad write from the program is
refused at the gate and the program is killed; the kernel keeps running. It is batch mode: the
window shows the last frame the program painted, and input typed after it returns does not reach
it. Two programs in the image prove the containment:

| command | what it does |
| --- | --- |
| `exe3 /Apps/fault-low.exe` | writes one byte to 0x1000 (below the image) then ExitProcess(99) |
| `exe3 /Apps/fault-kernel.exe` | writes one byte to 0x200000 (the kernel's text) then ExitProcess(99) |
| `exe3 /Apps/glcube.exe` | a real OpenGL program: opens its window and draws a turning cube through opengl32.dll |
| `exe3` | the default, `/Apps/notepad.exe` |

`exe3 /Apps/glcube.exe` is the graphics one: the program imports opengl32.dll, and every call goes
through the gate to the kernel's own GL 1.1 subset (`kernel/gpu/glapi.c`) over the software
rasteriser. Depth testing, the matrix stacks and smooth shading are real; textures, lighting,
blending and display lists are not there at all, so a program that needs them will not load. A real
Windows program also calls gdi32 `ChoosePixelFormat`/`SetPixelFormat` before `wglCreateContext`,
which this build does not bind yet: glcube skips them, a real one would stop there.

Expected on the machine: the run reports the fault, the desktop is still alive, and typing in the
shell still works. That last part is the point of the exercise, and it is the one thing no host
test can prove.
