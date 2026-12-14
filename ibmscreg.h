/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 Plummer’s Software LLC
 */

/* IBM SCSI-2 Fast/Wide Adapter/A, locate-mode interface. */
#ifndef _DEV_MCA_IBMSCREG_H_
#define _DEV_MCA_IBMSCREG_H_

#define CV_ID           0x8efc
#define CV_PORT(x)      (0x3540 + (((x) & 14) << 2))
#define CV_HOST(x)      ((((x) >> 5) & 7) | (((x) >> 1) & 8))
#define CV_NTARGETS     8
#define CV_ADAPTER      15      /* logical device for adapter commands */

/* I/O offsets. The command interface register takes a single 32-bit write. */
#define CV_CIR          0
#define CV_ATTN         4
#define CV_CONTROL      5
#define CV_ISR          6
#define CV_STATUS       7
#define CV_BUSY         1
#define CV_IRQ          2
#define CV_DMA          2       /* enable bus master, leave IRQ output masked */
#define CV_IMM          0x10
#define CV_SHORT        0x30
#define CV_LONG         0x40
#define CV_EOI          0xe0

/* Immediate commands. Bind LDN == target, LUN 0, narrow IDs only. */
#define CV_FEATURE      0x002d040cU
#define CV_REMOVE(n)    (0x0080040eU | ((unsigned)(n) << 16))
#define CV_BIND(n)      (0x040eU | ((unsigned)(n) << 16) | ((unsigned)(n) << 20))

/* SCB command words. Data commands inhibit disconnect in locate mode. */
#define CV_GETPOS       0x1c0a
#define CV_READ         0x1c81
#define CV_WRITE        0x1c82
#define CV_INQUIRY      0x1c8b
#define CV_CAP          0x1c09
#define CV_SENSE        0x1c08
#define CV_OTHER        0x241f
#define CV_DATA_IN      0x8000
#define CV_ERRONLY      0x4000
#define CV_RETRY        0x2000
#define CV_SHORTOK      0x0400
#define CV_BYPASS       0x0200
#define CV_META         (CV_DATA_IN | CV_RETRY | CV_BYPASS | CV_SHORTOK)

#define CV_SECTOR       512U
#define CV_BOUNDARY     65536U
#define CV_MIN          16384U
#define CV_DATA_OFF     512U
#define CV_TSB_OFF      64U

/* All bus offsets are fixed. No native C bitfields or host addresses. */
struct cv_area {
	uint8_t scb[36];
	uint8_t pad[28];
	uint8_t tsb[32];
	uint8_t reserved[416];
	uint8_t data[];
};

#define CV_RESID(a)     le32dec((a)->tsb + 4)
#define CV_STATUS_BYTE(a) ((a)->tsb[14] & 0x1e)
#define CV_DEV_ERROR(a) ((a)->tsb[16])

#endif
