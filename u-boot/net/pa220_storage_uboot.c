/*
 * PA-220 K7.5(B) storage snapshot glue - DEVICE ONLY (not compiled by the
 * host harnesses; they provide their own http_handler_storage_fill()).
 * SPDX-License-Identifier: GPL-2.0+
 *
 * Cached fill: the SPI probe runs once per boot; the MMC scan (and the
 * v31 filesystem-label reads) once per boot and again after
 * http_handler_storage_invalidate() (an eMMC write).  mmc_init itself
 * runs once.  The live inventory
 * used for install planning keeps its own per-request scan in
 * cmd_pa220_web.c, so nothing here widens what the planner sees.
 */
#include <common.h>
#include <net/http_handler.h>
#include <pa220_partition.h>
#include <mmc.h>
#include <spi_flash.h>
#include <linux/string.h>
#include <capture.h>

#ifndef CONFIG_SF_DEFAULT_BUS
#define CONFIG_SF_DEFAULT_BUS 0
#endif
#ifndef CONFIG_SF_DEFAULT_CS
#define CONFIG_SF_DEFAULT_CS 0
#endif
#ifndef CONFIG_SF_DEFAULT_SPEED
#define CONFIG_SF_DEFAULT_SPEED 10000000
#endif
#ifndef CONFIG_SF_DEFAULT_MODE
#define CONFIG_SF_DEFAULT_MODE SPI_MODE_0
#endif

/*
 * Documented OEM SPI layout (reports/pa220/P7-2 forensics and the K7
 * correction-3 flash work).  These are region facts measured on the
 * device, not a table the flash carries; the "custom" row is this
 * project's erase window (D-035) and "env" the OEM redundant environment
 * pair.  Names stay NUL-terminated inside HTTP_HANDLER_PART_NAME_MAX.
 */
static const struct http_handler_partition pa220_spi_layout[] = {
	{ "stage1",    0x000000ULL, 0x001d80ULL, 0 },
	{ "stage1.5",  0x001d80ULL, 0x00e280ULL, 0 },
	{ "stage2",    0x010000ULL, 0x05f428ULL, 0 },
	{ "uboot-oem", 0x100000ULL, 0x1400c8ULL, 0 },
	{ "custom",    0x250000ULL, 0x200000ULL, 0 }, /* v29b window */
	{ "env",       0xe00000ULL, 0x002000ULL, 0 },
};
#define PA220_SPI_LAYOUT_ROWS \
	(sizeof(pa220_spi_layout) / sizeof(pa220_spi_layout[0]))

struct pa220_snapshot_mmc_reader {
	block_dev_desc_t *desc;
};

static int pa220_snapshot_mmc_read_sector(void *ctx, uint64_t lba,
					  uint8_t sector[512])
{
	struct pa220_snapshot_mmc_reader *reader = ctx;
	block_dev_desc_t *desc = reader->desc;

	if (!desc || desc->blksz != 512 || !desc->block_read ||
	    lba >= (uint64_t)desc->lba)
		return -1;
	return desc->block_read(desc->dev, (lbaint_t)lba, 1, sector) == 1 ?
	       0 : -1;
}

static struct http_handler_storage pa220_snapshot;
static u8 pa220_snapshot_filled;
/* v31: the MMC rows are re-read after an eMMC write (repartition,
 * install, full restore) so the names and sizes follow the disk. */
static u8 pa220_snapshot_mmc_valid;

/* v34c: once per boot; the "SF: Detected ..." line stays off the
 * console (the web service owns the serial output, pa220_web_log). */
static struct spi_flash *pa220_snapshot_sf;

static int pa220_snapshot_probe_run(void *arg)
{
	(void)arg;
	pa220_snapshot_sf = spi_flash_probe(CONFIG_SF_DEFAULT_BUS,
					    CONFIG_SF_DEFAULT_CS,
					    CONFIG_SF_DEFAULT_SPEED,
					    CONFIG_SF_DEFAULT_MODE);
	return 0;
}

static void pa220_snapshot_fill_spi(struct http_handler_storage *st)
{
	static char noise[160];
	struct spi_flash *sf;
	u32 i;

	if (!pa220_snapshot_sf)
		(void)call_func_capture(pa220_snapshot_probe_run, NULL, noise,
					sizeof(noise), NULL);
	sf = pa220_snapshot_sf;
	if (!sf)
		return;
	st->spi_present = 1;
	st->spi_size = (u64)sf->size;
	st->spi_page_size = sf->page_size;
	st->spi_sector_size = sf->sector_size;
	st->spi_erase_size = sf->sector_size;
	st->spi_block_size = 64 * 1024;
	st->spi_parts = (u8)(PA220_SPI_LAYOUT_ROWS < HTTP_HANDLER_PART_MAX ?
			     PA220_SPI_LAYOUT_ROWS : HTTP_HANDLER_PART_MAX);
	for (i = 0; i < st->spi_parts; i++)
		st->spi_part[i] = pa220_spi_layout[i];
}

static void pa220_snapshot_fill_mmc(struct http_handler_storage *st)
{
	static block_dev_desc_t *mmc_desc;
	static struct pa220_partition_table table;
	static char names[HTTP_HANDLER_PART_MAX][PA220_PART_LABEL_MAX];
	struct pa220_snapshot_mmc_reader reader;
	struct mmc *mmc;
	u32 i;

	st->mmc_present = 0;
	st->mmc_parts = 0;
	memset(st->mmc_part, 0, sizeof(st->mmc_part));
	if (!mmc_desc) {
		mmc = find_mmc_device(0);
		if (mmc && !mmc_init(mmc))
			mmc_desc = mmc_get_dev(0);
	}
	if (!mmc_desc || mmc_desc->type == DEV_TYPE_UNKNOWN ||
	    mmc_desc->blksz != 512)
		return;

	st->mmc_present = 1;
	st->mmc_block_size = 512;
	st->mmc_size = (u64)mmc_desc->lba * 512ULL;
	memcpy(st->mmc_version, "Octeon MMC/SD0: 0",
	       sizeof("Octeon MMC/SD0: 0"));
	reader.desc = mmc_desc;
	if (pa220_partition_scan(pa220_snapshot_mmc_read_sector, &reader,
				 (uint64_t)mmc_desc->lba, &table))
		return;
	if (table.status != PA220_PT_OK)
		return;
	pa220_partition_names(pa220_snapshot_mmc_read_sector, &reader, &table,
			      names, HTTP_HANDLER_PART_MAX);
	for (i = 0; i < table.count && i < HTTP_HANDLER_PART_MAX; i++) {
		struct http_handler_partition *out =
			&st->mmc_part[st->mmc_parts];
		const struct pa220_partition *p = &table.parts[i];

		memcpy(out->name, names[i], HTTP_HANDLER_PART_NAME_MAX);
		out->name[HTTP_HANDLER_PART_NAME_MAX - 1] = '\0';
		out->start = p->start_lba * 512ULL;
		out->size = p->sectors * 512ULL;
		out->index = p->index;
		st->mmc_parts++;
	}
}

void http_handler_storage_invalidate(void)
{
	pa220_snapshot_mmc_valid = 0;
}

void http_handler_storage_fill(struct http_handler_storage *storage)
{
	/* SPI once per boot; MMC once per boot and again after every
	 * invalidation.  Every call gets the cached snapshot copied back. */
	if (!storage)
		return;
	if (!pa220_snapshot_filled) {
		pa220_snapshot_filled = 1;
		pa220_snapshot_fill_spi(&pa220_snapshot);
	}
	if (!pa220_snapshot_mmc_valid) {
		pa220_snapshot_mmc_valid = 1;
		pa220_snapshot_fill_mmc(&pa220_snapshot);
	}
	memcpy(storage, &pa220_snapshot, sizeof(*storage));
}
