#ifndef PA220_HOST_STDIO_DEV_H
#define PA220_HOST_STDIO_DEV_H
#define MAX_FILES 3
struct stdio_dev { char name[16]; };
extern struct stdio_dev *stdio_devices[MAX_FILES];
#endif
