# Software verification

Run the portable model from this directory using a C11 compiler.

    sh run.sh
    CC=clang CFLAGS="-fsanitize=address,undefined" sh run.sh

The device model consumes literal SCB byte offsets and command encodings.
For each build profile it covers four CDB sizes, block counts 1 through 256,
three buffer sizes, injected faults and flag and address checks. MAXPHYS in
this test is deliberately large enough for the 256-sector six-byte CDB case.

The second test is a **disposable NetBSD/i386 VM only** pseudo-device.
Build with make in this directory, then load ./cvtest.kmod with modload.
Use an IDE boot disk, no physical passthrough and no other sd devices.
Wait for the 8 MiB CVTEST VOLATILE RAMDISK at target 4 on cvtest0. It uses
the real kernel's SCSIPI stack and the driver's transfer function. Only the
controller and media are simulated. Reboot to remove the test module.

For the FFS integration test, verify that the only sd disk is the volatile
test device. On that device alone, create an FFSv1 filesystem, mount it,
copy 4 MiB from a known file, sync and unmount. Run fsck_ffs -fn, remount
read-only and use cmp against the source. Look for the cvtest sync counters
in dmesg. Do not run this formatting test on physical hardware.
