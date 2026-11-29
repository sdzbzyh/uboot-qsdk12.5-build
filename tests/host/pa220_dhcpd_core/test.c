#include <net/pa220_dhcpd_core.h>

#include <stdio.h>
#include <string.h>

#define CHECK(x) do { assertions++; if (!(x)) { failures++; \
	printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static unsigned int assertions;
static unsigned int failures;

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static struct pa220_dhcpd_config default_config(void)
{
	struct pa220_dhcpd_config c;

	c.server_ip = 0xc0a80101U;
	c.netmask = 0xffffff00U;
	c.pool_start = 0xc0a80164U;
	c.pool_end = 0xc0a8016bU;
	c.lease_seconds = 3600;
	return c;
}

static size_t make_request(uint8_t *p, uint8_t type, const uint8_t mac[6],
			   uint32_t ciaddr, uint32_t requested_ip,
			   uint32_t server_id)
{
	size_t n = PA220_DHCPD_PACKET_MIN;

	memset(p, 0, PA220_DHCPD_PACKET_MAX);
	p[0] = 1;
	p[1] = 1;
	p[2] = 6;
	p[4] = 0x12;
	p[5] = 0x34;
	p[6] = 0x56;
	p[7] = 0x78;
	p[10] = 0x80;
	put32(p + 12, ciaddr);
	memcpy(p + 28, mac, 6);
	put32(p + 236, 0x63825363U);
	p[n++] = 53;
	p[n++] = 1;
	p[n++] = type;
	if (requested_ip) {
		p[n++] = 50;
		p[n++] = 4;
		put32(p + n, requested_ip);
		n += 4;
	}
	if (server_id) {
		p[n++] = 54;
		p[n++] = 4;
		put32(p + n, server_id);
		n += 4;
	}
	p[n++] = 255;
	return n;
}

static int process(struct pa220_dhcpd_state *s, uint8_t *req, size_t req_len,
		   uint32_t now, uint8_t *reply, size_t cap,
		   size_t *reply_len, uint32_t *dst)
{
	return pa220_dhcpd_process(s, req, req_len, 68, 67, now,
				   reply, cap, reply_len, dst);
}

static uint8_t reply_type(const uint8_t *p, size_t n)
{
	size_t i = PA220_DHCPD_PACKET_MIN;

	while (i < n) {
		uint8_t code = p[i++], len;
		if (code == 0)
			continue;
		if (code == 255 || i >= n)
			break;
		len = p[i++];
		if ((size_t)len > n - i)
			break;
		if (code == 53 && len == 1)
			return p[i];
		i += len;
	}
	return 0;
}

static void test_config(void)
{
	struct pa220_dhcpd_config c = default_config();

	CHECK(pa220_dhcpd_validate_config(&c) == 0);
	c.netmask = 0xff00ff00U;
	CHECK(pa220_dhcpd_validate_config(&c) != 0);
	c = default_config();
	c.pool_end = 0xc0a8016cU;
	CHECK(pa220_dhcpd_validate_config(&c) != 0);
	c = default_config();
	c.pool_start = c.server_ip;
	CHECK(pa220_dhcpd_validate_config(&c) != 0);
	c = default_config();
	c.pool_start = 0xc0a80100U;
	CHECK(pa220_dhcpd_validate_config(&c) != 0);
	c = default_config();
	c.lease_seconds = 0;
	CHECK(pa220_dhcpd_validate_config(&c) != 0);
	c = default_config();
	c.lease_seconds = 86401;
	CHECK(pa220_dhcpd_validate_config(&c) != 0);
}

static void test_discover_request(void)
{
	struct pa220_dhcpd_state s;
	struct pa220_dhcpd_config c = default_config();
	uint8_t req[PA220_DHCPD_PACKET_MAX], reply[PA220_DHCPD_REPLY_MAX];
	uint8_t mac[6] = { 0, 0x11, 0x22, 0x33, 0x44, 0x55 };
	size_t req_len, reply_len = 0;
	uint32_t dst = 0;

	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	req_len = make_request(req, 1, mac, 0, 0, 0);
	CHECK(process(&s, req, req_len, 1000, reply, sizeof(reply),
		      &reply_len, &dst) == PA220_DHCPD_REPLY);
	CHECK(reply_type(reply, reply_len) == 2);
	CHECK(get32(reply + 16) == c.pool_start);
	CHECK(dst == 0xffffffffU);
	CHECK(reply_len <= sizeof(reply));
	CHECK(get32(reply + 236) == 0x63825363U);

	CHECK(process(&s, req, req_len, 2000, reply, sizeof(reply),
		      &reply_len, &dst) == PA220_DHCPD_REPLY);
	CHECK(get32(reply + 16) == c.pool_start);

	req_len = make_request(req, 3, mac, 0, c.pool_start, c.server_ip);
	CHECK(process(&s, req, req_len, 3000, reply, sizeof(reply),
		      &reply_len, &dst) == PA220_DHCPD_REPLY);
	CHECK(reply_type(reply, reply_len) == 5);
	CHECK(get32(reply + 16) == c.pool_start);
	CHECK(get32(reply + 240 + 3 + 6 + 2) == c.lease_seconds);
}

static void test_wrong_server_and_conflicts(void)
{
	struct pa220_dhcpd_state s;
	struct pa220_dhcpd_config c = default_config();
	uint8_t req[PA220_DHCPD_PACKET_MAX], reply[PA220_DHCPD_REPLY_MAX];
	uint8_t mac1[6] = { 0, 1, 2, 3, 4, 5 };
	uint8_t mac2[6] = { 0, 1, 2, 3, 4, 6 };
	size_t n, rn;
	uint32_t dst;

	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	n = make_request(req, 1, mac1, 0, 0, 0);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 1);
	n = make_request(req, 3, mac1, 0, c.pool_start, 0xc0a80102U);
	CHECK(process(&s, req, n, 200, reply, sizeof(reply), &rn, &dst) == 0);
	n = make_request(req, 3, mac2, 0, c.pool_start, c.server_ip);
	CHECK(process(&s, req, n, 300, reply, sizeof(reply), &rn, &dst) == 1);
	CHECK(reply_type(reply, rn) == 6);
	n = make_request(req, 3, mac2, 0, 0xc0a801c8U, c.server_ip);
	CHECK(process(&s, req, n, 400, reply, sizeof(reply), &rn, &dst) == 1);
	CHECK(reply_type(reply, rn) == 6);
}

static void test_release_and_decline(void)
{
	struct pa220_dhcpd_state s;
	struct pa220_dhcpd_config c = default_config();
	uint8_t req[PA220_DHCPD_PACKET_MAX], reply[PA220_DHCPD_REPLY_MAX];
	uint8_t mac1[6] = { 0, 2, 2, 2, 2, 1 };
	uint8_t mac2[6] = { 0, 2, 2, 2, 2, 2 };
	size_t n, rn;
	uint32_t dst;

	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	n = make_request(req, 1, mac1, 0, 0, 0);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 1);
	n = make_request(req, 7, mac1, c.pool_start, 0, c.server_ip);
	CHECK(process(&s, req, n, 200, reply, sizeof(reply), &rn, &dst) == 0);
	n = make_request(req, 1, mac2, 0, 0, 0);
	CHECK(process(&s, req, n, 300, reply, sizeof(reply), &rn, &dst) == 1);
	CHECK(get32(reply + 16) == c.pool_start);

	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	n = make_request(req, 1, mac1, 0, 0, 0);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 1);
	n = make_request(req, 4, mac1, 0, c.pool_start, c.server_ip);
	CHECK(process(&s, req, n, 200, reply, sizeof(reply), &rn, &dst) == 0);
	n = make_request(req, 1, mac2, 0, 0, 0);
	CHECK(process(&s, req, n, 300, reply, sizeof(reply), &rn, &dst) == 1);
	CHECK(get32(reply + 16) == c.pool_start + 1);

	/* A DECLINE without our server-id must not quarantine the lease. */
	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	n = make_request(req, 1, mac1, 0, 0, 0);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 1);
	n = make_request(req, 4, mac1, 0, c.pool_start, 0);
	CHECK(process(&s, req, n, 200, reply, sizeof(reply), &rn, &dst) == 0);
	n = make_request(req, 3, mac1, 0, c.pool_start, c.server_ip);
	CHECK(process(&s, req, n, 300, reply, sizeof(reply), &rn, &dst) == 1);
	CHECK(reply_type(reply, rn) == 5);

	/* A RELEASE without our server-id must not free the active lease. */
	n = make_request(req, 7, mac1, c.pool_start, 0, 0);
	CHECK(process(&s, req, n, 400, reply, sizeof(reply), &rn, &dst) == 0);
	n = make_request(req, 3, mac1, c.pool_start, 0, 0);
	CHECK(process(&s, req, n, 500, reply, sizeof(reply), &rn, &dst) == 1);
	CHECK(reply_type(reply, rn) == 5);
}

static void test_expiry_and_pool_exhaustion(void)
{
	struct pa220_dhcpd_state s;
	struct pa220_dhcpd_config c = default_config();
	uint8_t req[PA220_DHCPD_PACKET_MAX], reply[PA220_DHCPD_REPLY_MAX];
	uint8_t mac[6];
	size_t n, rn;
	uint32_t dst;
	unsigned int i;

	c.lease_seconds = 1;
	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	mac[0] = 0;
	mac[1] = 3;
	mac[2] = 3;
	mac[3] = 3;
	mac[4] = 3;
	mac[5] = 1;
	n = make_request(req, 1, mac, 0, 0, 0);
	CHECK(process(&s, req, n, 0xfffffff0U, reply, sizeof(reply),
		      &rn, &dst) == 1);
	CHECK(get32(reply + 16) == c.pool_start);
	mac[5] = 2;
	n = make_request(req, 1, mac, 0, 0, 0);
	CHECK(process(&s, req, n, 0x000003d8U, reply, sizeof(reply),
		      &rn, &dst) == 1);
	CHECK(get32(reply + 16) == c.pool_start);

	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	for (i = 0; i < 8; i++) {
		mac[5] = (uint8_t)(10 + i);
		n = make_request(req, 1, mac, 0, 0, 0);
		CHECK(process(&s, req, n, 100, reply, sizeof(reply),
			      &rn, &dst) == 1);
	}
	mac[5] = 30;
	n = make_request(req, 1, mac, 0, 0, 0);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply),
		      &rn, &dst) == PA220_DHCPD_IGNORED);
}

static void test_malformed_and_boundaries(void)
{
	struct pa220_dhcpd_state s;
	struct pa220_dhcpd_config c = default_config();
	uint8_t req[PA220_DHCPD_PACKET_MAX], reply[PA220_DHCPD_REPLY_MAX];
	uint8_t mac[6] = { 0, 4, 4, 4, 4, 4 };
	size_t n, rn;
	uint32_t dst;

	CHECK(pa220_dhcpd_init(&s, &c) == 0);
	n = make_request(req, 1, mac, 0, 0, 0);
	req[n - 2] = 53;
	req[n - 1] = 9;
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);

	n = make_request(req, 1, mac, 0, 0, 0);
	req[n - 1] = 0;
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);

	n = make_request(req, 1, mac, 0, 0, 0);
	CHECK(pa220_dhcpd_process(&s, req, n, 67, 68, 100, reply,
				  sizeof(reply), &rn, &dst) == 0);
	req[3] = 1;
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);
	req[3] = 0;
	put32(req + 24, 0xc0a80102U);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);

	n = make_request(req, 1, mac, 0, 0, 0);
	req[28] = 1; /* Multicast chaddr is not a valid client identity. */
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);
	req[28] = 0;
	memset(req + 28, 0, 6);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);
	n = make_request(req, 1, mac, c.pool_start, 0, 0);
	CHECK(process(&s, req, n, 100, reply, sizeof(reply), &rn, &dst) == 0);

	n = make_request(req, 1, mac, 0, 0, 0);
	CHECK(pa220_dhcpd_process(&s, req, n, 68, 67, 100, reply,
				  sizeof(reply) - 1, &rn, &dst) ==
	      PA220_DHCPD_ERROR);
	CHECK(pa220_dhcpd_process(&s, req, n, 68, 67, 100, reply,
				  sizeof(reply), NULL, &dst) ==
	      PA220_DHCPD_ERROR);
}

int main(void)
{
	test_config();
	test_discover_request();
	test_wrong_server_and_conflicts();
	test_release_and_decline();
	test_expiry_and_pool_exhaustion();
	test_malformed_and_boundaries();
	printf("Assertions: %u, failures: %u\n", assertions, failures);
	return failures ? 1 : 0;
}
