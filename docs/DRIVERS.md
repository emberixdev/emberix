# Drivers (0.5.15-m5)

The driver layer, in the order the boot goes through it: the PCI bus, the driver files, the
modules they name, and the one device whose driver can change something visible - the display.

Everything here was traced on the host with fake cards. Nothing here has been booted: there is no
QEMU in the build sandbox, so the boot-time path is written to be safe on a machine that answers
nothing, and the person booting it is the one who sees whether a real card answers.

## 1. The bus

`kernel/core/pci.c` reads configuration space the only way PCI 2.x allows: the address register at
0xCF8, the data register at 0xCFC. `pci_enumerate()` walks the first two buses, every slot, and
function 0 of each slot first so the header type says whether functions 1..7 exist. It keeps 32
devices (vendor, device, class, revision, subsystem, IRQ and six BARs).

Two rules make it safe:

* A machine with no host bridge answers `0xFFFFFFFF` on the port. That is checked before anything
  else, and the enumeration then reports "no bus" instead of inventing devices.
* The walk is bounded by `PCI_MAX_BUSES` (2) and `PCI_MAX_DEVICES` (32). A machine with more
  devices than the table holds sets `truncated` and the boot says so.

`pci_bar_mmio()` masks a BAR's type bits and returns 0 for an I/O BAR or an empty one, so a caller
cannot mistake a port number for an address.

## 2. The driver files

`/System/Drivers/*.inf`, written at boot by the system generator and editable afterwards. The
format is Windows' INF cut down to what this system uses: sections in brackets, `key=value`,
`;` and `#` comments.

```
; QEMU's standard VGA adapter.
[driver]
name=display-bochs
module=display_bochs
vendor=0x1234
device=0x1111
order=10
mode=1024x768        ; optional: the mode this driver asks for at boot
```

| key | meaning |
| --- | --- |
| `name` | the driver's name, what `driver remove` takes |
| `module` | the compiled-in module that implements it (see below) |
| `vendor`, `device` | the PCI ids; both `0xFFFF` means "any" |
| `class` | `class<<8 | subclass`, e.g. `0x0300` for a display; `0xFFFF` means "any" |
| `order` | lower binds first when two files match a device equally well |
| `mode` | display only: the mode to ask for at boot, `WxH` |

Matching (`inf_match`): a file that names the exact vendor and device beats one that matches only
the class, whatever the orders say. Between equals, the lower `order` wins. This is what keeps the
generic display driver from taking the QEMU adapter away from the driver that can actually set a
mode on it.

The parser does not trust its input. Every field has a maximum length; a value that does not fit
is refused rather than truncated (a driver silently renamed would be worse than one refused); the
number of drivers is capped; a bad line is counted and skipped; and the error list is shown in the
boot log and by `drivers`. `tests/test_inf.c` feeds it CRLF, no trailing newline, unknown keys,
over-long names, numbers past 16 bits, 40 drivers in one file, and a buffer too small to format.

### What a file cannot do

`module=` must name a module the kernel was built with:

```
display_bochs   display_generic   net_e1000   net_rtl8139   audio_ac97   audio_hda
```

A file that names anything else parses, and binding refuses that device by name in the log
("no such module in the kernel"). **Loading a third-party binary driver into the kernel is not
implemented.** The INF is the declaration and the configuration; the code is compiled in.

## 3. The manager

`drvmgr_reload()` enumerates the bus, reads the directory, and binds: for each device it finds the
best file, runs the module, and records one line - device, driver, module, and what the driver
found. `drvmgr_reload_bus()` is the same with a bus the caller supplies, which is how the host
tests drive the whole chain; `drvmgr_use_io()` puts fake ports behind the drivers for the same
reason. The kernel calls neither.

Boot output on a QEMU machine with an e1000 and no sound card should read like:

```
[ ok ] PCI: 6 devices on 2 buses
[ ok ] Drivers: 6 files read from /System/Drivers, 2 devices bound
       00:02.0 1234:1111 display controller -> display-bochs (display_bochs): bochs-vbe
       00:03.0 8086:100e network controller -> net-e1000 (net_e1000): MAC read, packet path started by net_start
       display: bochs-vbe, 800x600 32 bpp at 0xfd000000, can set modes
       network: e1000 MAC read, packet path started by net_start
```

That is the expected output, not an observed one: this build has not been booted.

## 4. The display

`kernel/drivers/display.c`. Three states:

* **bochs-vbe** - the card answers the Bochs VBE extensions at 0x1CE/0x1CF. Register 0 is the
  version (0xB0C0..0xB0C5), 1 and 2 are X and Y resolution, 3 is bits per pixel, 4 is the enable
  register (`0x01` enabled, `0x40` linear framebuffer, `0x80` do not clear memory). This is what
  QEMU's standard VGA adapter and the bochs-display implement, and it is the only family this
  build can set a mode on.
* **generic-vga** - anything else. The firmware's mode is kept exactly as it is, and the driver
  says it cannot set modes.
* **none** - no framebuffer at all (a serial-only boot).

Setting a mode disables the extensions, writes X, Y, 32 bpp, virtual size and offsets, enables
with the linear framebuffer, and **reads the mode back**. A card that refused the numbers, or that
never says enabled, leaves `d->cur` exactly as it was and the call returns false.

### Changing the resolution

`display mode 1024x768` writes `mode=1024x768` into the display driver's own file. The desktop's
surface is built once at boot, so a running desktop cannot change size under itself: the new mode
takes effect at the **next boot**, and the shell says so. At boot, `bringup_drivers()` asks for the
mode before the desktop starts, re-initialises the framebuffer console at the new size, clears the
screen and prints a fresh header (the lines before it are in the serial log).

Sizes are limited to 320..1920 by 200..1200 and 32 bpp, which is what this renderer can actually
draw into.

### The T460's Intel HD 520

Not supported, and not started. A modesetting driver for that chip needs Intel's public register
documentation for that generation, a DPLL and pipe/plane programming sequence, and a machine to
test on; none of that exists here. The machine falls back to generic-vga: it boots at whatever mode
the firmware left, and nothing pretends otherwise. There is no 3D acceleration on any card.

## 5. Network

`kernel/drivers/net.c`, the two cards QEMU emulates by default:

* **e1000** (Intel 82540EM, 8086:100e): memory BAR, reset through CTRL bit 26 with a bounded poll,
  MAC from RAL0/RAH0, link state from STATUS bit 1.
* **rtl8139** (10ec:8139): I/O BAR, software reset through the command register, MAC from IDR0..5.

What is **not** here, and is said in every log line these drivers produce: no transmit or receive
ring, no interrupt handler, no protocol stack above ARP and ICMP echo. Nothing in this build sends or
receives a packet. `net_probe()` initialises the card and reads its identity; that is all.

## 6. Audio

`kernel/drivers/audio.c`:

* **ac97** (8086:2415): cold reset through the bus-master GLOB_CNT register, then the codec's
  vendor and device id from the mixer's 0x7C/0x7E registers.
* **hda** (8086:2668): controller reset through GCTL bit 0 with a bounded poll, then STATESTS to
  count the codecs that answered.

There is no PCM path: no stream descriptors, no buffers, no mixer settings, so nothing plays.
The note the driver leaves says "no PCM path yet" for that reason.

## 7. Shell

| command | what it does |
| --- | --- |
| `pci` | every device, by address, ids, class and BAR0 |
| `drivers` | the files, their keys, what bound, what each driver found, the modules the kernel carries |
| `driver install <file>` | parse a file, refuse it if it names a module the kernel lacks, write it to /System/Drivers, rebind |
| `driver remove <name>` | unlink that driver's file and rebind |
| `display` | the display driver, its mode, the firmware's mode, whether it can set modes |
| `display mode <WxH>` | write the mode into the display driver's file, for the next boot |

## 8. Tests

| test | what it holds down |
| --- | --- |
| `test_pci` | a fake config space: no host bridge, four devices, multifunction headers, a full table, NULL io |
| `test_inf` | the parser and the match rule, including the hostile cases above, and a format/parse round trip |
| `test_display` | a fake Bochs card: probe, set a mode, refuse a mode, read-back failure, out-of-range sizes, mode text |
| `test_net` | fake e1000 registers and fake 8139 ports: reset, MAC, link, a stuck reset, a missing BAR, a foreign card |
| `test_drvmgr` | the whole chain: bus -> INF file -> module -> fake card -> bind records, plus install, remove and a mode change end to end |
| `test_sysgen` | the six driver files are written into the tree and parse as INFs |
| `test_e2e` | a click in a Minesweeper window uncovers the cell under the pointer |

## 9. What is not done

* No binary driver loading, as above.
* No virtio-gpu, no virtio anything.
* No Intel/AMD/NVIDIA modesetting; the T460's iGPU is documented, not driven.
* No packet path and no network stack; no PCM path.
* No interrupts from any of these devices: they are polled at bind time only, and the input
  devices (keyboard, mouse) still run through the PS/2 controller.
* No hotplug, no power management, no DMA beyond what the cards do at reset.
