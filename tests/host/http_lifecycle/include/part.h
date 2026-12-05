#ifndef PA220_HOST_PART_H
#define PA220_HOST_PART_H
/* Host shim (bare harness builds): v34 kernel probe / pa220boot compile
 * against this no-op surface; the product build uses the real part.h. */
#include <mmc.h>
typedef struct disk_partition {
	lbaint_t start;
	lbaint_t size;
	unsigned long blksz;
} disk_partition_t;
static inline int get_partition_info(block_dev_desc_t *dev_desc, int part,
				     disk_partition_t *info)
{
	(void)dev_desc;
	(void)part;
	(void)info;
	return -1;
}
#endif
