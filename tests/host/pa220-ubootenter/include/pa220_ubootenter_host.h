/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef PA220_UBOOTENTER_HOST_H
#define PA220_UBOOTENTER_HOST_H

/* Host-only shim replacing the U-Boot surface used by pa220_ubootenter.c.
 * Compile the production file with -DPA220_UBOOTENTER_HOST_TEST so it
 * includes this header instead of <common.h>/<net.h>. */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

typedef uint32_t u32;
typedef uint8_t u8;
typedef unsigned char uchar;
typedef u32 IPaddr_t;

#ifdef PA220_UBOOTENTER_HOST_NOOP
/* Leave CONFIG_PA220_UBOOTENTER undefined: exercise the stub branch. */
#else
#define CONFIG_PA220_UBOOTENTER 1
#define CONFIG_BOOTDELAY 5
#endif

typedef void rxhand_f(uchar *pkt, unsigned dport, IPaddr_t sip,
		      unsigned sport, unsigned len);

struct bd_info {
	int unused;
};

struct eth_device {
	char name[16];
	u8 enetaddr[6];
	int state;
};

struct global_data {
	struct bd_info *bd;
};

extern struct global_data pa220_host_gd;
#define gd (&pa220_host_gd)

/* U-Boot globals used by the module. */
extern IPaddr_t NetOurIP;
extern uchar *NetTxPacket;

#define IP_UDP_HDR_SIZE 28
#define PA220_HOST_ETH_HDR_SIZE 14

IPaddr_t string_to_ip(const char *s);
int NetEthHdrSize(void);
int NetSendUDPPacket(uchar *ether, IPaddr_t dest, int dport, int sport,
		     int payload_len);
rxhand_f *net_get_udp_handler(void);
void net_set_udp_handler(rxhand_f *handler);
void net_init(void);
void eth_halt(void);
void eth_set_current(void);
struct eth_device *eth_get_dev(void);
struct eth_device *eth_get_dev_by_name(const char *name);
int eth_init(struct bd_info *bd);
int pa220_octeon_mgt_rx(void);

char *pa220_host_getenv(const char *name);
int pa220_host_setenv(const char *name, const char *value);
#define getenv pa220_host_getenv
#define setenv pa220_host_setenv

/* Silence the module's console output in host tests; assertions use stderr. */
#define printf(...) ((void)0)
#define puts(s) ((void)0)

#endif /* PA220_UBOOTENTER_HOST_H */
