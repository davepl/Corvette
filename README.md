# Corvette for NetBSD/i386

An experimental SCSIPI host adapter driver for the IBM Micro Channel SCSI-2
Fast/Wide Adapter/A, ID 0x8efc. The HD4 read/write profile reached multi-user
startup on an IBM PS/2 Model 95 with a ZuluSCSI RP2040 in asynchronous mode.
Hardware write qualification is still open. Use a disposable copy of the disk.

Read the [Model 95 boot notes](MODEL95.md) before installing. They cover the
i386 loader reset, the floppy controller hang and the separate SCSI write
errors. See [HANDOFF.md](HANDOFF.md) for test coverage and remaining work.

## Design

The driver takes ownership of an idle adapter, reads POS configuration, removes
firmware logical device assignments and binds target IDs to like-numbered
logical devices. It uses locate mode and one SCSIPI opening. A permanently
mapped DMA buffer below 16 MiB holds the SCB, termination status and payload.
No caller page remains exposed to the adapter after an error. The preferred
64 KiB allocation fits 127 sectors per command. Smaller 32 KiB and 16 KiB
payloads are tried if allocation fails. Polling consumes CPU. This is a
deliberate first implementation for a single-processor 486.

READ and WRITE CDBs of 6, 10, 12 and 16 bytes are checked against the reported
capacity and buffer size before the first SCB. Ordinary transfers use short
SCBs. DPO or FUA requests use long SCBs carrying a 10-byte CDB for each chunk.
SYNCHRONIZE CACHE(10) goes to the target. An unsuccessful flush returns an
error. CHECK CONDITION goes back to SCSIPI for REQUEST SENSE. A timeout or
unmatched completion disables bus mastering and quarantines the buffer.
Completed chunks may already be on disk when a later chunk fails.

Scope is fixed disks with 512-byte sectors, LUN 0, narrow IDs, single bus,
host ID 0–7 and capacity below the READ CAPACITY(10) sentinel. There is no
support for independent buses, CD-ROM, general CDB pass-through, tagged I/O,
runtime unload or controller recovery after an ambiguous completion.

## Build

On native NetBSD/i386 with the matching kernel sources at /usr/src/sys, use a
clean checkout for each build profile.

    make HD4=yes
    nm -u ibmsc.kmod

HD4 restricts attachment to the first MCA slot, adapter ID 7, target 4, LUN 0
and exactly 8,388,608 sectors. This does not identify a particular SD card.
The general build uses plain make and exposes eligible disks at all supported
IDs other than the host. Do not install that build over an unverified system.
Load the chosen module in the boot loader before hardware autoconfiguration.

For in-tree review, copy ibmsc.c and ibmscreg.h to sys/dev/mca and ibmsc.4 to
share/man/man4 in a clean netbsd-11 tree. Apply patches/in-tree.patch from
the source root and rebuild the i386 LEGACY kernel. Do not preload a second
copy of the driver. The independent getextmemx-c7.patch addresses PS/2 BIOS
memory-map buffer sizing in the loader and can be reviewed separately.

## Image and test procedure

The public repository contains no disk images, installed OS or credentials.
image/install.sh expects a separate, mounted, disposable clone of the earlier
read-only HD4 image with its repaired loader, original module, uncompressed
LEGACY kernel and valid CHECK manifest. Run it on the builder only.
It does not rebuild /boot or change the ZuluSCSI SD card. For the tested
setup, merge [the asynchronous setting](image/zuluscsi.ini.example) into
zuluscsi.ini on the SD card before allowing writes. It affects all emulated
targets on that board.

    sh image/install.sh /mnt /absolute/path/to/ibmsc.kmod

Unmount and run a read-only filesystem check before export. The first menu item
boots single-user with read/write support and a read-only root. Option 2
permits multi-user startup and filesystem writes. Option 3 loads the earlier
read-only driver. All three disable fdc0 on this PS/2.

Boot option 1 on a sacrificial copy. Press Return for /bin/sh. Run one phase at
a time and inspect the console for errors. The write phase checks the expected
controller path and manifest, remounts root writable and copies the kernel into
a new directory. It refuses to overwrite a previous test. After a clean halt
and full power cycle, use option 1 again for the verify phase.

    sh /cvcheck write

    sh /cvcheck verify

The comparison tests persistence through a normal shutdown. It does not
establish power-loss safety. See [tests](tests/README.md) for software tests.

## Interface references

* IBM SCSI adapter technical reference, subsystem control blocks and termination status.
* [Linux ibmmca.c at v2.6.31](https://github.com/torvalds/linux/blob/v2.6.31/drivers/scsi/ibmmca.c) for comparison of hardware command encodings and controller behavior.
* [NetBSD SCSIPI](https://github.com/NetBSD/src/tree/netbsd-11/sys/dev/scsipi) and [Micro Channel](https://github.com/NetBSD/src/tree/netbsd-11/sys/dev/mca) sources.

Original code is under the BSD 2-Clause license. The changesets include context
from NetBSD sources under the corresponding source files' original terms.
