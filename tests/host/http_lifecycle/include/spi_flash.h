#ifndef PA220_HOST_SPI_FLASH_H
#define PA220_HOST_SPI_FLASH_H

/*
 * Host shim for the bare harness builds of cmd_pa220_web.c: the K7.5(A)
 * backup export compiles its device-side SPI read against this minimal
 * no-op surface, matching the self-contained style of the other shims
 * here.  The bare binaries never exercise flash reads on the host (the
 * probe returns NULL and the fill reports an error); behavioural backup
 * coverage lives in test_backup.c (PA220_WEB_HOST_TEST), and the product
 * build uses the real spi_flash.h.
 */

#include <linux/types.h>
#include <stddef.h>

#define SPI_MODE_0 0

struct spi_flash {
	u32 size;
	u32 page_size;
	u32 sector_size;
	u32 erase_size;
	u8 erase_cmd; /* v32: block-erase override (real struct field) */
	int (*read)(struct spi_flash *flash, u32 offset, size_t len,
		    void *buf);
	int (*write)(struct spi_flash *flash, u32 offset, size_t len,
		     const void *buf);
	int (*erase)(struct spi_flash *flash, u32 offset, size_t len);
};

static inline struct spi_flash *spi_flash_probe(unsigned int bus,
						unsigned int cs,
						unsigned int max_hz,
						unsigned int spi_mode)
{
	(void)bus;
	(void)cs;
	(void)max_hz;
	(void)spi_mode;
	return 0;
}

#endif
