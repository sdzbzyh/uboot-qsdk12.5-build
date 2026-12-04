#ifndef __PA220_DHCPD_CORE_H__
#define __PA220_DHCPD_CORE_H__

#include <stddef.h>
#include <stdint.h>

#define PA220_DHCPD_MAX_LEASES 8
#define PA220_DHCPD_PACKET_MIN 240
#define PA220_DHCPD_PACKET_MAX 576
#define PA220_DHCPD_REPLY_MAX 264
#define PA220_DHCPD_SERVER_PORT 67
#define PA220_DHCPD_CLIENT_PORT 68

#define PA220_DHCPD_LEASE_FREE 0
#define PA220_DHCPD_LEASE_ACTIVE 1
#define PA220_DHCPD_LEASE_DECLINED 2

#define PA220_DHCPD_IGNORED 0
#define PA220_DHCPD_REPLY 1
#define PA220_DHCPD_ERROR (-1)

struct pa220_dhcpd_config {
	uint32_t server_ip;
	uint32_t netmask;
	uint32_t pool_start;
	uint32_t pool_end;
	uint32_t lease_seconds;
};

struct pa220_dhcpd_lease {
	uint32_t ip;
	uint32_t expires_ms;
	uint8_t mac[6];
	uint8_t state;
};

struct pa220_dhcpd_state {
	struct pa220_dhcpd_config config;
	struct pa220_dhcpd_lease leases[PA220_DHCPD_MAX_LEASES];
};

int pa220_dhcpd_validate_config(const struct pa220_dhcpd_config *config);
int pa220_dhcpd_init(struct pa220_dhcpd_state *state,
		     const struct pa220_dhcpd_config *config);
void pa220_dhcpd_expire(struct pa220_dhcpd_state *state, uint32_t now_ms);

/*
 * Pure DHCP packet core. IPv4 values are host-order numeric values
 * (192.168.1.1 == 0xc0a80101). The network adapter supplies the UDP
 * source/destination ports and broadcasts any generated reply to UDP/68.
 *
 * Returns IGNORED, REPLY, or ERROR. The reply buffer must be at least
 * PA220_DHCPD_REPLY_MAX bytes even for packets which are ultimately ignored;
 * this guarantees no lease mutation can occur before output capacity is known.
 */
int pa220_dhcpd_process(struct pa220_dhcpd_state *state,
			const uint8_t *packet, size_t packet_len,
			unsigned int src_port, unsigned int dst_port,
			uint32_t now_ms, uint8_t *reply,
			size_t reply_capacity, size_t *reply_len,
			uint32_t *reply_dst_ip);

#endif
