#ifndef PA220_HOST_MMC_H
#define PA220_HOST_MMC_H

/*
 * Host shim for the bare harness builds of cmd_pa220_web.c: the device-side
 * storage scan compiles against this minimal no-op surface so the whole
 * command file stays compilable outside PA220_WEB_HOST_TEST, matching the
 * self-contained style of the other shims here.  The bare binaries never
 * exercise the device scan on the host; the behavioural fixture lives in
 * test_upload.c (PA220_WEB_HOST_TEST), and the product build uses the real
 * mmc.h.
 */

#include <linux/types.h>

typedef unsigned long long lbaint_t;

#define DEV_TYPE_UNKNOWN 0xff

struct block_dev_desc {
	int dev;
	unsigned char type;
	unsigned int blksz;
	int log2blksz; /* v34 fix: real part.h field, see pa220_web_mmc_dev */
	lbaint_t lba;
	unsigned long (*block_read)(int dev, unsigned long start,
				    lbaint_t blkcnt, void *buffer);
	/* K8: the eMMC install writer needs the write op on host builds. */
	unsigned long (*block_write)(int dev, unsigned long start,
				     lbaint_t blkcnt, const void *buffer);
	/* K8 v25: one bulk erase per armed plan before the first chunk. */
	unsigned long (*block_erase)(int dev, unsigned long start,
				     lbaint_t blkcnt);
};
typedef struct block_dev_desc block_dev_desc_t;

struct mmc;

static inline struct mmc *find_mmc_device(int dev_num)
{
	(void)dev_num;
	return 0;
}

static inline int mmc_init(struct mmc *mmc)
{
	(void)mmc;
	return -1;
}

static inline block_dev_desc_t *mmc_get_dev(int dev)
{
	(void)dev;
	return 0;
}

#endif
