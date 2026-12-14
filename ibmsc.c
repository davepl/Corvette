/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 Plummer’s Software LLC
 */

/*
 * IBM SCSI-2 Fast/Wide Adapter/A for Micro Channel.
 *
 * Locate mode, one opening shared across the bus. SCSIPI serializes the
 * requests. A single permanent DMA map also contains all payload bytes, so
 * a late completion can never write to pages returned to a caller.
 */
#ifndef IBMSC_TEST
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/buf.h>
#include <sys/device.h>
#include <sys/bus.h>
#include <sys/intr.h>
#include <sys/endian.h>
#include <sys/module.h>

#include <dev/scsipi/scsi_all.h>
#include <dev/scsipi/scsipi_all.h>
#include <dev/scsipi/scsiconf.h>
#include <dev/mca/mcavar.h>
#endif
#include "ibmscreg.h"

struct cv_disk {
	uint32_t last;
	bool fixed;
	bool valid;
};

struct cv_softc {
#ifndef IBMSC_TEST
	device_t self;
	bus_space_tag_t io;
	bus_space_handle_t h;
	bus_dma_tag_t dt;
	bus_dma_segment_t seg;
	bus_dmamap_t map;
	struct scsipi_adapter adapter;
	struct scsipi_channel channel;
#endif
	struct cv_area *a;
	uint32_t base;
	unsigned chunk;
	unsigned mask;
	bool dead;
	struct cv_disk disks[CV_NTARGETS];
};

#ifndef IBMSC_TEST
static int cv_match(device_t, cfdata_t, void *);
static void cv_attach(device_t, device_t, void *);
CFATTACH_DECL_NEW(
    ibmsc, sizeof(struct cv_softc), cv_match, cv_attach, NULL, NULL);

/* One aligned low-memory allocation. All addresses come from bus_dma. */
static int
cv_alloc(struct cv_softc *s, unsigned chunk)
{
	int error, nseg;
	void *va;
	const size_t size = roundup(CV_DATA_OFF + chunk, PAGE_SIZE);
	error = bus_dmamem_alloc(
	    s->dt, size, PAGE_SIZE, CV_BOUNDARY, &s->seg, 1, &nseg, BUS_DMA_NOWAIT);
	if (error)
		return error;
	error = bus_dmamem_map(
	    s->dt, &s->seg, nseg, size, &va, BUS_DMA_NOWAIT | BUS_DMA_COHERENT);
	if (error)
		goto free_mem;
	error = bus_dmamap_create(
	    s->dt, size, 1, size, CV_BOUNDARY, BUS_DMA_NOWAIT, &s->map);
	if (error)
		goto unmap;
	error = bus_dmamap_load(s->dt, s->map, va, size, NULL, BUS_DMA_NOWAIT);
	if (error)
		goto destroy;
	if (s->map->dm_nsegs != 1 || s->map->dm_segs[0].ds_len < size ||
	    s->map->dm_segs[0].ds_addr > 0x1000000U - size) {
		error = EFBIG;
		bus_dmamap_unload(s->dt, s->map);
		goto destroy;
	}
	s->base = s->map->dm_segs[0].ds_addr;
	s->a = va;
	s->chunk = chunk;
	memset(va, 0, size);
	return 0;
destroy:
	bus_dmamap_destroy(s->dt, s->map);
unmap:
	bus_dmamem_unmap(s->dt, va, size);
free_mem:
	bus_dmamem_free(s->dt, &s->seg, nseg);
	return error;
}

static void
cv_release(struct cv_softc *s)
{
	size_t size = roundup(CV_DATA_OFF + s->chunk, PAGE_SIZE);

	bus_dmamap_unload(s->dt, s->map);
	bus_dmamap_destroy(s->dt, s->map);
	bus_dmamem_unmap(s->dt, s->a, size);
	bus_dmamem_free(s->dt, &s->seg, 1);
}
#endif

static void
cv_prepare(struct cv_softc *s, unsigned op, unsigned flags, unsigned len)
{
	uint8_t *p = s->a->scb;

	memset(s->a, 0, CV_DATA_OFF);
	le16enc(p, op);
	le16enc(p + 2, flags);
	le32enc(p + 8, len ? s->base + CV_DATA_OFF : 0);
	le32enc(p + 12, len);
	le32enc(p + 16, s->base + CV_TSB_OFF);
}

/* Poll briefly at full speed, then bound the number of 10 us delays. */
static int
ibmsc_wait(struct cv_softc *s, unsigned want, unsigned tries)
{
	unsigned spins = 8;

	while (tries != 0) {
		unsigned v = bus_space_read_1(s->io, s->h, CV_STATUS);
		if ((v & (CV_IRQ | CV_BUSY)) == want)
			return 0;
		if (spins != 0) {
			spins--;
			continue;
		}
		delay(10);
		tries--;
	}
	return ETIMEDOUT;
}

/* Never retry an indeterminate write here. On loss of ownership, stop
 * bus mastering and quarantine the DMA allocation until power off. */
static int
cv_issue(struct cv_softc *s, uint32_t word, unsigned attn, unsigned ticks)
{
	unsigned isr;
	if (s->dead)
		return -1;
	if (ibmsc_wait(s, 0, 100000))
		goto fail;
	bus_space_write_4(s->io, s->h, CV_CIR, word);
	bus_space_barrier(s->io, s->h, 0, 4, BUS_SPACE_BARRIER_WRITE);
	bus_space_write_1(s->io, s->h, CV_ATTN, attn);
	delay(1);
	if (ibmsc_wait(s, CV_IRQ, ticks))
		goto fail;
	isr = bus_space_read_1(s->io, s->h, CV_ISR);
	bus_space_write_1(s->io, s->h, CV_ATTN, CV_EOI | (isr & 15));
	delay(1);
	if ((isr & 15) == (attn & 15)) {
		if ((attn & 0xf0) == CV_IMM) {
			if ((isr & 0xf0) == 0xa0)
				return 0;
		} else {
			switch (isr & 0xf0) {
			case 0x10: /* completed */
			case 0x50: /* completed with retries */
				return 0;
			case 0xc0: /* SCB failure with TSB */
				return 1;
			}
		}
	}
	aprint_error_dev(s->self, "unexpected ISR %#x\n", isr);
fail:
	aprint_error_dev(s->self, "stopped: CIR=%#x attention=%#x status=%#x\n",
	    word, attn, bus_space_read_1(s->io, s->h, CV_STATUS));
	s->dead = true;
	bus_space_write_1(s->io, s->h, CV_CONTROL, 0);
	return -1;
}

static int
cv_exec(struct cv_softc *s, unsigned attn, unsigned ticks)
{
	unsigned len = le32dec(s->a->scb + 12);
	int rc;
	if (s->dead || len > s->chunk)
		return -1;
	bus_dmamap_sync(s->dt, s->map, 0, CV_DATA_OFF + len,
	    BUS_DMASYNC_PREREAD | BUS_DMASYNC_PREWRITE);
	rc = cv_issue(s, s->base, attn, ticks);
	if (rc < 0)
		return rc;
	bus_dmamap_sync(s->dt, s->map, 0, CV_DATA_OFF + len,
	    BUS_DMASYNC_POSTREAD | BUS_DMASYNC_POSTWRITE);
	return rc;
}

/*
 * Decode the entire request before issuing any part of a write. Compare
 * blocks to the divided byte count so an oversized CDB cannot wrap. The
 * adapter uses 32-bit LBAs even for a translated 16-byte CDB.
 */
static bool
cv_decode(const uint8_t *c, int n, unsigned bytes, uint32_t last, uint32_t *lba)
{
	uint32_t blocks;

	switch (c[0] & ~2) {
	case 0x08:
		if (n != 6 || (c[1] & 0xe0))
			return false;
		*lba = ((c[1] & 31) << 16) | be16dec(c + 2);
		blocks = c[4] ? c[4] : 256;
		break;
	case 0x28:
	case 0xa8:
		if (n != (c[0] & 0x80 ? 12 : 10))
			return false;
		*lba = be32dec(c + 2);
		blocks = n == 10 ? be16dec(c + 7) : be32dec(c + 6);
		break;
	case 0x88:
		if (n != 16 || be32dec(c + 2) != 0)
			return false;
		*lba = be32dec(c + 6);
		blocks = be32dec(c + 10);
		break;
	default:
		return false;
	}
	/* Reject linked commands, group numbers and unrepresentable flags. */
	if (c[n - 1] || (n != 6 && ((c[1] & ~0x18) ||
	    c[n == 10 ? 6 : n - 2])))
		return false;
	return bytes % CV_SECTOR == 0 && blocks == bytes / CV_SECTOR &&
	    (!blocks || (*lba <= last && blocks - 1 <= last - *lba));
}

static void
cv_long(struct cv_softc *s, const uint8_t *c, unsigned n, unsigned flags,
    unsigned len)
{
	cv_prepare(s, CV_OTHER, flags | CV_BYPASS, len);
	s->a->scb[4] = n;
	memcpy(s->a->scb + 24, c, n);
}

/*
 * Short SCBs have no FUA bit. For flagged transfers issue an actual
 * READ/WRITE(10) per chunk, retaining the target's FUA and DPO semantics.
 */
static unsigned
cv_block(struct cv_softc *s, uint32_t lba, unsigned len, bool write,
    unsigned options)
{
	unsigned flags = CV_ERRONLY | CV_RETRY | (write ? 0 : CV_DATA_IN);
	uint8_t cdb[10] = { 0 };

	if (options) {
		cdb[0] = write ? 0x2a : 0x28;
		cdb[1] = options;
		be32enc(cdb + 2, lba);
		be16enc(cdb + 7, len / CV_SECTOR);
		cv_long(s, cdb, sizeof(cdb), flags, len);
		return CV_LONG;
	}
	cv_prepare(s, write ? CV_WRITE : CV_READ, flags, len);
	le32enc(s->a->scb + 4, lba);
	le16enc(s->a->scb + 24, len / CV_SECTOR);
	le16enc(s->a->scb + 26, CV_SECTOR);
	return CV_SHORT;
}

static bool
cv_run(struct cv_softc *s, struct scsipi_xfer *xs, unsigned attn)
{
	unsigned ms = xs->timeout > 0 ? MIN(xs->timeout, 120000) : 50000;
	int rc = cv_exec(s, attn, ms * 100);
	if (rc == 0)
		return true;
	if (rc < 0) {
		xs->error = XS_TIMEOUT;
		xs->xs_retries = 0;
		return false;
	}
	/* SCSIPI performs REQUEST SENSE for XS_BUSY with CHECK CONDITION. */
	xs->status = CV_STATUS_BYTE(s->a);
	if (CV_DEV_ERROR(s->a) == 0x10)
		xs->error = XS_SELTIMEOUT;
	else if (xs->status == SCSI_CHECK || xs->status == SCSI_BUSY)
		xs->error = XS_BUSY;
	else {
		const uint8_t *t = s->a->tsb;
		aprint_error_dev(s->self,
		    "target %u SCB %#x: status %02x/%02x error %02x/%02x resid "
		    "%u\n",
		    attn & 15, le16dec(s->a->scb), t[14], t[15], t[16], t[17],
		    CV_RESID(s->a));
	}
	return false;
}

static void
cv_xfer(struct cv_softc *s, struct scsipi_xfer *xs)
{
	const uint8_t *c = (const uint8_t *)xs->cmd;
	struct cv_area *a = s->a;
	unsigned id = xs->xs_periph->periph_target;
	unsigned dir = xs->xs_control & (XS_CTL_DATA_IN | XS_CTL_DATA_OUT);
	unsigned attn = CV_SHORT;
	struct cv_disk *d;
	uint32_t lba, len, resid;
	int n = xs->cmdlen;
	bool write;

	xs->resid = xs->datalen;
	xs->status = SCSI_OK;
	xs->error = XS_SELTIMEOUT;
	if (id >= CV_NTARGETS || !(s->mask & (1U << id)) ||
	    xs->xs_periph->periph_lun != 0)
		return;

	d = &s->disks[id];
	xs->error = XS_DRIVER_STUFFUP;
	if (s->dead || !c || n < 6 || n > 16 ||
	    (xs->xs_control &
		(XS_CTL_RESET | XS_CTL_DATA_UIO | XS_CTL_TARGET |
		    XS_CTL_ESCAPE)) ||
	    xs->datalen < 0 || xs->datalen > MAXPHYS ||
	    (xs->datalen && !xs->data))
		return;

	len = xs->datalen;
	if (cv_decode(c, n, len, d->last, &lba)) {
		write = (c[0] & 2) != 0;
		if (!d->valid || ((len || dir) &&
		    dir != (write ? XS_CTL_DATA_OUT : XS_CTL_DATA_IN)))
			return;
		while (xs->resid != 0) {
			uint8_t *p = xs->data + (xs->datalen - xs->resid);
			len = MIN((unsigned)xs->resid, s->chunk);
			attn = cv_block(s, lba, len, write, n == 6 ? 0 : c[1]);
			if (write)
				memcpy(a->data, p, len);
			if (!cv_run(s, xs, attn | id))
				return;
			/* Strict block commands must transfer whole chunks. */
			if (CV_RESID(a) != 0) {
				aprint_error_dev(s->self,
				    "target %u LBA %u: unexpected residual %u\n",
				    id, lba, CV_RESID(a));
				return;
			}
			if (!write)
				memcpy(p, a->data, len);
			xs->resid -= len;
			lba += len / CV_SECTOR;
		}
		xs->error = XS_NOERROR;
		return;
	}

	/* No arbitrary outbound CDBs, even through SCIOCCOMMAND. */
	if (len > s->chunk || dir != (len ? XS_CTL_DATA_IN : 0))
		return;
	switch (c[0]) {
	case 0x12: /* INQUIRY */
		if (n != 6 || c[1] || c[2] || !len || len != c[4] || c[5])
			return;
		cv_prepare(s, CV_INQUIRY, CV_META, len);
		break;
	case 0x03: /* REQUEST SENSE */
		if (n != 6 || c[1] || !len || len > 255 || c[5])
			return;
		cv_prepare(s, CV_SENSE, CV_META, len);
		break;
	case 0x25: /* READ CAPACITY(10), whole device */
		if (n != 10 || len != 8 || c[1] || c[8] || c[9] || be32dec(c + 2))
			return;
		d->valid = false;
		cv_prepare(s, CV_CAP,
		    CV_DATA_IN | CV_RETRY | CV_BYPASS | CV_ERRONLY, 8);
		break;
	case 0x00: /* TEST UNIT READY */
	case 0x1a: /* MODE SENSE(6) */
	case 0x5a: /* MODE SENSE(10) */
		if (n != (c[0] == 0x5a ? 10 : 6) ||
		    c[n - 1] || (c[0] == 0 ? len != 0 : !len))
			return;
		cv_long(s, c, n, CV_META, len);
		attn = CV_LONG;
		break;
	case 0x35: /* SYNCHRONIZE CACHE(10) */
		if (n != 10 || len || !d->valid || c[1] || c[6] || c[9])
			return;
		cv_long(s, c, n, CV_ERRONLY, 0);
		attn = CV_LONG;
		break;
	default:
		return;
	}
	memset(a->data, 0, len);
	if (!cv_run(s, xs, attn | id))
		return;
	resid = CV_RESID(a);
	if (resid > len)
		return;
	if (c[0] == 0x12) {
		if (len - resid < 2)
			return;
		d->fixed =
		    a->data[0] == 0 && !(a->data[1] & 0x80);
		if (!d->fixed) {
			d->valid = false;
			xs->error = XS_SELTIMEOUT;
			return;
		}
	}
	if (c[0] == 0x25) {
		uint32_t last = be32dec(a->data);
		if (resid || !d->fixed || last == 0xffffffffU ||
		    be32dec(a->data + 4) != CV_SECTOR)
			return;
#ifdef IBMSC_HD4
		if (last != 8388607U) {
			aprint_error_dev(s->self, "HD4 requires a 4 GiB disk\n");
			return;
		}
#endif
		d->last = last;
		d->valid = true;
	}
	if (len > resid)
		memcpy(xs->data, a->data, len - resid);
	xs->resid = resid;
	xs->error = XS_NOERROR;
}

#ifndef IBMSC_TEST
static void
cv_request(struct scsipi_channel *ch, scsipi_adapter_req_t req, void *arg)
{
	if (req == ADAPTER_REQ_RUN_XFER) {
		cv_xfer(device_private(ch->chan_adapter->adapt_dev), arg);
		scsipi_done(arg);
	}
}

static int
cv_match(device_t parent, cfdata_t cf, void *aux)
{
	struct mca_attach_args *ma = aux;
#ifdef IBMSC_HD4
	if (ma->ma_slot != 0)
		return 0;
#endif
	return ma->ma_id == CV_ID && (ma->ma_pos[2] & 1);
}

static void
cv_attach(device_t parent, device_t self, void *aux)
{
	struct cv_softc *s = device_private(self);
	struct mca_attach_args *ma = aux;
	unsigned port = CV_PORT(ma->ma_pos[2]);
	unsigned i, host = CV_HOST(ma->ma_pos[3]);
	int err;

	s->self = self;
	s->io = ma->ma_iot;
	s->dt = ma->ma_dmat;
	aprint_naive("\n");
	aprint_normal(
	    ": SCSI-2 Fast/Wide Adapter/A (Corvette) at %#x, polled\n", port);
#ifdef IBMSC_HD4
	if (host != 7) {
		aprint_error_dev(self, "HD4 requires host ID 7\n");
		return;
	}
	s->mask = 1U << 4;
#else
	s->mask = 0xffU & ~(1U << host);
#endif
	if (ma->ma_pos[6] || host >= CV_NTARGETS) {
		aprint_error_dev(self, "unsupported POS6 or adapter ID\n");
		return;
	}
	if (bus_space_map(s->io, port, 8, 0, &s->h)) {
		aprint_error_dev(self, "cannot map I/O\n");
		return;
	}
	err = cv_alloc(s, CV_BOUNDARY - CV_DATA_OFF);
	if (err)
		err = cv_alloc(s, 32768);
	if (err)
		err = cv_alloc(s, CV_MIN);
	if (err) {
		aprint_error_dev(self, "low DMA allocation failed (%d)\n", err);
		bus_space_unmap(s->io, s->h, 8);
		return;
	}
	if (ibmsc_wait(s, 0, 100000)) {
		aprint_error_dev(self, "controller not idle at handoff\n");
		goto fail;
	}
	/* No interrupt handler: poll status bit 1 with IRQ output masked. */
	bus_space_write_1(s->io, s->h, CV_CONTROL, CV_DMA);
	delay(10);
	if (cv_issue(s, CV_FEATURE, CV_IMM | CV_ADAPTER, 5000000))
		goto fail;
	cv_prepare(s, CV_GETPOS,
	    CV_DATA_IN | CV_RETRY | CV_ERRONLY | CV_BYPASS, 256);
	if (cv_exec(s, CV_SHORT | CV_ADAPTER, 5000000))
		goto fail;
	aprint_normal_dev(self,
	    "GET POS %02x %02x, extended POS4=%02x, DMA %#x\n", s->a->data[0],
	    s->a->data[1], s->a->data[18], s->base);
	if (CV_RESID(s->a) > 256 - 19 ||
	    (le16dec(s->a->data) != ma->ma_id &&
		be16dec(s->a->data) != ma->ma_id)) {
		aprint_error_dev(self, "GET POS mismatch\n");
		goto fail;
	}
	if (s->a->data[18] & 8) {
		aprint_error_dev(self, "separate bus mode unsupported\n");
		goto fail;
	}
	/* Remove firmware aliases before binding the configured targets. */
	for (i = 0; i < CV_ADAPTER; i++)
		if (cv_issue(s, CV_REMOVE(i), CV_IMM | CV_ADAPTER, 5000000))
			goto fail;
	for (i = 0; i < CV_NTARGETS; i++)
		if ((s->mask & (1U << i)) &&
		    cv_issue(s, CV_BIND(i), CV_IMM | CV_ADAPTER, 5000000))
			goto fail;
	aprint_normal_dev(self,
	    "target mask %#x, %u-byte transfers, read/write\n", s->mask,
	    s->chunk);
	s->adapter.adapt_dev = self;
	s->adapter.adapt_flags = SCSIPI_ADAPT_POLL_ONLY;
	s->adapter.adapt_nchannels = 1;
	s->adapter.adapt_openings = 1;
	s->adapter.adapt_max_periph = 1;
	s->adapter.adapt_request = cv_request;
	s->adapter.adapt_minphys = minphys;
	s->channel.chan_adapter = &s->adapter;
	s->channel.chan_bustype = &scsi_bustype;
	s->channel.chan_channel = 0;
	s->channel.chan_ntargets = CV_NTARGETS;
	s->channel.chan_nluns = 1;
	s->channel.chan_defquirks = PQUIRK_NODOORLOCK;
	s->channel.chan_id = host;
	config_found(self, &s->channel, scsiprint, CFARGS_NONE);
	return;
fail:
	if (!s->dead) {
		cv_release(s);
		bus_space_unmap(s->io, s->h, 8);
	}
}

#ifdef _MODULE
/* Register before cpu_configure, so mca0 finds us on its first pass. */
static const struct cfiattrdata attr = { "scsi", 1,
	{ { "channel", "-1", -1 } } };
static const struct cfiattrdata *const attrs[] = { &attr, NULL };
CFDRIVER_DECL(ibmsc, DV_DULL, attrs);
static struct cfdriver *const drivers[] = { &ibmsc_cd, NULL };
static struct cfattach *const attachments[] = { &ibmsc_ca, NULL };
static const struct cfattachinit initlist[] = { { "ibmsc", attachments },
	{ NULL, NULL } };
static const struct cfparent mcaparent = { "mca", "mca", DVUNIT_ANY };
static int slot[] = { -1 };
static struct cfdata devices[] = {
	{ "ibmsc", "ibmsc", 0, FSTATE_STAR, slot, 0, &mcaparent }, { 0 }
};
MODULE(MODULE_CLASS_DRIVER, ibmsc, NULL);

static int
ibmsc_modcmd(modcmd_t cmd, void *arg)
{
	int error;
	switch (cmd) {
	case MODULE_CMD_INIT:
		error = config_init_component(drivers, initlist, devices);
		if (!error)
			printf("ibmsc: Corvette driver registered (read/write)\n");
		return error;
	case MODULE_CMD_FINI:
		return EBUSY;
	default:
		return ENOTTY;
	}
}
#endif

#endif /* !IBMSC_TEST */
