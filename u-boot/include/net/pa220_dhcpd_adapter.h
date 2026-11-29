#ifndef __PA220_NET_DHCPD_ADAPTER_H__
#define __PA220_NET_DHCPD_ADAPTER_H__

#include <stddef.h>
#include <stdint.h>

/*
 * Copy a DHCP reply into the payload slot of an already prepared transmit
 * frame. The adapter supplies the Ethernet/IP/UDP header lengths; the helper
 * performs checked bounds validation and is Host-testable.
 */
#define PA220_DHCPD_UDP_NOT_HANDLED 0
#define PA220_DHCPD_UDP_HANDLED 1
#define PA220_DHCPD_UDP_REPLY 2

struct pa220_dhcpd_state;

int pa220_dhcpd_udp_process(struct pa220_dhcpd_state *state,
			 const uint8_t *packet, size_t packet_len,
			 unsigned int src_port, unsigned int dst_port,
			 uint32_t now_ms, uint8_t *reply,
			 size_t reply_capacity, size_t *reply_len,
			 uint32_t *reply_dst_ip);

int pa220_dhcpd_tx_payload_copy(uint8_t *frame, size_t frame_capacity,
			 size_t payload_offset, const uint8_t *payload,
			 size_t payload_len);

#endif
