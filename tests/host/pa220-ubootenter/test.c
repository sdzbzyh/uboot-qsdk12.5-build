/* SPDX-License-Identifier: GPL-2.0+ */
/* Host regression for the P9-1 ubootenter listener module.
 * The production file pa220_ubootenter.c is compiled verbatim against the
 * host shim.  Each scenario runs in its own process because a disabled
 * listener is latched for the whole boot by design. */
#include "pa220_ubootenter_host.h"
#include <net/pa220_ubootenter.h>

/* ---- stub state ---- */
#define MAX_ENV 16
struct env_slot {
	char name[32];
	char value[64];
	int used;
};
static struct env_slot env_slots[MAX_ENV];
static int env_fail_next;

#ifndef PA220_UBOOTENTER_HOST_NOOP
static struct eth_device mgt_dev = { "octrgmii0", { 0x08, 0x30, 0x6b,
						     0xe1, 0xbe, 0x08 }, 0 };
static struct eth_device other_dev = { "octrgmii1", { 0x02, 0x11, 0x22,
						      0x33, 0x44, 0x55 }, 0 };
#endif /* !PA220_UBOOTENTER_HOST_NOOP */
static struct eth_device *registered[4];
static int registered_count;
static struct eth_device *current_dev;
static int eth_init_result;	/* 1 = success, 0 = failure */
static int eth_init_calls;
static int eth_halt_calls;
static const char *post_init_name;	/* NULL keeps current_dev */

static rxhand_f *udp_handler;

static uchar tx_buffer[1600];
static uchar *tx_packet;

struct send_record {
	IPaddr_t dest;
	int dport;
	int sport;
	int len;
	uchar payload[64];
};
static struct send_record sends[8];
static int send_count;

struct injected_packet {
	uchar payload[64];
	unsigned len;
	unsigned dport;
	IPaddr_t sip;
	unsigned sport;
};
static struct injected_packet injections[16];
static unsigned inject_head, inject_tail;
static int mgt_rx_result_override;	/* 0 = normal, negative = mismatch */

static IPaddr_t env_ipaddr;	/* what net_init() derives from env */

/* ---- stub implementations ---- */
IPaddr_t NetOurIP;
uchar *NetTxPacket;
struct global_data pa220_host_gd;

static struct env_slot *env_find(const char *name)
{
	int i;
	for (i = 0; i < MAX_ENV; i++)
		if (env_slots[i].used && !strcmp(env_slots[i].name, name))
			return &env_slots[i];
	return NULL;
}

char *pa220_host_getenv(const char *name)
{
	struct env_slot *slot = env_find(name);
	return slot ? slot->value : NULL;
}

int pa220_host_setenv(const char *name, const char *value)
{
	struct env_slot *slot;
	if (env_fail_next) {
		env_fail_next = 0;
		return -1;
	}
	slot = env_find(name);
	if (!value) {
		if (slot)
			slot->used = 0;
		return 0;
	}
	if (!slot) {
		int i;
		for (i = 0; i < MAX_ENV; i++)
			if (!env_slots[i].used) {
				slot = &env_slots[i];
				break;
			}
		if (!slot)
			return -1;
		slot->used = 1;
		snprintf(slot->name, sizeof(slot->name), "%s", name);
	}
	snprintf(slot->value, sizeof(slot->value), "%s", value);
	return 0;
}

IPaddr_t string_to_ip(const char *s)
{
	unsigned b[4] = { 0, 0, 0, 0 };
	int part = 0;
	while (*s && part < 4) {
		if (*s == '.') {
			part++;
		} else if (*s >= '0' && *s <= '9') {
			b[part] = b[part] * 10 + (unsigned)(*s - '0');
		} else {
			return 0;
		}
		s++;
	}
	if (part != 3)
		return 0;
	return (b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
}

int NetEthHdrSize(void)
{
	return PA220_HOST_ETH_HDR_SIZE;
}

int NetSendUDPPacket(uchar *ether, IPaddr_t dest, int dport, int sport,
		     int payload_len)
{
	struct send_record *record;
	(void)ether;
	if (!tx_packet || send_count >= (int)(sizeof(sends) / sizeof(sends[0])))
		return -1;
	record = &sends[send_count++];
	record->dest = dest;
	record->dport = dport;
	record->sport = sport;
	record->len = payload_len;
	memcpy(record->payload,
	       tx_packet + PA220_HOST_ETH_HDR_SIZE + IP_UDP_HDR_SIZE,
	       payload_len < (int)sizeof(record->payload) ?
	       payload_len : (int)sizeof(record->payload));
	return 0;
}

rxhand_f *net_get_udp_handler(void)
{
	return udp_handler;
}

void net_set_udp_handler(rxhand_f *handler)
{
	udp_handler = handler;
}

void net_init(void)
{
	if (!tx_packet) {
		memset(tx_buffer, 0, sizeof(tx_buffer));
		tx_packet = tx_buffer + 3;	/* mimic PKTALIGN offset */
	}
	NetTxPacket = tx_packet;
	NetOurIP = env_ipaddr;
}

void eth_halt(void)
{
	eth_halt_calls++;
	if (current_dev)
		current_dev->state = 0;
}

void eth_set_current(void)
{
	if (registered_count && !current_dev)
		current_dev = registered[0];
}

struct eth_device *eth_get_dev(void)
{
	return current_dev;
}

struct eth_device *eth_get_dev_by_name(const char *name)
{
	int i;
	for (i = 0; i < registered_count; i++)
		if (!strcmp(registered[i]->name, name))
			return registered[i];
	return NULL;
}

int eth_init(struct bd_info *bd)
{
	(void)bd;
	eth_init_calls++;
	if (!eth_init_result)
		return -1;
	if (current_dev)
		current_dev->state = 2;
	if (post_init_name) {
		struct eth_device *dev = eth_get_dev_by_name(post_init_name);
		if (dev)
			current_dev = dev;
	}
	return 0;
}

int pa220_octeon_mgt_rx(void)
{
	if (mgt_rx_result_override < 0)
		return mgt_rx_result_override;
	if (inject_head >= inject_tail)
		return 0;
	if (udp_handler) {
		struct injected_packet *packet = &injections[inject_head];
		udp_handler(packet->payload, packet->dport, packet->sip,
			    packet->sport, packet->len);
	}
	inject_head++;
	return 1;
}

/* ---- test helpers ---- */
static unsigned checks;
#define CHECK(c) do { checks++; if (!(c)) { \
	fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #c); \
	return 1; } } while (0)

#ifndef PA220_UBOOTENTER_HOST_NOOP
static void reset_all(void)
{
	memset(env_slots, 0, sizeof(env_slots));
	env_fail_next = 0;
	registered_count = 0;
	current_dev = NULL;
	eth_init_result = 1;
	eth_init_calls = 0;
	eth_halt_calls = 0;
	post_init_name = NULL;
	udp_handler = NULL;
	memset(tx_buffer, 0, sizeof(tx_buffer));
	tx_packet = NULL;
	send_count = 0;
	inject_head = inject_tail = 0;
	mgt_rx_result_override = 0;
	env_ipaddr = 0;
	NetOurIP = 0;
	NetTxPacket = NULL;
}

static void inject_request(void)
{
	struct injected_packet *packet = &injections[inject_tail++];
	memcpy(packet->payload, "UBOOT:ABORT", 11);
	packet->len = 11;
	packet->dport = 37541;
	packet->sip = 0;	/* requester without an address */
	packet->sport = 40508;
}

static void start_window(void)
{
	registered[registered_count++] = &mgt_dev;
	current_dev = &mgt_dev;
}

/* Core scenarios that never latch the module off (one process). */
static int run_core(void)
{
	struct send_record *reply;

	reset_all();
	/* T1: wrong port, payload and length never trigger a reply. */
	start_window();
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(eth_init_calls == 1 && udp_handler != NULL);
	injections[inject_tail].dport = 37542;
	memcpy(injections[inject_tail].payload, "UBOOT:ABORT", 11);
	injections[inject_tail].len = 11;
	inject_tail++;
	CHECK(pa220_ubootenter_poll() == 0 && send_count == 0);
	injections[inject_tail].dport = 37541;
	memcpy(injections[inject_tail].payload, "UBOOT:ABORTX", 12);
	injections[inject_tail].len = 12;
	inject_tail++;
	CHECK(pa220_ubootenter_poll() == 0 && send_count == 0);
	injections[inject_tail].dport = 37541;
	memcpy(injections[inject_tail].payload, "UBOOT:ABOR", 10);
	injections[inject_tail].len = 10;
	inject_tail++;
	CHECK(pa220_ubootenter_poll() == 0 && send_count == 0);
	pa220_ubootenter_window_end(0);
	CHECK(udp_handler == NULL && eth_halt_calls == 2);
	CHECK(getenv("ethact") == NULL);	/* restored (was unset) */
	/* T14: window_end without any window is a no-op. */
	pa220_ubootenter_window_end(1);
	CHECK(send_count == 0 && getenv("ethact") == NULL);

	/* T2/T3: valid request triggers exactly one exact reply. */
	reset_all();
	start_window();
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(NetOurIP == 0xC0A80101u);	/* fallback 192.168.1.1 */
	inject_request();
	CHECK(pa220_ubootenter_poll() == 1);
	CHECK(send_count == 1);
	reply = &sends[0];
	CHECK(reply->dest == 0xFFFFFFFFu && reply->dport == 37540 &&
	      reply->sport == 37541 && reply->len == 13);
	CHECK(reply->payload[0] == 'U' && reply->payload[12] == 'D' &&
	      memcmp(reply->payload, "UBOOT:ABORTED", 13) == 0);
	inject_request();
	CHECK(pa220_ubootenter_poll() == 1);	/* still aborting */
	CHECK(send_count == 1);			/* but no second reply */
	pa220_ubootenter_window_end(1);
	CHECK(udp_handler == NULL && eth_halt_calls == 2);

	/* T4: preset ipaddr survives net_init refresh; no fallback. */
	reset_all();
	start_window();
	env_ipaddr = 0xC0A801FEu;
	setenv("ipaddr", "192.168.1.254");
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(NetOurIP == 0xC0A801FEu);
	inject_request();
	CHECK(pa220_ubootenter_poll() == 1 && send_count == 1);
	pa220_ubootenter_window_end(1);
	CHECK(getenv("ipaddr") != NULL &&	/* untouched */
	      strcmp(getenv("ipaddr"), "192.168.1.254") == 0);

	/* T5: expired window re-arms cleanly for a later window. */
	reset_all();
	start_window();
	CHECK(pa220_ubootenter_poll() == 0 && send_count == 0);
	pa220_ubootenter_window_end(0);
	CHECK(udp_handler == NULL);
	CHECK(pa220_ubootenter_poll() == 0);	/* new window started */
	CHECK(udp_handler != NULL && eth_init_calls == 2);
	inject_request();
	CHECK(pa220_ubootenter_poll() == 1 && send_count == 1);
	pa220_ubootenter_window_end(1);

	/* T6: previously set ethact is restored exactly. */
	reset_all();
	start_window();
	setenv("ethact", "octrgmii1");
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(current_dev == &mgt_dev);
	pa220_ubootenter_window_end(0);
	CHECK(getenv("ethact") != NULL &&
	      strcmp(getenv("ethact"), "octrgmii1") == 0);

	/* T7: ethact already octrgmii0 does not dirty the environment. */
	reset_all();
	start_window();
	setenv("ethact", "octrgmii0");
	CHECK(pa220_ubootenter_poll() == 0);
	pa220_ubootenter_window_end(0);
	CHECK(strcmp(getenv("ethact"), "octrgmii0") == 0);

	printf("pa220_ubootenter core: %u checks, 0 failures\n", checks);
	return 0;
}

/* Each of the following latches the module off; isolated per process. */
static int run_missing_iface(void)
{
	reset_all();
	registered[registered_count++] = &other_dev;
	current_dev = &other_dev;
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(eth_init_calls == 0 && send_count == 0 &&
	      getenv("ethact") == NULL);
	inject_request();
	CHECK(pa220_ubootenter_poll() == 0 && send_count == 0);
	printf("pa220_ubootenter missing-iface: %u checks, 0 failures\n",
	       checks);
	return 0;
}

static int run_init_fail(void)
{
	reset_all();
	start_window();
	eth_init_result = 0;
	CHECK(pa220_ubootenter_poll() == 0);
	/* Only the pre-init halt ran; release() must not halt again because
	 * eth_started stayed 0. */
	CHECK(eth_halt_calls == 1 && getenv("ethact") == NULL);
	CHECK(pa220_ubootenter_poll() == 0 && eth_init_calls == 1);
	printf("pa220_ubootenter init-fail: %u checks, 0 failures\n", checks);
	return 0;
}

static int run_iface_switch(void)
{
	reset_all();
	start_window();
	registered[registered_count++] = &other_dev;
	post_init_name = "octrgmii1";
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(eth_halt_calls == 2 && getenv("ethact") == NULL);
	CHECK(pa220_ubootenter_poll() == 0 && eth_init_calls == 1);
	printf("pa220_ubootenter iface-switch: %u checks, 0 failures\n",
	       checks);
	return 0;
}

static int run_long_ethact(void)
{
	reset_all();
	start_window();
	setenv("ethact", "0123456789012345678901234567890123456789");
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(getenv("ethact") != NULL);
	CHECK(strstr(getenv("ethact"), "0123456789") != NULL);
	CHECK(eth_init_calls == 0);
	printf("pa220_ubootenter long-ethact: %u checks, 0 failures\n",
	       checks);
	return 0;
}

static int run_rx_mismatch(void)
{
	reset_all();
	start_window();
	CHECK(pa220_ubootenter_poll() == 0);
	mgt_rx_result_override = -1;
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(udp_handler == NULL && eth_halt_calls == 2);
	CHECK(pa220_ubootenter_poll() == 0 && eth_init_calls == 1);
	printf("pa220_ubootenter rx-mismatch: %u checks, 0 failures\n",
	       checks);
	return 0;
}

static int run_setenv_fail(void)
{
	reset_all();
	start_window();
	env_fail_next = 1;
	CHECK(pa220_ubootenter_poll() == 0);
	CHECK(eth_init_calls == 0 && getenv("ethact") == NULL);
	printf("pa220_ubootenter setenv-fail: %u checks, 0 failures\n",
	       checks);
	return 0;
}
#endif /* !PA220_UBOOTENTER_HOST_NOOP */

#ifdef PA220_UBOOTENTER_HOST_NOOP
/* Without CONFIG_PA220_UBOOTENTER the module is a no-op. */
int main(void)
{
	CHECK(pa220_ubootenter_poll() == 0);
	pa220_ubootenter_window_end(1);
	CHECK(pa220_ubootenter_poll() == 0);
	printf("pa220_ubootenter noop build: %u checks, 0 failures\n", checks);
	return 0;
}
#else
int main(int argc, char **argv)
{
	const char *scenario = argc > 1 ? argv[1] : "core";

	if (!strcmp(scenario, "core"))
		return run_core();
	if (!strcmp(scenario, "missing-iface"))
		return run_missing_iface();
	if (!strcmp(scenario, "init-fail"))
		return run_init_fail();
	if (!strcmp(scenario, "iface-switch"))
		return run_iface_switch();
	if (!strcmp(scenario, "long-ethact"))
		return run_long_ethact();
	if (!strcmp(scenario, "rx-mismatch"))
		return run_rx_mismatch();
	if (!strcmp(scenario, "setenv-fail"))
		return run_setenv_fail();
	fprintf(stderr, "unknown scenario: %s\n", scenario);
	return 2;
}
#endif
