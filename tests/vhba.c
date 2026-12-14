/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 Plummer’s Software LLC
 */

/*
 * Test-only NetBSD pseudo-device. Exercise cv_xfer from sd(4) in a disposable
 * VM without touching adapter hardware. This module is never in the boot image.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/buf.h>
#include <sys/device.h>
#include <sys/endian.h>
#include <sys/kmem.h>
#include <sys/module.h>
#include <dev/scsipi/scsi_all.h>
#include <dev/scsipi/scsipi_all.h>
#include <dev/scsipi/scsiconf.h>

static unsigned reg_read(unsigned);
static void reg_write(unsigned, unsigned);

#define IBMSC_TEST
#define bus_space_read_1(io, h, r) ((void)s, reg_read(r))
#define bus_space_write_1(io, h, r, v) reg_write(r, v)
#define bus_space_write_4(io, h, r, v) ((void)(v))
#define bus_space_barrier(...) ((void)0)
#define bus_dmamap_sync(...) ((void)0)
#define aprint_error_dev(dev, ...) printf(__VA_ARGS__)
#include "../ibmsc.c"
#undef aprint_error_dev

#define SECTORS 16384U
static struct cv_softc sim;
static struct scsipi_adapter adapter;
static struct scsipi_channel channel;
static uint8_t *disk;
static unsigned pending, completions, writes;

static unsigned
reg_read(unsigned reg)
{
	return reg == 7 ? (pending ? 2 : 0) : pending;
}

static void
reg_write(unsigned reg, unsigned val)
{
	uint8_t *p = sim.a->scb, *buf = sim.a->data;
	unsigned op = le16dec(p), len = le32dec(p + 12);
	unsigned lba = le32dec(p + 4);
	if (reg != 4)
		return;
	if (val == 0xe4) {
		pending = 0;
		return;
	}
	pending = 0x14;
	completions++;
	switch (op) {
	case 0x1c8b:
		if (len < 36)
			break;
		buf[2] = 2;
		buf[3] = 2;
		buf[4] = 31;
		memcpy(buf + 8, "CVTEST  VOLATILE RAMDISK0001", 28);
		return;
	case 0x1c09:
		be32enc(buf, SECTORS - 1);
		be32enc(buf + 4, 512);
		return;
	case 0x1c08:
		if (len)
			buf[0] = 0x70;
		return;
	case 0x241f:
		switch (p[24]) {
		case 0:
			return;
		case 0x1a:
			if (len)
				buf[0] = 3;
			return;
		case 0x5a:
			if (len >= 2)
				buf[1] = 6;
			return;
		case 0x35:
			printf("cvtest: sync after %u SCBs, %u writes\n",
			    completions, writes);
			return;
		case 0x28:
		case 0x2a:
			lba = be32dec(p + 26);
			break;
		default:
			goto fail;
		}
		/* FALLTHROUGH */
	case 0x1c81:
	case 0x1c82:
		if (lba >= SECTORS || len > (SECTORS - lba) * 512U)
			break;
		if (le16dec(p + 2) & 0x8000)
			memcpy(buf, disk + lba * 512U, len);
		else {
			writes++;
			memcpy(disk + lba * 512U, buf, len);
		}
		return;
	}
fail:
	pending = 0xc4;
}

static void
request(struct scsipi_channel *ch, scsipi_adapter_req_t req, void *arg)
{
	if (req == ADAPTER_REQ_RUN_XFER) {
		cv_xfer(&sim, arg);
		scsipi_done(arg);
	}
}

static void
attach(device_t parent, device_t self, void *aux)
{
	sim.a = kmem_zalloc(65536, KM_SLEEP);
	disk = kmem_zalloc(SECTORS * 512, KM_SLEEP);
	sim.mask = 16;
	sim.chunk = 65024;
	adapter.adapt_dev = self;
	adapter.adapt_flags = SCSIPI_ADAPT_POLL_ONLY;
	adapter.adapt_nchannels = adapter.adapt_openings =
	    adapter.adapt_max_periph = 1;
	adapter.adapt_request = request;
	adapter.adapt_minphys = minphys;
	channel.chan_adapter = &adapter;
	channel.chan_bustype = &scsi_bustype;
	channel.chan_ntargets = 8;
	channel.chan_nluns = 1;
	channel.chan_defquirks = PQUIRK_NODOORLOCK;
	channel.chan_id = 7;
	config_found(self, &channel, scsiprint, CFARGS_NONE);
}

CFATTACH_DECL_NEW(cvtest, 1, NULL, attach, NULL, NULL);
static const struct cfiattrdata attr = { "scsi", 1,
	{ { "channel", "-1", -1 } } };
static const struct cfiattrdata *const attrs[] = { &attr, NULL };
CFDRIVER_DECL(cvtest, DV_DULL, attrs);
static struct cfdriver *const drivers[] = { &cvtest_cd, NULL };
static struct cfattach *const attachments[] = { &cvtest_ca, NULL };
static const struct cfattachinit initlist[] = { { "cvtest", attachments },
	{ NULL, NULL } };
static struct cfdata empty[] = { { 0 } };
static struct cfdata pseudo = { .cf_name = "cvtest", .cf_atname = "cvtest" };
MODULE(MODULE_CLASS_DRIVER, cvtest, NULL);

static int
cvtest_modcmd(modcmd_t cmd, void *arg)
{
	int error;
	switch (cmd) {
	case MODULE_CMD_INIT:
		error = config_init_component(drivers, initlist, empty);
		if (error)
			return error;
		if (config_attach_pseudo(&pseudo) == NULL) {
			config_fini_component(drivers, initlist, empty);
			return ENXIO;
		}
		return 0;
	case MODULE_CMD_FINI:
		return EBUSY;
	default:
		return ENOTTY;
	}
}
