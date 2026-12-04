// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2026 chenxin527. All Rights Reserved.
 *
 * This file is part of the project uboot-qsdk12.5-build
 *
 * Captured-output helper for the PA-220 web terminal (webterm).
 * Ported from uBootKit (chenxin527/uboot-qsdk12.5-build) lib/capture.c.
 * The console redirection hook (GD_FLG_CAPTURE) is wired into the
 * PA-220 u-boot core via patches/pa220/0017-pa220-console-capture.patch.
 */

#ifndef _CAPTURE_H_
#define _CAPTURE_H_

void capture_putc(const char c);
void capture_puts(const char *s);

int call_func_capture(int (*func)(void *), void *arg,
            char *buf, size_t buf_size, size_t *len);

#endif /* _CAPTURE_H_ */
