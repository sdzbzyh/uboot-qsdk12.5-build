#include <net/pa220_dhcpd_adapter.h>

#ifdef PA220_DHCPD_HOST_TEST
#include <string.h>
#else
#include <common.h>
#endif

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
