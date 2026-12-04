/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * P9-1: uBootEnter-compatible network interruption of autoboot (PA-220).
 *
 * The listener is strictly limited to the autoboot window.  It selects the
 * physical MGT interface octrgmii0, answers one broadcast UDP request with
 * the fixed reply payload, and hands every resource back before the CLI is
 * entered.  There is no remote command execution: the only observable
 * effects are the abort decision, one UDP reply, and console messages.
 *
 * Host tests compile this file with PA220_UBOOTENTER_HOST_TEST and provide
 * the U-Boot network/env surface as stubs (tests/host/pa220-ubootenter/).
 */
#ifdef PA220_UBOOTENTER_HOST_TEST
#include "pa220_ubootenter_host.h"
#else
#include <common.h>
#include <net.h>
#include <net/pa220_maintenance.h>
#endif
#include <net/pa220_ubootenter.h>

#ifndef PA220_UBOOTENTER_HOST_TEST
/* The listener branch reads gd->bd for eth_init(); the host test shim binds
 * `gd` to its own global instead.  The explicit include mirrors
 * http_handler_uboot.c: not every host shim pulls asm/global_data.h through
 * common.h, and GCC 14 turns the resulting implicit-int into an error. */
#include <asm/global_data.h>
DECLARE_GLOBAL_DATA_PTR;
#endif

/* The listener needs a real autoboot window: RAM-test builds (0008) undefine
 * CONFIG_BOOTDELAY, so this file compiles to inert stubs there. */
#if defined(CONFIG_PA220_UBOOTENTER) && defined(CONFIG_BOOTDELAY) && \
	CONFIG_BOOTDELAY > 0

#define PA220_UBOOTENTER_IFACE		"octrgmii0"
#define PA220_UBOOTENTER_REQ_MAGIC	"UBOOT:ABORT"
#define PA220_UBOOTENTER_RPL_MAGIC	"UBOOT:ABORTED"
#define PA220_UBOOTENTER_ETHACT_MAX	32

enum pa220_ubootenter_state {
	PA220_UBOOTENTER_IDLE = 0,
	PA220_UBOOTENTER_LISTENING
};

static enum pa220_ubootenter_state window_state;
static int permanently_disabled;
static int triggered;
static int eth_started;
static int handler_saved;
static rxhand_f *previous_udp_handler;
static int changed_ethact;
static int had_ethact;
static char saved_ethact[PA220_UBOOTENTER_ETHACT_MAX];

/* Valid request datagram: exactly eleven payload bytes, request port. */
static void pa220_ubootenter_udp_rx(uchar *pkt, unsigned dest,
				    IPaddr_t sip, unsigned src, unsigned len)
{
	uchar *payload;

	(void)src;
	(void)sip;	/* used only in the console message */
	if (dest != PA220_UBOOTENTER_REQ_PORT)
		return;
	if (len != sizeof(PA220_UBOOTENTER_REQ_MAGIC) - 1 ||
	    memcmp(pkt, PA220_UBOOTENTER_REQ_MAGIC, len))
		return;
	if (triggered)
		return;
	if (!NetTxPacket)
		return;

	/* Broadcast reply: no ARP for the unconfigured requester is needed. */
	payload = (uchar *)NetTxPacket + NetEthHdrSize() + IP_UDP_HDR_SIZE;
	memcpy(payload, PA220_UBOOTENTER_RPL_MAGIC,
	       sizeof(PA220_UBOOTENTER_RPL_MAGIC) - 1);
	if (NetSendUDPPacket(NULL, 0xFFFFFFFF, PA220_UBOOTENTER_RPL_PORT,
			     PA220_UBOOTENTER_REQ_PORT,
			     sizeof(PA220_UBOOTENTER_RPL_MAGIC) - 1) < 0)
		return;
	triggered = 1;
	/* u-boot 2013.07 printf has no %pI4; IPaddr_t on the big-endian
	 * target carries the first octet in the high byte (string_to_ip
	 * returns htonl() of the dotted-decimal value). */
	printf("\npa220 ubootenter: UBOOT:ABORT from %d.%d.%d.%d; "
	       "replied UBOOT:ABORTED, maintenance address %d.%d.%d.%d\n",
	       (int)((sip >> 24) & 0xff), (int)((sip >> 16) & 0xff),
	       (int)((sip >> 8) & 0xff), (int)(sip & 0xff),
	       (int)((NetOurIP >> 24) & 0xff), (int)((NetOurIP >> 16) & 0xff),
	       (int)((NetOurIP >> 8) & 0xff), (int)(NetOurIP & 0xff));
}

/* Give back everything a window start may have acquired. */
static void pa220_ubootenter_release(void)
{
	if (handler_saved) {
		net_set_udp_handler(previous_udp_handler);
		previous_udp_handler = NULL;
		handler_saved = 0;
	}
	if (eth_started) {
		eth_halt();
		eth_started = 0;
	}
	if (changed_ethact) {
		/* Restore the pre-window value; a NULL value unsets it. */
		(void)setenv("ethact", had_ethact ? saved_ethact : NULL);
		changed_ethact = 0;
	}
	had_ethact = 0;
}

/* One-time window setup.  Any failure latches the module off for this boot. */
static void pa220_ubootenter_window_start(void)
{
	struct eth_device *dev;
	const char *saved;

	if (!eth_get_dev_by_name(PA220_UBOOTENTER_IFACE)) {
		puts("pa220 ubootenter: MGT octrgmii0 not registered; "
		     "listener disabled\n");
		permanently_disabled = 1;
		return;
	}
	saved = getenv("ethact");
	if (saved) {
		if (strlen(saved) >= sizeof(saved_ethact)) {
			puts("pa220 ubootenter: ethact too long to restore "
			     "safely; listener disabled\n");
			permanently_disabled = 1;
			return;
		}
		memcpy(saved_ethact, saved, strlen(saved) + 1);
		had_ethact = 1;
	}
	if (!had_ethact || strcmp(saved_ethact, PA220_UBOOTENTER_IFACE)) {
		if (setenv("ethact", PA220_UBOOTENTER_IFACE)) {
			puts("pa220 ubootenter: cannot select MGT interface; "
			     "listener disabled\n");
			permanently_disabled = 1;
			return;
		}
		changed_ethact = 1;
	}
	eth_set_current();
	net_init();
	eth_halt();
	eth_set_current();
	dev = eth_get_dev();
	if (!dev || strcmp(dev->name, PA220_UBOOTENTER_IFACE)) {
		puts("pa220 ubootenter: current device is not octrgmii0; "
		     "listener disabled\n");
		goto fail;
	}
	eth_started = eth_init(gd->bd) >= 0;
	if (!eth_started) {
		puts("pa220 ubootenter: Ethernet initialization failed; "
		     "listener disabled\n");
		goto fail;
	}
	/* eth_init() may change the device; re-check before listening. */
	dev = eth_get_dev();
	if (!dev || strcmp(dev->name, PA220_UBOOTENTER_IFACE)) {
		puts("pa220 ubootenter: interface changed during "
		     "initialization; listener disabled\n");
		goto fail;
	}
	/* Refresh NetOurIP/NetOurEther from the environment. */
	net_init();
	if (!NetOurIP) {
		/* Match the maintenance fallback the Web service will use;
		 * this only affects the reply source, never the environment. */
		NetOurIP = string_to_ip(PA220_UBOOTENTER_FALLBACK_IP);
	}
	previous_udp_handler = net_get_udp_handler();
	handler_saved = 1;
	net_set_udp_handler(pa220_ubootenter_udp_rx);
	window_state = PA220_UBOOTENTER_LISTENING;
	puts("pa220 ubootenter: listening on MGT octrgmii0 UDP 37541 for "
	     "UBOOT:ABORT\n");
	return;

fail:
	pa220_ubootenter_release();
	permanently_disabled = 1;
}

int pa220_ubootenter_poll(void)
{
	int length;

	if (permanently_disabled)
		return 0;
	if (window_state != PA220_UBOOTENTER_LISTENING)
		pa220_ubootenter_window_start();
	if (window_state != PA220_UBOOTENTER_LISTENING)
		return 0;
	if (triggered)
		return 1;
	/* One no-wait work item per call; dispatches via NetReceive. */
	length = pa220_octeon_mgt_rx();
	if (length < 0) {
		puts("pa220 ubootenter: MGT receive mismatch; listener "
		     "stopped\n");
		pa220_ubootenter_release();
		window_state = PA220_UBOOTENTER_IDLE;
		permanently_disabled = 1;
		return 0;
	}
	return triggered;
}

void pa220_ubootenter_window_end(int aborted)
{
	int was_listening = window_state == PA220_UBOOTENTER_LISTENING;

	if (window_state == PA220_UBOOTENTER_IDLE && !handler_saved &&
	    !eth_started && !changed_ethact)
		return;
	pa220_ubootenter_release();
	window_state = PA220_UBOOTENTER_IDLE;
	triggered = 0;
	if (was_listening) {
		puts("pa220 ubootenter: window closed (");
		if (aborted)
			puts("autoboot aborted by UBOOT:ABORT)\n");
		else
			puts("no valid request received)\n");
	}
}

#else /* no autoboot window */

int pa220_ubootenter_poll(void)
{
	return 0;
}

void pa220_ubootenter_window_end(int aborted)
{
	(void)aborted;
}

#endif /* autoboot window listener */
