<p align="center"><img src="media/mark/mark-512-wave.png" width="160" alt="Emberix mark: a waving checkered flag with EMBER on a pale band"></p>

# Emberix

An x86-64 operating system kernel written from scratch in C. It has its own boot path (UEFI
and legacy BIOS), a window manager with an Aero-style glass desktop, a Win32 compatibility
layer, a software OpenGL, a shell, a scripting language, and a TCP/IP network stack.

Mascot: **Ember**, an orange tabby. Design idea: *route, don't emulate*. The kernel has one
small interface (**Spark**), and each kind of program runs in a **Cup** whose view of the
system is described by a **Shape**.

## Read this first: what has and has not been booted

**The current version, 0.5.28-m5, is host-tested only. It has not been booted, in an emulator
or on hardware.** The build sandbox it is written in has no QEMU, so the project owner boots
builds separately and reports back.

- **Booted under QEMU:** 0.3.0-m3, 0.4.0-m4, 0.4.1-m4, 0.4.5-m4 and 0.5.7-m5.
- **0.5.7-m5 reached the desktop**, which looked right, but **the mouse did not work**. That
  is the last build known to have booted.
- **Not booted:** everything after 0.5.7, including 0.5.25-m5, 0.5.26-m5, 0.5.27-m5, 0.5.28-m5 and the current tree. The
  features listed below as working were added after that boot, and are proven only by host tests.
- The host tests are real: `make test` runs 68 test binaries, all passing.
- The screenshots below are rendered by the host test code, not captured from a running machine.
- If you boot it and something fails, that is expected news. Please open an issue with the
  serial output.

## What works today (host-tested)

- **Aero desktop and window manager.** Glass window frames over a live blurred backdrop, a
  taskbar and side panel on the same blur, a start menu, five themes (Luna, Ember, Graphite,
  Slate, Paper), a settings window, and Windows-style controls.
- **Win32 programs.** A PE loader runs small Windows programs. They can run in ring 3 inside
  their own Cup with fault containment (a bad write is meant to kill the Cup, not the kernel).
  The Win32 ring 3 path is proven on the host as policy only, and has not run on a CPU.
- **opengl32.dll as a native library.** 34 OpenGL 1.1 entry points over a software rasteriser,
  with textures (nearest filtering), lighting and blending.
- **A Vulkan shape.** Pipelines, a descriptor set, a command buffer, a fence and a swapchain
  over the same rasteriser.
- **The shell (Hearth).** Pipes, redirection (`>`, `>>`), variables, aliases, scripts, history
  and tab completion. See `docs/SHELL.md`.
- **Cinder**, a small scripting language with a compiler and VM. See `docs/LANGUAGE.md`.
- **Network stack.** ARP, IPv4, UDP, DHCP, DNS, TCP and HTTP/1.0, with an e1000 driver, and
  `wget` that writes the download to disk and prints the md5 of the file that landed. The
  stack is proven against a scripted server on a simulated link (`tests/test_netstack.c`).
  On the host build `wget` reports that there is no card, as the screenshot shows.

## What is not done

- **Win32 coverage is tiny.** 51 of the 520 Windows functions that Firefox 2.0.0.20 imports are bound
  (`docs/FIREFOX-GAP.md`). Programs are notepad-class: no relocations, no TLS directory, and a
  128 KiB size limit.
- **No TLS**, so `https` is refused by name. No IPv6.
- **The system tree is still in memory.** It is a RAM tree of 96 nodes, 20 of them
  user-written files of up to 10 KiB each, and nothing survives a reboot.
- **Storage is new and host-tested only.** A block layer, an ATA PIO driver, MBR partition
  parsing (GPT is refused, not misparsed) and a read-only FAT12/16/32 driver exist, with mount
  so a volume appears in the system tree. They are proven on the host against real images made
  by `mkfs.fat` and `mtools` (a FAT12 floppy, a 16 MB FAT16 and a 64 MB FAT32). No disk has been
  mounted on real hardware, there is no FAT write support, and NTFS is not started. See
  `docs/STORAGE.md`.
- The 1 MiB `wget` acceptance download has not been run, and no transfer long enough to move
  the TCP window has been tested (the host test body is 200 bytes).
- No SMP, no audio playback, no GL mipmaps or linear filtering.
- Details and the full running record are in `docs/STATUS.md`.

## Screenshots

All six are rendered on the host by the Emberix desktop code from the 0.5.27-m5 tree. None of them is captured from a booted machine, and nothing here has been booted.

![Desktop](docs/screenshots/desktop.png)

The desktop with the Emberix mark on the wallpaper, rendered on the host and not booted.

![Start menu](docs/screenshots/start-menu.png)

The desktop with Hearth Shell, a file list and an image viewer open and the Start menu showing, rendered on the host and not booted.

![Hearth shell](docs/screenshots/hearth-shell.png)

A shell session using a pipe into `wc`, redirects, a variable, an alias, a sourced script and a look at a DLL, rendered on the host and not booted.

![Files](docs/screenshots/files.png)

The Files window on /System/Libraries listing test.dll, kernel32.dll and user32.dll, rendered on the host and not booted.

![Minesweeper](docs/screenshots/minesweeper.png)

Minesweeper part-way through a game, driven through the mouse input path of the host test code, rendered on the host and not booted.

![About Emberix](docs/screenshots/about.png)

The About Emberix panel with the mark, rendered on the host and not booted.

## The mark

A checkered flag with EMBER on a pale band. There is no flame in it. The header uses the waving
version; the flat version is used at small sizes. See `docs/BRAND.md`. The word is EMBER wherever
it fits, and EMBR or EMR only where the space cannot take the full word. It never shrinks to fit.

The mark also sits on the desktop wallpaper. It is drawn by the same code that renders the mark assets, not blitted from a plate, so it flutters at any desktop size and picks up its ink from whatever wallpaper is behind it.

| size | word | files in `media/mark/` |
| --- | --- | --- |
| 256 px and 512 px | EMBER | `mark-256.png`, `mark-512.png` (flat), `mark-256-wave.png`, `mark-512-wave.png` (waving) |
| 48 px | EMBR | `mark-48.png` |
| 32 px and 16 px | EMR | `mark-32.png`, `mark-16.png` |

`social-preview.png` (1280x640) in the repository root is the card for the GitHub repository settings.

## Build and run

Needs gcc, binutils, GNU make and Python 3. Running needs `qemu-system-x86_64`.

```sh
make            # kernel, UEFI loader and BIOS disk image
make test       # C host tests under ASan/UBSan, the Lua suite, determinism checks
make run-bios   # boot the BIOS image under QEMU
make run        # boot the UEFI path (needs OVMF; or OVMF=/path/OVMF.fd)
```

`make run-bios` runs this, which is the command to use with the release image too:

```sh
qemu-system-x86_64 -drive format=raw,file=emberix-0.5.28-m5.img -m 256M -serial stdio -no-reboot -display gtk
```

The image is a raw 1 MiB disk image. Everything also prints to the serial port.
On a non-x86 host, pass a cross compiler: `make CC=x86_64-elf-gcc LD=x86_64-elf-ld OBJCOPY=x86_64-elf-objcopy`.

## Layout

```
boot/uefi/         UEFI loader (C)         boot/bios/   MBR and stage 2 (assembly)
include/emberix/   boot protocol, types, generated Spark ids
kernel/            arch/x86_64, core, mm, time, route, fs, gui, gpu, drivers, cinder
core/lua/          shared core Lua: shapes, API maps, system scripts
tools/             build-time generators and compilers (Python)
tests/             host C tests and the Lua suite
user/              the first program that runs in a Cup
media/             wallpapers
docs/              design and status notes (start with STATUS.md and BOOT.md)
docs/screenshots/  the images above
```

## License

Apache 2.0, see `LICENSE`. Third-party notes: `docs/THIRD_PARTY.md`.
