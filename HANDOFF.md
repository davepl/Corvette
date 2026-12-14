# Corvette bring-up handoff

Continue from this checkout. The goal is an upstream-quality NetBSD/i386
driver for the IBM PS/2 Model 95 Corvette. The current code is an experimental
read/write candidate. No upstream submission has been made.

## Evidence so far

* Physical baseline, IBM 486DX-50, 64 MiB, adapter 0x8efc, I/O 0x3540.
  The earlier read-only driver attached as ibmsc0 at mca0, saw the
  ZuluSCSI disk at target 4 LUN 0, mounted sd0a as FFS and passed the
  on-disk checksum manifest in single-user mode. Preserve it for recovery.
* The HD4 read/write module reached multi-user startup on the physical
  machine after restoring the clean image and disabling synchronous SCSI
  on the ZuluSCSI. Previously, 16 KiB writes failed at multiple LBAs.
  A successful boot alone does not verify persistence or isolate the cause.
* Keep the corrected /boot and the fdc0 workaround for this machine.
  [Model 95 boot notes](MODEL95.md) describe the controlled comparisons
  and the distinction between the tested binary and the source patch.
* The native i386 compiler reproduced the old module byte for byte with the
  guest's installed headers supplemented by missing netbsd-11 headers.
  The new module built for both profiles. All HD4 imports resolve against
  the LEGACY kernel. The in-tree config patch passed an apply check only.
* Both host profiles passed the sanitizer tests, 6,144 round trips in total,
  and the portable tests ran under NetBSD. A test-only pseudo-device drove
  an 8 MiB volatile sd disk through NetBSD SCSIPI. FFS creation, a 4 MiB
  file write, sync, unmount, read-only fsck, remount and cmp passed.
  The test adapter reported 178 write commands at the second flush.
* Snapshot boots used a QEMU 486 with 64 MiB, IDE storage and no NIC.
  Both module choices registered and reached the single-user shell.
  Multi-user startup reached login with dhcpcd and swap2 warnings.
  These boots do not exercise real MCA bus mastering or adapter firmware.

## Next checkpoint

Use only the HD4 build on the Model 95 and preserve all other targets.
Keep the original image off-card. Use a disposable copy and start with
option 1. Verify the disk and controller identity and run the write phase
in README.md. Stop on any unexpected output. After an orderly shutdown
and power cycle, compare the file in a fresh option 1 boot. Keep the log
from ibmsc registration through the first failure. Do not use the virtual
test module on a physical machine.

Before proposing a merge, build a complete in-tree kernel against the target
branch, verify firmware behavior for cache sync and forced-unit-access I/O,
compare against independent media checksums, exercise sustained concurrent
I/O and error recovery, and collect CPU cost and throughput on hardware.
Polling with a single opening is the known baseline. Interrupt-driven I/O,
scatter/gather, reset recovery and broader device support remain future work.
Keep disk images and private machine details out of the public repo.
