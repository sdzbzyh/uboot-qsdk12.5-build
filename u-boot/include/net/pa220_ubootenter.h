/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __PA220_UBOOTENTER_H__
#define __PA220_UBOOTENTER_H__

/*
 * P9-1: uBootEnter-compatible network interruption of autoboot (PA-220 only).
 *
 * During the autoboot window the board polls only the physical MGT interface
 * "octrgmii0" for a broadcast UDP datagram on port 37541 whose payload is
 * exactly "UBOOT:ABORT".  On the first valid request it replies once with
 * "UBOOT:ABORTED" to UDP port 37540 (broadcast, from the maintenance address
 * or the 192.168.1.1 fallback) and reports that autoboot must abort.
 *
 * The trigger only cancels autoboot and lets the normal CLI entry path start
 * the RAM-only maintenance services.  It never executes commands remotely,
 * never writes the environment or any storage, and never answers on another
 * interface.  The listener owns no resource that the P4-7 service would
 * later need: at window end the UDP handler, the Ethernet device and any
 * changed environment variable are restored before the CLI is entered.
 */

/* uBootEnter protocol constants (chenxin527/uBootEnter uBootEnter.py). */
#define PA220_UBOOTENTER_REQ_PORT	37541
#define PA220_UBOOTENTER_RPL_PORT	37540

/* Maintenance address the Web service will use when ipaddr is unset. */
#define PA220_UBOOTENTER_FALLBACK_IP	"192.168.1.1"

/*
 * Poll once for an abort request.  Returns 1 only when a valid request was
 * received this window (the caller must abort autoboot), 0 otherwise.
 * The first call initializes the MGT listener; failures latch the module
 * off for the rest of the boot and always return 0.
 */
int pa220_ubootenter_poll(void);

/*
 * Close the listening window: stop receiving, restore the saved ethact
 * environment value and leave Ethernet stopped.  Called for both outcomes
 * (aborted or expired) exactly once per window.  Safe when the window never
 * opened.  Forwards the abort decision unchanged.
 */
void pa220_ubootenter_window_end(int aborted);

#endif /* __PA220_UBOOTENTER_H__ */
