#include <net/pa220_dhcpd_adapter.h>
#include <net/pa220_dhcpd_core.h>

#ifdef PA220_DHCPD_HOST_TEST
#include <string.h>
#else
#include <common.h>
#endif

int pa220_dhcpd_udp_process(struct pa220_dhcpd_state *state,
			 const uint8_t *packet, size_t packet_len,
			 unsigned int src_port, unsigned int dst_port,
			 uint32_t now_ms, uint8_t *reply,
			 size_t reply_capacity, size_t *reply_len,
			 uint32_t *reply_dst_ip)
{
	int result;

	if (reply_len)
		*reply_len = 0;
	if (reply_dst_ip)
		*reply_dst_ip = 0;

	/* Own all DHCP client/server port traffic, filtering upstream OFFER/ACK. */
	if (src_port != PA220_DHCPD_SERVER_PORT &&
	    src_port != PA220_DHCPD_CLIENT_PORT &&
	    dst_port != PA220_DHCPD_SERVER_PORT &&
	    dst_port != PA220_DHCPD_CLIENT_PORT)
		return PA220_DHCPD_UDP_NOT_HANDLED;

	if (src_port != PA220_DHCPD_CLIENT_PORT ||
	    dst_port != PA220_DHCPD_SERVER_PORT)
		return PA220_DHCPD_UDP_HANDLED;

	result = pa220_dhcpd_process(state, packet, packet_len,
				 src_port, dst_port, now_ms, reply,
				 reply_capacity, reply_len, reply_dst_ip);
	return result == PA220_DHCPD_REPLY ?
		PA220_DHCPD_UDP_REPLY : PA220_DHCPD_UDP_HANDLED;
}

int pa220_dhcpd_tx_payload_copy(uint8_t *frame, size_t frame_capacity,
			 size_t payload_offset, const uint8_t *payload,
			 size_t payload_len)
{
	if (!frame || !payload || !payload_len ||
	    payload_offset > frame_capacity ||
	    payload_len > frame_capacity - payload_offset)
		return -1;
	memcpy(frame + payload_offset, payload, payload_len);
	return 0;
}
