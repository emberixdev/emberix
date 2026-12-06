# Storage: sectors, partitions, filesystems

Written against `0.5.27-m5` plus the step-5 work in the tree. This is the plan for the filesystem
track the user asked for on 6 December, and the record of what has landed as it lands.

## What exists

`kernel/block/` (new) and nothing else. There is no ATA driver, no partition table parser and no
on-disk filesystem: `kernel/fs/vfs.c` is the RAM tree `sysgen` builds at boot, and `vfs.h` says so
in its own header comment. PCI enumeration can already see IDE and SATA controllers and name them,
and `inb`/`outb` are in `arch/x86_64/cpu.h`, which is what an ATA PIO driver needs.

## The order, and why

| step | what | proven by |
| --- | --- | --- |
| A | the block seam (`kernel/block/block.h`) | `tests/test_block.c`, 32 checks |
| B | ATA PIO, polled, fail-soft, plus a `disk` shell command | host logic tests; the device itself only when the user boots it |
| C | MBR partition table, GPT detected and refused | images with real tables made by `sgdisk`/`fdisk` |
| D | FAT12/16/32 read | images made by `mkfs.fat`, populated by `mcopy` |
| E | FAT write, in two halves | our writes checked by `fsck.fat` and read back by `mcopy` |
| F | NTFS read-only | images made by `mkntfs`, filled by `ntfscp`, compared with `ntfsls`/`ntfscat` |

Step A is the seam the rest sits on: a filesystem asks a `struct block_dev` for sectors and never
touches a controller. That is what lets the FAT and NTFS code be proven against real images on a
box with no QEMU and no hardware.

## The rules this track keeps

- **Real images, not synthetic structures.** Every volume is made by a third-party tool and read
  back by a different third-party tool, so our reader cannot agree with our own writer.
- **Nothing counts unless a test reaches it.** A filesystem function with no image behind it is
  not done, and the docs say which ones are in that state.
- **Fail soft at boot.** A storage probe runs after the existing drivers, is bounded in time, and
  a missing disk, an unreadable table, a GPT disk or a corrupt volume is one line on the console,
  never a hang and never a mount.
- **Refuse rather than guess.** NTFS compressed, encrypted and `$ATTRIBUTE_LIST` files print "not
  supported" instead of returning bytes. Nothing writes NTFS, ever.

## QEMU, with a second disk

The boot image has no partition table: `stage1` is sector 0 and the kernel sits at LBA 17. So a
filesystem cannot live on the boot image as it stands, and the way to see one is a second disk.

**Keep whatever boot argument already works and add one line.** The ATA probe looks at all four
positions (primary and secondary, master and slave), so the disk can go anywhere that is not the
boot disk:

```
-drive file=fat16.img,format=raw,if=ide,index=1
```

That is the primary slave. `index=0` is the primary master, `index=2` and `index=3` are the
secondary pair; any of the three free positions is found. Any image made by `mkfs.fat` works
there, FAT12, FAT16 or FAT32, and an NTFS volume goes in the same place: nothing about the driver
differs, only what the volume holds.

A whole command line, for the case where the image is booted as a hard disk rather than a floppy:

```
qemu-system-x86_64 -m 512 \
  -drive file=emberix-bios.img,format=raw,if=ide,index=0 \
  -drive file=fat16.img,format=raw,if=ide,index=1 \
  -serial stdio
```

**Not run here.** There is no QEMU on the build machine, so this line is written from QEMU's
`-drive` syntax and from what the driver does, not from a boot. If the existing boot argument
uses `-fda` or `if=floppy`, keep it and add only the second `-drive`: that changes nothing about
how the system boots.

On the desktop, `disk` in the shell lists what the probe found, prints the first 16 bytes of
sector 0 of each disk, and says whether it ends `55 aa`. The model string and the sector count
come from the drive's own IDENTIFY, so a wrong answer there means the ports are being read
wrongly, and an empty answer means the probe found nothing.

## Status

- A: **landed**. `blk_register`, `blk_find`, `blk_at`, `blk_count`, and the bounds-checked
  `blk_read`/`blk_write` that refuse a transfer running off the end of a device or a write to a
  read-only one. `tests/test_block.c` is 32 checks over a memory-backed device, which is the same
  interface the ATA driver will register behind.
- B: **landed**, host-tested only. `kernel/drivers/ata.c` probes both buses, primary and
  secondary, master and slave: SRST reset, IDENTIFY, an ATAPI signature refused rather than read
  as a disk, then LBA28 reads and writes with 400 ns settles and a bounded poll on every wait.
  Each disk becomes a block device (`hd0`..`hd3`). `tests/test_ata.c` is 27 checks against a
  model of the controller: a disk found on the primary master and read back byte for byte, a
  two-sector transfer, a write landing where the drive would put it, an ATAPI device refused, a
  disk on the secondary slave found, and a drive that never clears BSY given up on instead of
  hanging. **What it cannot prove: that a real drive answers the same way. That needs the user to
  boot it.**
  The probe runs at the start of `bringup_drivers`, before the PCI check, because ATA PIO is
  port-based and still finds a disk on a machine whose PCI probe gave up. No disk is one `[skip]`
  line and the boot carries on.
- C: **landed**, host-tested. `kernel/block/part.c` reads sector 0, checks the `55 aa`
  signature, walks the four primary entries, and registers each usable one as its own block
  device (`hd0p1` and so on) whose reads and writes are offset onto the parent, with the
  partition's own bounds checked before the parent sees anything. A GPT disk is detected by the
  protective `0xEE` entry and refused. An entry that starts at zero or runs past the end of the
  disk is skipped rather than followed.
  `tests/test_part.c` is 40 checks against **real sector 0s**: the MBR of an 8 MiB image `sfdisk`
  labelled `dos` with a type 6 partition at LBA 2048 and a type 7 at 4096, and the protective MBR
  of a GPT disk `sgdisk` created. The fixtures are byte for byte what those tools wrote
  (`tests/images/mbr-dos.bin`, `mbr-gpt.bin`), so the parser is checked against a table it did
  not make. Extended partitions are not parsed yet; the type bytes are recognised and named, and
  a partition behind one is not followed.
- D: **FAT12, FAT16 and FAT32 read, landed**, host-tested. `kernel/fs/fat.c` parses the boot
  sector, walks cluster chains at all three FAT widths, reads directory entries including long
  names, and reads file contents. What it refuses, with a reason rather than bytes: a sector size
  other than 512, a cluster size that is not a power of two or is over 64 sectors, more than two
  FATs, a volume larger than the disk that holds it, and a FAT32 volume that claims a fixed root.
  A chain that loops, points outside the volume, or runs into a free or bad cluster stops the read
  instead of being followed.
  `tests/test_fat.c` is 126 checks over three volumes made on this machine by `mkfs.fat` and
  populated by `mcopy`: a 1.44 MB FAT12 floppy, a 16 MB FAT16 volume, a 64 MB FAT32 volume
  (`tests/images/fat12-floppy.img`, `fat16-16mb.img`, `fat32-64mb.img`). Each holds a long name, a
  subdirectory two levels down, and `BIG.BIN`, whose chain jumps on the FAT12 and FAT16 volumes
  because a file was written, deleted, and a bigger one filled the hole. Every file's bytes are
  compared against an FNV-1a hash taken from the host file by a separate program, not just its
  size. The FAT32 fixture's `BIG.BIN` came out contiguous: `mcopy` allocates a whole run when the
  volume has the space, so that volume proves the 28-bit entries, the cluster-resident root and
  the high half of the first-cluster field, not fragmentation.
  No writer yet, and no `mount` in the shell: the reader is reachable from tests only until the
  VFS gets a mount point.
- E and F: not started.

## Mounting a volume

`mount <disk> <folder>` puts a FAT volume on a folder in the system tree, and the tree's own calls
(`ls`, `cd`, `cat`) then read it. It is read-only, and it says so. A directory's children are read
from the volume the first time someone looks inside it, so a volume with more entries than the node
table holds shows what fits rather than failing.

    disk                    what the ATA probe found, sector 0 of each, and its partition table
    mount hd1 /Disk         mount a whole disk (a floppy image from mkfs.fat has no partition table)
    mount hd0p1 /Disk       mount a partition, when the disk has a partition table
    ls /Disk                the volume's root directory
    cat /Disk/somefile.txt  a file's bytes, read through the cluster chain
    mount                   what is mounted, and what each volume is

The driver names disks in the order the probe finds them: `hd0` is the first disk found, `hd1` the
next. With two `-drive ...,if=ide` lines the second disk is `hd1`. `disk` prints the same names the
mount command takes.

Nothing here writes to a volume, and there is no unmount: a mount lasts until the machine stops.
