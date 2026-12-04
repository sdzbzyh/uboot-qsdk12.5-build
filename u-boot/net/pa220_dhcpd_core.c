#include <net/pa220_dhcpd_core.h>

#ifdef PA220_DHCPD_HOST_TEST
#include <string.h>
#else
#include <common.h>
#endif

#define DHCP_OP_REQUEST 1
#define DHCP_OP_REPLY 2
#define DHCP_HTYPE_ETHERNET 1
#define DHCP_HLEN_ETHERNET 6
#define DHCP_COOKIE 0x63825363U

#define DHCP_DISCOVER 1
#define DHCP_OFFER 2
#define DHCP_REQUEST 3
#define DHCP_DECLINE 4
#define DHCP_ACK 5
#define DHCP_NAK 6
#define DHCP_RELEASE 7

#define DHCP_OPT_PAD 0
#define DHCP_OPT_MASK 1
#define DHCP_OPT_REQUESTED_IP 50
#define DHCP_OPT_LEASE 51
#define DHCP_OPT_MESSAGE_TYPE 53
#define DHCP_OPT_SERVER_ID 54
#define DHCP_OPT_END 255

struct dhcp_options {
	uint8_t message_type;
	uint32_t requested_ip;
	uint32_t server_id;
	int have_message_type;
	int have_requested_ip;
	int have_server_id;
};

static uint32_t read_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_be32(uint8_t *p, uint32_t value)
{
	p[0] = (uint8_t)(value >> 24);
	p[1] = (uint8_t)(value >> 16);
	p[2] = (uint8_t)(value >> 8);
	p[3] = (uint8_t)value;
}

static int ip_is_unicast(uint32_t ip)
{
	uint8_t first = (uint8_t)(ip >> 24);

	if (!ip || ip == 0xffffffffU || first == 0 || first == 127 || first >= 224)
		return 0;
	return 1;
}

static int mask_is_valid(uint32_t mask)
{
	uint32_t inverse;
	unsigned int prefix = 0;
	uint32_t bit;

	if (!mask || mask == 0xffffffffU)
		return 0;
	inverse = ~mask;
	if (inverse & (inverse + 1U))
		return 0;
	for (bit = 0x80000000U; bit && (mask & bit); bit >>= 1)
		prefix++;
	return prefix >= 1 && prefix <= 30;
}

int pa220_dhcpd_validate_config(const struct pa220_dhcpd_config *config)
{
	uint32_t network, broadcast;
	uint32_t count;

	if (!config || !ip_is_unicast(config->server_ip) ||
	    !mask_is_valid(config->netmask) ||
	    !ip_is_unicast(config->pool_start) ||
	    !ip_is_unicast(config->pool_end) ||
	    !config->lease_seconds || config->lease_seconds > 86400U)
		return -1;
	if (config->pool_end < config->pool_start)
		return -1;

	network = config->server_ip & config->netmask;
	broadcast = network | ~config->netmask;
	if (config->server_ip == network || config->server_ip == broadcast)
		return -1;
	if ((config->pool_start & config->netmask) != network ||
	    (config->pool_end & config->netmask) != network)
		return -1;
	if (config->pool_start <= network || config->pool_end >= broadcast)
		return -1;
	if (config->server_ip >= config->pool_start &&
	    config->server_ip <= config->pool_end)
		return -1;
	count = config->pool_end - config->pool_start + 1U;
	if (!count || count > PA220_DHCPD_MAX_LEASES)
		return -1;
	return 0;
}

int pa220_dhcpd_init(struct pa220_dhcpd_state *state,
		     const struct pa220_dhcpd_config *config)
{
	if (!state || pa220_dhcpd_validate_config(config))
		return -1;
	memset(state, 0, sizeof(*state));
	state->config = *config;
	return 0;
}

static int timer_expired(uint32_t now_ms, uint32_t expires_ms)
{
	return (int32_t)(now_ms - expires_ms) >= 0;
}

void pa220_dhcpd_expire(struct pa220_dhcpd_state *state, uint32_t now_ms)
{
	unsigned int i;

	if (!state)
		return;
	for (i = 0; i < PA220_DHCPD_MAX_LEASES; i++) {
		struct pa220_dhcpd_lease *lease = &state->leases[i];

		if (lease->state != PA220_DHCPD_LEASE_FREE &&
		    timer_expired(now_ms, lease->expires_ms))
			memset(lease, 0, sizeof(*lease));
	}
}

static int parse_options(const uint8_t *packet, size_t packet_len,
			 struct dhcp_options *options)
{
	size_t pos = PA220_DHCPD_PACKET_MIN;
	int found_end = 0;

	memset(options, 0, sizeof(*options));
	while (pos < packet_len) {
		uint8_t code = packet[pos++];
		uint8_t len;

		if (code == DHCP_OPT_PAD)
			continue;
		if (code == DHCP_OPT_END) {
			found_end = 1;
			break;
		}
		if (pos >= packet_len)
			return -1;
		len = packet[pos++];
		if ((size_t)len > packet_len - pos)
			return -1;

		switch (code) {
		case DHCP_OPT_MESSAGE_TYPE:
			if (len != 1 || options->have_message_type)
				return -1;
			options->message_type = packet[pos];
			options->have_message_type = 1;
			break;
		case DHCP_OPT_REQUESTED_IP:
			if (len != 4 || options->have_requested_ip)
				return -1;
			options->requested_ip = read_be32(packet + pos);
			options->have_requested_ip = 1;
			break;
		case DHCP_OPT_SERVER_ID:
			if (len != 4 || options->have_server_id)
				return -1;
			options->server_id = read_be32(packet + pos);
			options->have_server_id = 1;
			break;
		default:
			break;
		}
		pos += len;
	}
	if (!found_end || !options->have_message_type)
		return -1;
	return 0;
}

static int mac_is_unicast(const uint8_t mac[6])
{
	unsigned int i;
	int nonzero = 0;
	int all_ones = 1;

	if (mac[0] & 1U)
		return 0;
	for (i = 0; i < 6; i++) {
		if (mac[i])
			nonzero = 1;
		if (mac[i] != 0xff)
			all_ones = 0;
	}
	return nonzero && !all_ones;
}

static int mac_equal(const uint8_t a[6], const uint8_t b[6])
{
	return memcmp(a, b, 6) == 0;
}

static int find_active_mac(const struct pa220_dhcpd_state *state,
			   const uint8_t mac[6])
{
	unsigned int i;

	for (i = 0; i < PA220_DHCPD_MAX_LEASES; i++)
		if (state->leases[i].state == PA220_DHCPD_LEASE_ACTIVE &&
		    mac_equal(state->leases[i].mac, mac))
			return (int)i;
	return -1;
}

static int find_ip(const struct pa220_dhcpd_state *state, uint32_t ip)
{
	unsigned int i;

	for (i = 0; i < PA220_DHCPD_MAX_LEASES; i++)
		if (state->leases[i].state != PA220_DHCPD_LEASE_FREE &&
		    state->leases[i].ip == ip)
			return (int)i;
	return -1;
}

static int find_free_slot(const struct pa220_dhcpd_state *state)
{
	unsigned int i;

	for (i = 0; i < PA220_DHCPD_MAX_LEASES; i++)
		if (state->leases[i].state == PA220_DHCPD_LEASE_FREE)
			return (int)i;
	return -1;
}

static uint32_t lease_deadline(const struct pa220_dhcpd_state *state,
			       uint32_t now_ms)
{
	return now_ms + state->config.lease_seconds * 1000U;
}

static uint32_t allocate_ip(struct pa220_dhcpd_state *state,
			    const uint8_t mac[6], uint32_t now_ms)
{
	uint32_t ip;
	int slot = find_free_slot(state);

	if (slot < 0)
		return 0;
	for (ip = state->config.pool_start; ip <= state->config.pool_end; ip++) {
		if (find_ip(state, ip) < 0) {
			state->leases[slot].state = PA220_DHCPD_LEASE_ACTIVE;
			state->leases[slot].ip = ip;
			state->leases[slot].expires_ms =
				lease_deadline(state, now_ms);
			memcpy(state->leases[slot].mac, mac, 6);
			return ip;
		}
	}
	return 0;
}

static void refresh_lease(struct pa220_dhcpd_state *state, int index,
			  uint32_t now_ms)
{
	state->leases[index].expires_ms = lease_deadline(state, now_ms);
}

static void put_option(uint8_t *reply, size_t *pos, uint8_t code,
		       const uint8_t *value, uint8_t len)
{
	reply[(*pos)++] = code;
	reply[(*pos)++] = len;
	memcpy(reply + *pos, value, len);
	*pos += len;
}

static int make_reply(const struct pa220_dhcpd_state *state,
		      const uint8_t *request, uint8_t message_type,
		      uint32_t offered_ip, uint8_t *reply,
		      size_t reply_capacity, size_t *reply_len,
		      uint32_t *reply_dst_ip)
{
	size_t pos = PA220_DHCPD_PACKET_MIN;
	uint8_t value[4];

	if (reply_capacity < PA220_DHCPD_REPLY_MAX)
		return PA220_DHCPD_ERROR;
	memset(reply, 0, PA220_DHCPD_PACKET_MIN);
	reply[0] = DHCP_OP_REPLY;
	reply[1] = request[1];
	reply[2] = request[2];
	memcpy(reply + 4, request + 4, 4);
	memcpy(reply + 10, request + 10, 2);
	if (message_type != DHCP_NAK) {
		memcpy(reply + 12, request + 12, 4);
		write_be32(reply + 16, offered_ip);
	}
	memcpy(reply + 28, request + 28, 16);
	write_be32(reply + 236, DHCP_COOKIE);

	value[0] = message_type;
	put_option(reply, &pos, DHCP_OPT_MESSAGE_TYPE, value, 1);
	write_be32(value, state->config.server_ip);
	put_option(reply, &pos, DHCP_OPT_SERVER_ID, value, 4);
	if (message_type == DHCP_OFFER || message_type == DHCP_ACK) {
		write_be32(value, state->config.lease_seconds);
		put_option(reply, &pos, DHCP_OPT_LEASE, value, 4);
		write_be32(value, state->config.netmask);
		put_option(reply, &pos, DHCP_OPT_MASK, value, 4);
	}
	reply[pos++] = DHCP_OPT_END;
	*reply_len = pos;
	*reply_dst_ip = 0xffffffffU;
	return PA220_DHCPD_REPLY;
}

static int build_nak(const struct pa220_dhcpd_state *state,
		     const uint8_t *request, uint8_t *reply,
		     size_t reply_capacity, size_t *reply_len,
		     uint32_t *reply_dst_ip)
{
	return make_reply(state, request, DHCP_NAK, 0, reply,
			  reply_capacity, reply_len, reply_dst_ip);
}

int pa220_dhcpd_process(struct pa220_dhcpd_state *state,
			const uint8_t *packet, size_t packet_len,
			unsigned int src_port, unsigned int dst_port,
			uint32_t now_ms, uint8_t *reply,
			size_t reply_capacity, size_t *reply_len,
			uint32_t *reply_dst_ip)
{
	struct dhcp_options options;
	uint32_t ciaddr, desired_ip, deadline;
	const uint8_t *mac;
	int lease_index, ip_index, slot;

	if (reply_len)
		*reply_len = 0;
	if (reply_dst_ip)
		*reply_dst_ip = 0;
	if (!state || !packet || !reply || !reply_len || !reply_dst_ip ||
	    reply_capacity < PA220_DHCPD_REPLY_MAX)
		return PA220_DHCPD_ERROR;
	if (src_port != PA220_DHCPD_CLIENT_PORT ||
	    dst_port != PA220_DHCPD_SERVER_PORT ||
	    packet_len < PA220_DHCPD_PACKET_MIN ||
	    packet_len > PA220_DHCPD_PACKET_MAX)
		return PA220_DHCPD_IGNORED;
	if (packet[0] != DHCP_OP_REQUEST ||
	    packet[1] != DHCP_HTYPE_ETHERNET ||
	    packet[2] != DHCP_HLEN_ETHERNET || packet[3] != 0 ||
	    read_be32(packet + 24) != 0 ||
	    read_be32(packet + 236) != DHCP_COOKIE)
		return PA220_DHCPD_IGNORED;
	if (!mac_is_unicast(packet + 28) ||
	    parse_options(packet, packet_len, &options))
		return PA220_DHCPD_IGNORED;

	pa220_dhcpd_expire(state, now_ms);
	mac = packet + 28;
	ciaddr = read_be32(packet + 12);
	deadline = lease_deadline(state, now_ms);

	if (options.have_server_id &&
	    options.server_id != state->config.server_ip)
		return PA220_DHCPD_IGNORED;

	switch (options.message_type) {
	case DHCP_DISCOVER:
		if (ciaddr)
			return PA220_DHCPD_IGNORED;
		lease_index = find_active_mac(state, mac);
		if (lease_index >= 0) {
			refresh_lease(state, lease_index, now_ms);
			desired_ip = state->leases[lease_index].ip;
		} else {
			desired_ip = allocate_ip(state, mac, now_ms);
		}
		if (!desired_ip)
			return PA220_DHCPD_IGNORED;
		return make_reply(state, packet, DHCP_OFFER, desired_ip,
				  reply, reply_capacity, reply_len,
				  reply_dst_ip);

	case DHCP_REQUEST:
		if (ciaddr) {
			desired_ip = ciaddr;
			if (options.have_requested_ip &&
			    options.requested_ip != ciaddr)
				return build_nak(state, packet, reply,
						 reply_capacity, reply_len,
						 reply_dst_ip);
			lease_index = find_active_mac(state, mac);
			if (lease_index < 0 ||
			    state->leases[lease_index].ip != desired_ip)
				return build_nak(state, packet, reply,
						 reply_capacity, reply_len,
						 reply_dst_ip);
		} else {
			if (!options.have_requested_ip)
				return PA220_DHCPD_IGNORED;
			desired_ip = options.requested_ip;
			if (desired_ip < state->config.pool_start ||
			    desired_ip > state->config.pool_end)
				return build_nak(state, packet, reply,
						 reply_capacity, reply_len,
						 reply_dst_ip);
			lease_index = find_active_mac(state, mac);
			if (lease_index >= 0 &&
			    state->leases[lease_index].ip != desired_ip)
				return build_nak(state, packet, reply,
						 reply_capacity, reply_len,
						 reply_dst_ip);
			ip_index = find_ip(state, desired_ip);
			if (ip_index >= 0 &&
			    (lease_index < 0 || ip_index != lease_index))
				return build_nak(state, packet, reply,
						 reply_capacity, reply_len,
						 reply_dst_ip);
			if (lease_index < 0) {
				slot = find_free_slot(state);
				if (slot < 0)
					return build_nak(state, packet, reply,
							 reply_capacity, reply_len,
							 reply_dst_ip);
				state->leases[slot].state = PA220_DHCPD_LEASE_ACTIVE;
				state->leases[slot].ip = desired_ip;
				memcpy(state->leases[slot].mac, mac, 6);
				lease_index = slot;
			}
		}
		state->leases[lease_index].expires_ms = deadline;
		return make_reply(state, packet, DHCP_ACK, desired_ip,
				  reply, reply_capacity, reply_len,
				  reply_dst_ip);

	case DHCP_DECLINE:
		if (!options.have_server_id || !options.have_requested_ip)
			return PA220_DHCPD_IGNORED;
		lease_index = find_active_mac(state, mac);
		if (lease_index < 0 ||
		    state->leases[lease_index].ip != options.requested_ip)
			return PA220_DHCPD_IGNORED;
		state->leases[lease_index].state = PA220_DHCPD_LEASE_DECLINED;
		state->leases[lease_index].expires_ms = deadline;
		return PA220_DHCPD_IGNORED;

	case DHCP_RELEASE:
		if (!options.have_server_id)
			return PA220_DHCPD_IGNORED;
		desired_ip = ciaddr ? ciaddr : options.requested_ip;
		if (!desired_ip)
			return PA220_DHCPD_IGNORED;
		lease_index = find_active_mac(state, mac);
		if (lease_index >= 0 &&
		    state->leases[lease_index].ip == desired_ip)
			memset(&state->leases[lease_index], 0,
			       sizeof(state->leases[lease_index]));
		return PA220_DHCPD_IGNORED;

	default:
		return PA220_DHCPD_IGNORED;
	}
}
