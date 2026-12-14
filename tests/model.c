/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 Plummer’s Software LLC
 */

/* Exercise the compiled transfer path against a separate device model.
 * The device uses literal IBM encodings, never the driver's symbolic ones.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#ifdef __NetBSD__
#include <sys/endian.h>
#else
static void
le16enc(uint8_t *p, unsigned v)
{
	p[0] = v;
	p[1] = v >> 8;
}
static void
le32enc(uint8_t *p, unsigned v)
{
	le16enc(p, v);
	le16enc(p + 2, v >> 16);
}
static void
be16enc(uint8_t *p, unsigned v)
{
	p[0] = v >> 8;
	p[1] = v;
}
static void
be32enc(uint8_t *p, unsigned v)
{
	be16enc(p, v >> 16);
	be16enc(p + 2, v);
}
static unsigned
be16dec(const uint8_t *p)
{
	return p[0] * 256 + p[1];
}
static unsigned
be32dec(const uint8_t *p)
{
	return be16dec(p) * 65536u + be16dec(p + 2);
}
static unsigned
le16dec(const uint8_t *p)
{
	return p[0] + (p[1] << 8);
}
static unsigned
le32dec(const uint8_t *p)
{
	return le16dec(p) + (le16dec(p + 2) << 16);
}
#endif

enum { SCSI_OK = 0, SCSI_CHECK = 2, SCSI_BUSY = 8 };
enum { XS_NOERROR, XS_BUSY, XS_DRIVER_STUFFUP, XS_SELTIMEOUT, XS_TIMEOUT };
enum {
	XS_CTL_RESET = 1,
	XS_CTL_DATA_OUT = 2,
	XS_CTL_DATA_IN = 4,
	XS_CTL_DATA_UIO = 8,
	XS_CTL_TARGET = 16,
	XS_CTL_ESCAPE = 32
};
struct periph {
	int periph_target, periph_lun;
};
struct scsipi_xfer {
	struct periph *xs_periph;
	uint8_t *cmd, *data;
	int xs_control, cmdlen, datalen, resid, status, error, timeout,
	    xs_retries;
};
#define MAXPHYS (128 * 1024)
#define IBMSC_TEST
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define delay(x) ((void)0)
#define aprint_error_dev(x, ...) \
	do { \
		if (0) \
			printf(__VA_ARGS__); \
	} while (0)
#define bus_space_barrier(...) ((void)0)
#define bus_space_read_1(io, h, r) ((void)s, status(r))
#define bus_space_write_1(io, h, r, v) poke(r, v)
#define bus_space_write_4(io, h, r, v) (addr = (v))
#define BUS_DMASYNC_PREREAD 1
#define BUS_DMASYNC_PREWRITE 2
#define BUS_DMASYNC_POSTREAD 4
#define BUS_DMASYNC_POSTWRITE 8
#define bus_dmamap_sync(t, m, o, n, f) dma(n, f)

static unsigned addr;
static unsigned status(int);
static void poke(int, unsigned);
static void dma(unsigned, unsigned);
#include "../ibmsc.c"

static uint8_t media[256 * 512], stable[sizeof(media)], payload[sizeof(media)];
static unsigned irq, isr, calls, stopped, flushes, owned, fault_at;
static enum {
	NONE,
	TIMEOUT,
	BADID,
	SR_ERROR,
	CHECK,
	SELECT,
	SHORT,
	BADSIZE,
	REMOVABLE,
	BUSY,
	RETRIED
} fault;
static struct periph per = { 4, 0 };
static struct cv_softc s;
static uint8_t c[16];
static struct scsipi_xfer x = {
	.xs_periph = &per, .cmd = c, .data = payload, .timeout = 1
};

static void
dma(unsigned n, unsigned flags)
{
	assert(n == 512 + le32dec(s.a->scb + 12));
	assert(n <= s.chunk + 512);
	assert(flags == (owned ? 12 : 3));
	owned = !owned;
}

static unsigned
status(int r)
{
	if (r == 7)
		return irq ? 2 : 0;
	assert(r == 6 && irq);
	return isr;
}

static void
poke(int r, unsigned v)
{
	uint8_t *p = s.a->scb, *t = s.a->tsb, *data = s.a->data;
	unsigned n = le32dec(p + 12), op = le16dec(p), flags = le16dec(p + 2),
		 lba, count;
	bool write;

	if (r == 5) {
		assert(v == 0);
		stopped = 1;
		return;
	}
	assert(r == 4 && owned);
	if ((v & 0xf0) == 0xe0) {
		assert(irq && (isr & 15) == (v & 15));
		irq = 0;
		return;
	}
	assert(!irq && !stopped && addr == 0x30000 && (v == 0x34 || v == 0x44));
	assert(le32dec(p + 16) == addr + 64 &&
	    le32dec(p + 8) == (n ? addr + 512 : 0));
	assert(le32dec(p + 20) == 0 && le32dec(t + 4) == 0);
	++calls;
	isr = 0x14;
	irq = 1;
	if (calls == fault_at) {
		switch (fault) {
		case TIMEOUT:
			irq = 0;
			return;
		case BADID:
			isr = 0x15;
			return;
		case SR_ERROR:
			isr = 0xc4;
			return;
		case CHECK:
			isr = 0xc4;
			t[14] = 0x82;
			return;
		case SELECT:
			isr = 0xc4;
			t[16] = 0x10;
			return;
		case SHORT:
			le32enc(t + 4, 1);
			return;
		case BUSY:
			isr = 0xc4;
			t[14] = 8;
			return;
		case RETRIED:
			isr = 0x54;
			break;
		default:
			break;
		}
	}
	switch (op) {
	case 0x1c8b:
		assert(n == 36);
		data[1] = fault == REMOVABLE ? 0x80 : 0;
		return;
	case 0x1c09:
		assert(n == 8);
		be32enc(data, 8388607);
		be32enc(data + 4, fault == BADSIZE ? 4096 : 512);
		return;
	case 0x1c08:
		assert(n == 18);
		data[0] = 0x70;
		return;
	case 0x1c81:
	case 0x1c82:
		write = op == 0x1c82;
		assert(v == 0x34 && flags == (write ? 0x6000 : 0xe000));
		assert(le16dec(p + 26) == 512);
		lba = le32dec(p + 4);
		count = le16dec(p + 24);
		break;
	case 0x241f:
		assert(v == 0x44);
		if (p[24] == 0x35) {
			assert(!n && p[4] == 10 && flags == 0x4200);
			assert(!memcmp(p + 24, c, 10));
			memcpy(stable, media, sizeof(media));
			flushes++;
			return;
		}
		if (!p[24]) {
			assert(p[4] == 6 && !n);
			return;
		}
		assert(p[4] == 10 && (p[24] == 0x2a || p[24] == 0x28));
		write = p[24] == 0x2a;
		assert(flags == (write ? 0x6200 : 0xe200) && p[25] == c[1]);
		lba = be32dec(p + 26);
		count = be16dec(p + 31);
		break;
	default:
		assert(0);
		return;
	}
	assert(count && n == count * 512 && lba < 256 && count <= 256 - lba);
	if (write) {
		memcpy(media + lba * 512, data, n);
		if (op == 0x241f && (p[25] & 8))
			memcpy(stable + lba * 512, data, n);
	} else
		memcpy(data, media + lba * 512, n);
}

static int
run(int size, int dir, int n)
{
	x.cmdlen = size;
	x.xs_control = dir;
	x.datalen = n;
	x.xs_retries = 4;
	cv_xfer(&s, &x);
	assert(!irq && (stopped || !owned));
	return x.error;
}

static void
setup(unsigned chunk)
{
	free(s.a);
	s = (struct cv_softc) { .base = 0x30000,
		.a = calloc(1, 512 + chunk),
		.mask = 16,
		.chunk = chunk };
	assert(s.a);
	owned = stopped = fault_at = 0;
	fault = NONE;
	memset(c, 0, sizeof(c));
	c[0] = 0x12;
	c[4] = 36;
	assert(!run(6, 4, 36));
	memset(c, 0, sizeof(c));
	c[0] = 0x25;
	assert(!run(10, 4, 8) && s.disks[4].valid);
}

static void
command(int size, unsigned lba, unsigned count, bool wr)
{
	memset(c, 0, sizeof(c));
	switch (size) {
	case 6:
		c[0] = 8;
		c[1] = lba >> 16;
		be16enc(c + 2, lba);
		c[4] = count;
		break;
	case 10:
		c[0] = 0x28;
		be32enc(c + 2, lba);
		be16enc(c + 7, count);
		break;
	case 12:
		c[0] = 0xa8;
		be32enc(c + 2, lba);
		be32enc(c + 6, count);
		break;
	case 16:
		c[0] = 0x88;
		be32enc(c + 6, lba);
		be32enc(c + 10, count);
		break;
	default:
		assert(0);
	}
	if (wr)
		c[0] |= 2;
}

static void
roundtrip(unsigned chunk)
{
	const unsigned sizes[] = { 6, 10, 12, 16 };
	unsigned first;
	setup(chunk);
	for (unsigned i = 0; i < 4; i++) {
		unsigned size = sizes[i];
		for (unsigned blocks = 1; blocks <= 256; blocks++) {
			unsigned off = 256 - blocks, len = blocks * 512;
			memset(media, 0x77, sizeof(media));
			for (unsigned j = 0; j < len; j++)
				payload[j] =
				    (j * 7 + j / 512 + blocks + i) & 255;
			command(size, off, blocks, true);
			first = calls;
			assert(!run(size, 2, len) && !x.resid);
			assert(calls - first == (len + chunk - 1) / chunk);
			assert(!memcmp(media + off * 512, payload, len));
			if (off)
				assert(media[off * 512 - 1] == 0x77);
			memset(payload, 0, len);
			c[0] &= ~2;
			assert(!run(size, 4, len) && !x.resid);
			assert(!memcmp(media + off * 512, payload, len));
		}
	}
	printf("PASS 1024 round trips with %u byte chunks\n", chunk);
}

static void
failures(void)
{
	const int expect[] = { 0, XS_TIMEOUT, XS_TIMEOUT, XS_DRIVER_STUFFUP,
		XS_BUSY, XS_SELTIMEOUT, XS_DRIVER_STUFFUP, 0, 0, XS_BUSY, 0 };
	for (int i = TIMEOUT; i <= RETRIED; i++) {
		if (i == BADSIZE || i == REMOVABLE)
			continue;
		setup(16384);
		memset(media, 0, sizeof(media));
		memset(payload, 0xcc, sizeof(payload));
		command(10, 0, 128, true);
		fault = i;
		fault_at = calls + 2;
		assert(run(10, 2, 65536) == expect[i]);
		if (i == RETRIED) {
			assert(!x.resid && media[65535] == 0xcc);
			continue;
		}
		assert(
		    x.resid == 49152 && media[16383] == 0xcc && !media[16384]);
		assert(calls == fault_at);
		if (i == TIMEOUT || i == BADID) {
			assert(stopped && s.dead && !x.xs_retries);
			assert(run(10, 2, 65536) && calls == fault_at);
		}
		if (i == CHECK) {
			assert(x.status == 2);
			memset(c, 0, 16);
			c[0] = 3;
			c[4] = 18;
			assert(!run(6, 4, 18) && payload[0] == 0x70);
		}
	}
	puts("PASS partial writes, timeouts, wrong LDN, SCB errors, CHECK, "
	     "REQUEST SENSE, selection, short transfers, busy, retries");
}

int
main(void)
{
	unsigned first;
	uint32_t lba;
	assert(CV_PORT(0xf1) == 0x3540 && CV_HOST(0xec) == 7);
	assert(CV_REMOVE(4) == 0x0084040e && CV_BIND(4) == 0x0044040e);
	assert(offsetof(struct cv_area, data) == 512 &&
	    offsetof(struct cv_area, tsb) == 64);
	roundtrip(16384);
	roundtrip(32768);
	roundtrip(65024);
	command(10, 1, 1, true);
	memset(payload, 0x43, 512);
	assert(!run(10, 2, 512));
	memset(c, 0, 16);
	c[0] = 0x35;
	fault = SR_ERROR;
	fault_at = calls + 1;
	assert(run(10, 0, 0) && !flushes);
	assert(!run(10, 0, 0) && flushes == 1 && stable[512] == 0x43);
	command(16, 3, 128, true);
	c[1] = 0x18;
	memset(payload, 0xd2, 65536);
	assert(!run(16, 2, 65536) && stable[1536] == 0xd2 &&
	    stable[67071] == 0xd2);
	c[0] = 0x88;
	assert(!run(16, 4, 65536));
	puts("PASS cache sync failure and success, FUA and DPO");
	first = calls;
	command(10, 8388607, 1, true);
	assert(cv_decode(c, 10, 512, 8388607, &lba) && lba == 8388607);
	c[8] = 2;
	assert(run(10, 2, 1024));
	command(16, 0, 1, true);
	c[2] = 1;
	assert(run(16, 2, 512));
	command(12, 0, 0x800001, true);
	assert(run(12, 2, 512));
	command(10, 0, 0, true);
	assert(!run(10, 0, 0));
	command(10, 0, 1, true);
	assert(run(10, 2, 511) && run(10, 4, 512) && run(10, 6, 512));
	for (int i = 0; i < 8; i++) {
		if (i == 4)
			continue;
		per.periph_target = i;
		assert(run(10, 2, 512) == XS_SELTIMEOUT);
	}
	per.periph_target = 4;
	per.periph_lun = 1;
	assert(run(10, 2, 512) == XS_SELTIMEOUT);
	per.periph_lun = 0;
	for (unsigned op = 0; op < 256; op++) {
		c[0] = op;
		if (op != 0x2a)
			assert(run(10, 2, 512));
	}
	assert(first == calls);
	memset(c, 0, 16);
	c[0] = 0x25;
	fault = BADSIZE;
	assert(run(10, 4, 8));
	command(10, 0, 1, true);
	assert(run(10, 2, 512));
	memset(c, 0, 16);
	c[0] = 0x12;
	c[4] = 36;
	fault = REMOVABLE;
	assert(run(6, 4, 36));
	puts("PASS capacity, overflow, zero lengths, ID, LUN, direction, "
	     "opcode, media checks");
	failures();
	free(s.a);
	return 0;
}
