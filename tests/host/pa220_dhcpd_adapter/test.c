#include <net/pa220_dhcpd_adapter.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\\n", __LINE__, #x); return 1; } assertions++; } while (0)

int main(void)
{
	uint8_t frame[600], payload[264], before[600];
	unsigned int i, assertions = 0;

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
	printf("DHCP adapter payload-copy: %u assertions, 0 failures\\n", assertions);
	return 0;
}
