/* Host shim for the bare harness builds of cmd_pa220_web.c: the
 * K8 v27 /webterm/upload file-info block computes an MD5 over the
 * drained file payload.  The device build uses the real U-Boot
 * u-boot/md5.h; this minimal surface keeps the command file
 * compilable outside the target tree. */
#ifndef _HOST_SHIM_MD5_H
#define _HOST_SHIM_MD5_H

void md5(unsigned char *input, int len, unsigned char output[16]);

#endif /* _HOST_SHIM_MD5_H */
