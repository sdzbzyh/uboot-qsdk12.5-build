#ifndef PA220_HOST_COMMON_H
#define PA220_HOST_COMMON_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <linux/types.h>
typedef unsigned char uchar;
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
int run_command(const char *cmd, int flag);
#endif
