#ifndef PA220_HOST_EXT4FS_H
#define PA220_HOST_EXT4FS_H
/* Host shim (bare harness builds); the product build uses the real
 * ext4fs.h.  Every filesystem looks absent. */
#include <part.h>
static inline void ext4fs_set_blk_dev(block_dev_desc_t *rbdd,
				      disk_partition_t *info)
{
	(void)rbdd;
	(void)info;
}
static inline int ext4fs_mount(unsigned part_length)
{
	(void)part_length;
	return 0;
}
static inline int ext4fs_open(const char *filename)
{
	(void)filename;
	return -1;
}
static inline int ext4fs_read(char *buf, unsigned len)
{
	(void)buf;
	(void)len;
	return -1;
}
static inline void ext4fs_close(void)
{
}
#endif
