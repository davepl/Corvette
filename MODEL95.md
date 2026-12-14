# Booting NetBSD/i386 11.1 on the IBM PS/2 Model 95

This 486DX-50 with 64 MiB exhibited three failures at different stages.
Each has a separate change. The first occurs before any kernel driver runs.

| Symptom | Change used on this machine |
| --- | --- |
| Reset just after the loader prints the image sizes | Correct the PS/2 memory map buffer in /boot |
| Kernel stops after the isapnp0 message | Disable fdc0 during NetBSD autoconfiguration |
| Repeated target 4 write errors in multi-user startup | Start from a clean clone and use asynchronous transfers on ZuluSCSI |

## Reset before kernel entry

The physical machine showed a valid kernel entry in the ELF header
(0xc0100000) and the expected first nine bytes at physical 0x00100000.
Yet the loader had queued a zero instruction pointer for the far return.
Giving a small probe the correct address let it run at 1 MiB.

The clue is in [getextmemx.c](https://github.com/NetBSD/src/blob/netbsd-11/sys/arch/i386/stand/lib/getextmemx.c)
revision 1.12. Under SUPPORT_PS2 the packed buffer totals 64 bytes.
[IBM's BIOS reference, 2-IN15-34](https://ardent-tool.com/docs/pdf/ps2bios2.pdf#page=126)
specifies at least 66 bytes for INT 15h, AH=C7h. The table description
excludes the two-byte length field from the reported count and gives a
minimum count of 0x42. The [source patch](patches/getextmemx-c7.patch)
therefore reserves 68 bytes. Apply it from the NetBSD source root with
patch -p1 and rebuild the i386 BIOS loader with SUPPORT_PS2 enabled.
Replacing the kernel alone leaves the old loader in place.

In the release binary we tested, the buffer begins at EBP-0x48 and the
saved EBX is at EBP-8. The caller keeps a pointer to the loader's marks
array in EBX across this call. Two extra bytes can change that pointer.
The ELF reader can load the segments and print their sizes while the
handoff code subsequently looks in the wrong place for the entry address
and symbol information. Forcing the entry alone left module loading broken.

### What we reproduced

A QEMU 486 fixture advertised the PS/2 memory map service and supplied
zero-ended C7 replies. Counts below include the length field. The fixture
did not set the saved register or the kernel entry. These register values
are specific to the test build. We did not measure the exact reply size on
the physical PS/2.

| Loader | Bytes returned | Restored EBX | Result |
| --- | ---: | --- | --- |
| Stock | 66 | 0x20000 | Zero entry, reset |
| Stock | 68 | 0 | Zero entry, reset |
| Corrected | 66 or 68 | 0x25998 | Module registered, shell reached with fdc0 disabled |

The working HD4 image used a binary correction to the 86,476-byte loader.
Three instruction displacement bytes moved the buffer and its two reads
to earlier scratch space that was no longer live. This left 88 bytes
before saved EBX. Normal ELF entry selection is intact. A complete loader
rebuilt from the C patch still needs a hardware test.

| /boot | SHA-256 for this build only |
| --- | --- |
| Original | `def0c34324add806788e209659d6232ce9419cbabbd4075693df92ca11823a84` |
| HD4 | `e9ce8564e9598b389b00e99fc90be77d22546a3aa844e263b02d9b92cc23db22` |

## Hang during device configuration

With IRQ6 configured for level triggering, QEMU reproduced a stall at the
same last console line. The floppy controller left an interrupt pending
after reset. Reading all four Sense Interrupt Status results cleared IRQ6
at both reset sites and let the guest proceed. This supports a diagnosis
for this machine. The physical IRQ line was not traced.

[boot.cfg](image/boot.cfg) uses `userconf disable fdc0` for all three
kernel choices. This makes the floppy unavailable to NetBSD for that boot.
It leaves the drive usable by IBM System Programs and DOS. A general
floppy driver fix needs separate testing.

## Write errors after mounting root

With a ZuluSCSI RP2040 running firmware 25.05.01, logs recorded repeated
10 MB/s synchronous negotiations. The console showed SCB 0x1c82, status
00/0c, error 01/24 and a full 16384-byte residual at different disk blocks.
Keep a clean image off the card. Treat any clone that saw failed filesystem
writes as suspect.

For the successful retry we used a clean HD4 image and the setting in
[zuluscsi.ini.example](image/zuluscsi.ini.example). With the machine off,
merge the setting into the existing [SCSI] section of zuluscsi.ini at the
root of the SD card, outside HD4.img. If there is no configuration file,
copy the example as zuluscsi.ini. Preserve other settings.
[MaxSyncSpeed = 0](https://github.com/ZuluSCSI/ZuluSCSI-firmware/blob/main/zuluscsi.ini)
disables synchronous negotiation for the board's emulated targets.
This can reduce throughput. The experiment did not isolate a fault in
the controller, cabling, target firmware or driver.

The physical machine reached multi-user startup. Follow the
[write and cold verification procedure](README.md#image-and-test-procedure)
on a disposable clone before relying on the read/write path.
