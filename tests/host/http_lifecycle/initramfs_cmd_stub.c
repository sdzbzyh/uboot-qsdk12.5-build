/*
 * Strong run_command stub for the initramfs host test.  The weak
 * fallback inside cmd_pa220_web.c is discarded at link time in favour
 * of this one, so the test can capture the boot command the initramfs
 * flow fires after the /result response drains.
 * SPDX-License-Identifier: GPL-2.0+
 */
#include <stdio.h>

char initramfs_cmd_stub[128];
unsigned initramfs_cmd_stub_count;

int run_command(const char *cmd, int flag)
{
 (void)flag;
 initramfs_cmd_stub_count++;
 snprintf(initramfs_cmd_stub, sizeof(initramfs_cmd_stub), "%s",
          cmd ? cmd : "");
 return 0;
}
