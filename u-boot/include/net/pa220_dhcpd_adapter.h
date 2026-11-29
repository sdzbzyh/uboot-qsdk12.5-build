#ifndef __PA220_NET_DHCPD_ADAPTER_H__
#define __PA220_NET_DHCPD_ADAPTER_H__

#include <stddef.h>
#include <stdint.h>

/*
 * Copy a DHCP reply into the payload slot of an already prepared transmit
 * frame. The adapter supplies the Ethernet/IP/UDP header lengths; the helper
 * performs checked bounds validation and is Host-testable.
 */
int pa220_dhcpd_tx_payload_copy(uint8_t *frame, size_t frame_capacity,
			 size_t payload_offset, const uint8_t *payload,
			 size_t payload_len);

#endif
