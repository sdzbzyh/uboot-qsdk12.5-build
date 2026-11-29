#include <net/pa220_dhcpd_adapter.h>
#include <net/pa220_dhcpd_core.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { assertions++; if (!(x)) { failures++; \
	printf("FAIL line %d: %s\\n", __LINE__, #x); } } while (0)

static unsigned int assertions;
static unsigned int failures;

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void make_discover(uint8_t *p, size_t *len)
{
	size_t n = PA220_DHCPD_PACKET_MIN;

	memset(p, 0, PA220_DHCPD_PACKET_MAX);
	p[0] = 1; p[1] = 1; p[2] = 6;
	put32(p + 4, 0x12345678U);
	p[10] = 0x80; /* broadcast flag */
	p[28] = 0x02; p[29] = 0x11; p[30] = 0x22;
	p[31] = 0x33; p[32] = 0x44; p[33] = 0x55;
	put32(p + 236, 0x63825363U);
	p[n++] = 53; p[n++] = 1; p[n++] = 1; /* DISCOVER */
	p[n++] = 255;
	*len = n;
}

static uint8_t reply_type(const uint8_t *p, size_t n)
{
	size_t i = PA220_DHCPD_PACKET_MIN;
	while (i < n) {
		uint8_t code = p[i++], len;
		if (code == 0) continue;
		if (code == 255 || i >= n) break;
		len = p[i++];
		if ((size_t)len > n - i) break;
		if (code == 53 && len == 1) return p[i];
		i += len;
	}
	return 0;
}

static void test_udp_dispatch(void)
{
	struct pa220_dhcpd_state state;
	struct pa220_dhcpd_config config;
	uint8_t packet[PA220_DHCPD_PACKET_MAX], reply[PA220_DHCPD_REPLY_MAX];
	uint8_t mac[6] = {0};
	uint8_t frame[600], payload[264], before[600];
	size_t packet_len, reply_len = 0;
	uint32_t reply_dst = 0;
	unsigned int i;

	config.server_ip = 0xc0a80101U;
	config.netmask = 0xffffff00U;
	config.pool_start = 0xc0a80164U;
	config.pool_end = 0xc0a8016bU;
	config.lease_seconds = 3600U;
	CHECK(pa220_dhcpd_init(&state, &config) == 0);
	make_discover(packet, &packet_len);

	CHECK(pa220_dhcpd_udp_process(&state, packet, packet_len, 68, 67,
					 1000, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_REPLY);
	CHECK(reply_len > PA220_DHCPD_PACKET_MIN);
	CHECK(reply_type(reply, reply_len) == 2); /* OFFER */
	CHECK(reply_dst == 0xffffffffU);
	CHECK(reply[16] == 192 && reply[17] == 168 &&
	      reply[18] == 1 && reply[19] == 100);

	/* Upstream DHCP OFFER/ACK packets must be filtered, never forwarded. */
	CHECK(pa220_dhcpd_udp_process(&state, packet, packet_len, 67, 68,
					 1100, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_HANDLED);
	CHECK(reply_len == 0);
	CHECK(pa220_dhcpd_udp_process(&state, packet, packet_len, 67, 68,
					 1200, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_HANDLED);
	CHECK(pa220_dhcpd_udp_process(&state, packet, packet_len, 68, 9999,
					 1300, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_HANDLED);
	CHECK(pa220_dhcpd_udp_process(&state, packet, packet_len, 9999, 68,
					 1400, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_HANDLED);
	CHECK(pa220_dhcpd_udp_process(&state, packet, packet_len, 50000, 50001,
					 1500, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_NOT_HANDLED);
	CHECK(pa220_dhcpd_udp_process(&state, packet, 1, 68, 67,
					 1600, reply, sizeof(reply),
					 &reply_len, &reply_dst) ==
		PA220_DHCPD_UDP_HANDLED);
	CHECK(reply_len == 0);

	/* TX payload copy: exact fit succeeds; failures do not modify the frame. */
	for (i = 0; i < sizeof(frame); i++) frame[i] = 0xa5;
	for (i = 0; i < sizeof(payload); i++) payload[i] = (uint8_t)i;
	CHECK(pa220_dhcpd_tx_payload_copy(frame, sizeof(frame), 42,
					 payload, sizeof(payload)) == 0);
	CHECK(!memcmp(frame + 42, payload, sizeof(payload)));
	CHECK(frame[41] == 0xa5 && frame[306] == 0xa5);
	memcpy(before, frame, sizeof(frame));
	CHECK(pa220_dhcpd_tx_payload_copy(frame, sizeof(frame), 337,
					 payload, sizeof(payload)) == -1);
	CHECK(!memcmp(frame, before, sizeof(frame)));
	CHECK(pa220_dhcpd_tx_payload_copy(frame, sizeof(frame), 600,
					 payload, 1) == -1);
	CHECK(pa220_dhcpd_tx_payload_copy(frame, sizeof(frame), 0,
					 NULL, sizeof(payload)) == -1);
	CHECK(pa220_dhcpd_tx_payload_copy(frame, sizeof(frame), 0,
					 payload, 0) == -1);
	(void)mac;
}

int main(void)
{
	test_udp_dispatch();
	printf("DHCP UDP adapter: %u assertions, %u failures\\n",
	       assertions, failures);
	return failures ? 1 : 0;
}
