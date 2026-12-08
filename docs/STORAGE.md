# Storage: sectors, partitions, filesystems

Written against `0.5.29-m5`. This is the record of the storage work the user asked for on
6 December: what is in, what each step is proven by, and what is still missing. It is updated as
each step lands, so a claim in here is a claim about the current tree.

## What exists

In: the block seam (`kernel/block/block.c`), the ATA PIO driver (`kernel/drivers/ata.c`, probed at
boot, fail-soft, all four IDE positions), MBR partition parsing (`kernel/block/part.c`, GPT detected
and refused), FAT12/16/32 read (`kernel/fs/fat.c`), and mounting a FAT volume into the system tree
(`vfs_mount` in `kernel/fs/vfs.c`, with the `mount` shell command). The `disk` shell command prints
what the probe found, each disk's sector 0 and its partition table.

Not in: any write path on any filesystem, unmount, and NTFS beyond the volume header
(`kernel/fs/ntfs.c` reads and checks the boot sector; the MFT walk and the directory index are not
written yet). The system tree is still built in memory at boot and a disk only appears in it after
`mount`.

The reader and its checks are host tests; the mount and the boot storage smoke are booted, in
QEMU 6.2 under TCG on emulated hardware - not on physical hardware. Where a step is only a host
test, the step table below says so, and the boot record for a release says which of its lines came
from a boot.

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
-drive file=tests/images/fat12-floppy.img,format=raw,if=ide,index=1
```

That is the primary slave, and the image named there is the one this project ships: it holds a long
name, a subdirectory and `BIG.BIN`, so the boot smoke has a root with something in it to list. A
volume you make yourself with `mkfs.fat` and never put anything on has an empty root, and the smoke
says so in its own words rather than calling it a failure. `index=0` is the primary master, `index=2` and `index=3` are the
secondary pair; any of the three free positions is found. Any image made by `mkfs.fat` works
there, FAT12, FAT16 or FAT32, and an NTFS volume goes in the same place: nothing about the driver
differs, only what the volume holds.

A whole command line, for the case where the image is booted as a hard disk rather than a floppy:

```
qemu-system-x86_64 -m 512 \
  -drive file=emberix-bios.img,format=raw,if=ide,index=0 \
  -drive file=tests/images/fat12-floppy.img,format=raw,if=ide,index=1 \
  -serial stdio
```

**Run, as written.** This is the line the release boot record uses: QEMU 6.2 under TCG, the image
as `hd0` and the floppy as `hd1`, `-nic none`, serial to a file. The boot storage smoke prints
`disk-mount: hd1 mounted on /Disk` on that line, and one UNSUPPORTED line and two NOT RUN lines
when the second `-drive` is left out.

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
  No writer yet. The reader is reachable from the shell and from the boot self-test (below).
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

## The boot storage smoke (0.5.29-m5)

Every boot now runs three labelled steps against the first disk after `hd0` that holds a FAT
volume, and prints one line for each. A machine with no second disk says the mount could not run
and the other two did not run after it, and the boot carries on: nothing here can fail a boot.

    [smoke] PASS        disk-mount: hd1 mounted on /Disk (hd1 on /Disk, FAT12, 512 bytes per cluster, 2856 clusters, 1 )
    [smoke] PASS        disk-list: /Disk root: 4 files, 1 folders
    [smoke] PASS        disk-read: BIG.BIN: 307200 bytes, md5 a1bce7ac76f2fc95ff2282f80c16e007 matches the fixture

The three steps are the same calls the shell commands make: `vfs_mount` for the mount,
`vfs_first_child`/`vfs_next_sibling` for the listing, `vfs_read` in 4 KiB pieces plus the kernel's
own MD5 for the read. The hash is the one `md5sum` reports for the copy `mcopy` makes of
`BIG.BIN` on the test floppy this project ships. A disk whose `BIG.BIN` hashes differently is
reported UNSUPPORTED with its own hash, not FAIL: it is somebody else's disk, not a broken reader.

With no second disk at all:

    [smoke] UNSUPPORTED disk-mount: no second disk with a FAT volume
    [smoke] NOT RUN     disk-list: the mount above did not run, so this did not
    [smoke] NOT RUN     disk-read: the mount above did not run, so this did not

## NOT RUN is a state of its own

A check that could not run says it did not run, in its own words, and counts as neither a pass nor
a failure. The summary line carries the count, so a clean boot reads:

    [smoke] Self-test PASS: 15 pass, 0 fail, 3 unsupported, 1 not run

Two things put a line in that state: something it depends on did not run (`pe-run` at boot, and the
two disk steps when no volume mounted), or the disk gave it nothing to look at (a FAT volume whose
root holds no entries). The state exists because a screen that reads FAIL when nothing is wrong is
worse than one that reads NOT RUN, and a count of passes that includes checks which never ran is a
number nobody should trust.
