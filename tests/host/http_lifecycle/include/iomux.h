#ifndef PA220_HOST_IOMUX_H
#define PA220_HOST_IOMUX_H
#include <stdio_dev.h>
extern struct stdio_dev **console_devices[MAX_FILES];
extern int cd_count[MAX_FILES];
#endif
