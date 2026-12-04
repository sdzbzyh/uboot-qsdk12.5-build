/* Exercise the real Web TCP dispatcher and retired TIME_WAIT tuples. */
#define main foreground_original_main
#include "test_foreground.c"
#undef main
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned tw_checks, tw_failures;
#define TWC(x) do { tw_checks++; if (!(x)) { tw_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void tw_inject_payload(const u8 ip[4], u16 port, u32 seq, u32 ack,
                              u8 flags, const u8 mac[6],
                              const u8 *payload, u16 payload_len)
{
 u8 segment[TCP_CORE_WIRE_MAX];
 u16 len = build_segment(segment, seq, ack, flags, payload, payload_len);
 put16(segment, port);
 put16(segment+16, 0);
 put16(segment+16, tcp_checksum_ipv4(ip, local_ip, segment, len));
 pa220_web_tcp_rx(segment, len, ip_value(ip), ip_value(local_ip), mac);
}
static void tw_inject_from(const u8 ip[4], u16 port, u32 seq, u32 ack,
                           u8 flags, const u8 mac[6])
{
 tw_inject_payload(ip, port, seq, ack, flags, mac, NULL, 0);
}
static void tw_inject(u16 port, u32 seq, u32 ack, u8 flags, const u8 mac[6])
{
 tw_inject_from(peer_ip, port, seq, ack, flags, mac);
}

int main(void)
{
 static const u8 bad_mac[6] = {2, 9, 9, 9, 9, 9};
 struct pa220_web_timewait before;
 u32 first_deadline;
 unsigned before_output, i;

 fake_time = 100;
 global_data_storage.bd = &board_data;
 board_data.bi_memsize = 1024ULL * 1024ULL * 1024ULL;
 memcpy(&NetOurIP, local_ip, sizeof(local_ip));
 memset(pa220_web_timewait, 0, sizeof(pa220_web_timewait));
 tcp_ipv4_tx_clear(&pa220_web_peer);
 TWC(tcp_core_listen(&pa220_web_connection, local_ip, 80, 1000) == 0);
 tw_inject(49152, 5000, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 tw_inject(49152, 5001, 1001, TCP_FLAG_ACK, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
 TWC(tcp_core_close(&pa220_web_connection, fake_time++, tcp_ipv4_tx_emit,
                    &pa220_web_peer) == 0);
 tw_inject(49152, 5001, 1002, TCP_FLAG_ACK, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_FIN_WAIT_2);
 tw_inject(49152, 5001, 1002, TCP_FLAG_ACK|TCP_FLAG_FIN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_LISTEN);
 TWC(pa220_web_timewait[0].valid && pa220_web_timewait[0].remote_port == 49152);
 first_deadline = pa220_web_timewait[0].deadline;
 before_output = output_count;
 tw_inject(49152, 8000, 0, TCP_FLAG_SYN, peer_mac);
 TWC(output_count == before_output && pa220_web_connection.state == TCP_CORE_LISTEN);
 TWC(pa220_web_timewait[0].valid && pa220_web_timewait[0].deadline == first_deadline);

 /* A different client and MAC can start without waiting for the old tuple. */
 allow_alt_peer = 1;
 tw_inject_from(alt_peer_ip, 49153, 9000, 0, TCP_FLAG_SYN, alt_peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 TWC(pa220_web_connection.remote_port == 49153 &&
     !memcmp(pa220_web_connection.remote_ip, alt_peer_ip, 4));
 before_output = output_count;
 /* An old duplicate FIN gets an ACK and refreshes its own timeout, without
  * changing or stealing the new peer's pending handshake. */
 fake_time += 100;
 tw_inject(49152, 5001, 1002, TCP_FLAG_ACK|TCP_FLAG_FIN, peer_mac);
 TWC(output_count == before_output + 1);
 TWC((last_output[13] & (TCP_FLAG_ACK|TCP_FLAG_FIN|TCP_FLAG_SYN)) == TCP_FLAG_ACK);
 TWC(get32(last_output+4) == 1002 && get32(last_output+8) == 5002);
 TWC(pa220_web_timewait[0].deadline > first_deadline);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED &&
     pa220_web_connection.remote_port == 49153);
 before_output = output_count;
 first_deadline = pa220_web_timewait[0].deadline;
 tw_inject(49152, 5001, 1002, TCP_FLAG_ACK|TCP_FLAG_FIN, bad_mac);
 TWC(output_count == before_output && pa220_web_timewait[0].deadline == first_deadline);
 tw_inject(49152, 5002, 0, TCP_FLAG_RST, peer_mac);
 TWC(output_count == before_output && pa220_web_timewait[0].deadline == first_deadline);
 tw_inject(49152, 5555, 0, TCP_FLAG_SYN, peer_mac);
 /* A SYN from a port whose four-tuple is retired is consumed by the
  * TIME_WAIT path and stays silent (it never reaches the stray
  * logic; the fresh-handshake RST is covered by port 49170 later). */
 TWC(output_count == before_output && pa220_web_connection.remote_port == 49153);

 /* Complete a real HTTP request on the new client while the old tuple is
  * still quarantined.  The response is delivered before TIME_WAIT expiry. */
 tw_inject_from(alt_peer_ip, 49153, 9001, pa220_web_connection.snd_nxt,
                TCP_FLAG_ACK, alt_peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
 tw_inject_payload(alt_peer_ip, 49153, 9001, pa220_web_connection.snd_nxt,
                   TCP_FLAG_ACK|TCP_FLAG_PSH, alt_peer_mac,
                   (const u8 *)request_text, (u16)strlen(request_text));
 TWC(pa220_web_response_ready && response_capture_len > 0);
 if (!contains_bytes(response_capture, response_capture_len, "HTTP/1.1 200 OK"))
  fprintf(stderr, "response prefix: %.*s\n", (int)response_capture_len, response_capture);
 TWC(contains_bytes(response_capture, response_capture_len, "HTTP/1.1 200 OK"));
 TWC(pa220_web_timewait[0].valid && pa220_web_connection.remote_port == 49153);
 /* v21 end-to-end: after a completed exchange the slot is between
  * exchanges (served, request flag cleared at the commit, response
  * fully written, nothing buffered) -- a foreign SYN adopts
  * IMMEDIATELY.  In v19/v20 the stale request_started flag and the
  * never-cleared response_ready kept the poll socket busy forever,
  * so a click had to wait for the browser to discard the
  * connection.  Drain the response the way the device does: one
  * segment per service tick, each ACKed by the peer. */
 {
  unsigned round;

  for (round = 0; round < 16 && pa220_web_response_ready; round++) {
   pa220_web_service_tx(fake_time++);
   tw_inject_from(alt_peer_ip, 49153, pa220_web_connection.rcv_nxt,
                  pa220_web_connection.snd_nxt, TCP_FLAG_ACK,
                  alt_peer_mac);
  }
 }
 TWC(!pa220_web_response_ready);
 TWC(pa220_web_conn_served == 1);
 TWC(pa220_web_request_started == 0);
 before_output = output_count;
 tw_inject_from(alt_peer_ip, 49154, 9500, 0, TCP_FLAG_SYN, alt_peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 TWC(pa220_web_connection.remote_port == 49154);
 TWC(!pa220_web_conn_served);
 tw_inject_from(alt_peer_ip, 49154, 9501, pa220_web_connection.snd_nxt,
                TCP_FLAG_ACK, alt_peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);

 /* Fill every retired slot. Never overwrite a live tuple: hold the active
  * TIME_WAIT connection until an entry actually expires. */
 for (i = 1; i < PA220_WEB_TIMEWAIT_SLOTS; i++) {
  pa220_web_timewait[i] = pa220_web_timewait[0];
  pa220_web_timewait[i].remote_port = 51000 + i;
 }
 before = pa220_web_timewait[1];
 pa220_web_connection.state = TCP_CORE_TIME_WAIT;
 pa220_web_connection.time_wait_deadline = fake_time + 60000;
 pa220_web_timewait_retire(fake_time);
 TWC(pa220_web_connection.state == TCP_CORE_TIME_WAIT);
 TWC(!memcmp(&before, &pa220_web_timewait[1], sizeof(before)));
 pa220_web_timewait[1].deadline = fake_time;
 pa220_web_timewait_retire(fake_time);
 TWC(pa220_web_connection.state == TCP_CORE_LISTEN);
 /* v21: the retired connection is the one the slot last held (49154,
  * adopted after the drained 49153 exchange). */
 TWC(pa220_web_timewait[1].valid && pa220_web_timewait[1].remote_port == 49154);
 TWC(pa220_web_timewait[0].valid && pa220_web_timewait[0].remote_port == 49152);

 /* Timer arithmetic is wrap-safe and stop clears all retired state. */
 pa220_web_timewait[0].deadline = 5;
 pa220_web_timewait_expire(0xfffffff0U);
 TWC(pa220_web_timewait[0].valid);
 pa220_web_timewait_expire(5);
 TWC(!pa220_web_timewait[0].valid);
 TWC(pa220_web_stop() == CMD_RET_SUCCESS);
 for (i = 0; i < PA220_WEB_TIMEWAIT_SLOTS; i++)
  TWC(!pa220_web_timewait[i].valid);
 /* A previously quarantined four-tuple may be reused after its deadline. */
 TWC(tcp_core_listen(&pa220_web_connection, local_ip, 80, 4000) == 0);
 pa220_web_timewait[0].valid = 1;
 memcpy(pa220_web_timewait[0].local_ip, local_ip, 4);
 memcpy(pa220_web_timewait[0].peer.ip, peer_ip, 4);
 memcpy(pa220_web_timewait[0].peer.mac, peer_mac, 6);
 pa220_web_timewait[0].peer.valid = 1;
 pa220_web_timewait[0].local_port = 80;
 pa220_web_timewait[0].remote_port = 49152;
 pa220_web_timewait[0].deadline = 1234;
 fake_time = 1234;
 tw_inject(49152, 8000, 0, TCP_FLAG_SYN, peer_mac);
 TWC(!pa220_web_timewait[0].valid);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 /* K8 v15: a bare SYN from a NEW browser port supersedes an idle
  * zombie ESTABLISHED slot (the "click produces no serial output"
  * fix): adopt, complete the handshake on the new port and accept
  * data -- the whole click path. */
 tcp_ipv4_tx_clear(&pa220_web_peer);
 TWC(tcp_core_listen(&pa220_web_connection, local_ip, 80, 5000) == 0);
 tw_inject(49160, 6000, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 tw_inject(49160, 6001, 5001, TCP_FLAG_ACK, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
 /* v19: a FRESH slot that has not served anything yet holds its
  * ground silently -- the speculative parallel SYN is left for the
  * browser to retry (no RST: that was the v16 preemption storm). */
 before_output = output_count;
 tw_inject(49170, 6150, 0, TCP_FLAG_SYN, peer_mac);
 TWC(output_count == before_output);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
     pa220_web_connection.remote_port == 49160);
 /* Mid-request protection: an unserved ESTABLISHED slot with a
  * request in progress also waits. */
 pa220_web_request_started = 1;
 tw_inject(49171, 6160, 0, TCP_FLAG_SYN, peer_mac);
 TWC(output_count == before_output);
 TWC(pa220_web_connection.remote_port == 49160);
 pa220_web_request_started = 0;
 /* v20: an EMPTY-ESTABLISHED zombie (handshake done, zero bytes
  * served, nothing in progress) adopts once it has been silent for
  * PA220_WEB_EMPTY_ZOMBIE_MS -- the device log showed this state
  * pending forever in v19. */
 pa220_web_conn_served = 0;
 tw_inject(49172, 6170, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
     pa220_web_connection.remote_port == 49160);
 fake_time += 2100;
 tw_inject(49172, 6170, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 TWC(pa220_web_connection.remote_port == 49172);
 tw_inject(49172, 6171, pa220_web_connection.snd_nxt, TCP_FLAG_ACK,
           peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
 /* The poll socket between exchanges (served one response, idle):
  * the click's POST adopts IMMEDIATELY -- no age gate to phase-lock
  * against -- and RSTs the superseded connection. */
 pa220_web_conn_served = 1;
 before_output = output_count;
 tw_inject(49161, 6100, 0, TCP_FLAG_SYN, peer_mac);
 TWC(output_count == before_output + 2); /* RST to 49160 + SYN-ACK */
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 TWC(pa220_web_connection.remote_port == 49161);
 TWC(!pa220_web_conn_served);
 tw_inject(49161, 6101, pa220_web_connection.snd_nxt, TCP_FLAG_ACK,
           peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
     pa220_web_connection.remote_port == 49161);
 /* A transfer owning the slot protects it: the stray SYN draws an
  * RST (so the browser retires that pooled connection) and the slot
  * stays with the uploader. */
 pa220_web_upload_active = 2;
 before_output = output_count;
 tw_inject(49162, 6200, 0, TCP_FLAG_SYN, peer_mac);
 TWC(output_count == before_output + 1);
 TWC((last_output[13] & (TCP_FLAG_RST | TCP_FLAG_ACK)) ==
     (TCP_FLAG_RST | TCP_FLAG_ACK));
 TWC(((last_output[2] << 8) | last_output[3]) == 49162);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
     pa220_web_connection.remote_port == 49161);
 pa220_web_upload_active = 0;
 /* Data on a never-established port draws RST too, and is never fed
  * to the slot's core. */
 before_output = output_count;
 tw_inject_payload(peer_ip, 49163, 7000, 6102, TCP_FLAG_ACK | TCP_FLAG_PSH,
                   peer_mac, (const u8 *)"GET / HTTP/1.1\r\n\r\n", 16);
 TWC(output_count == before_output + 1);
 TWC((last_output[13] & (TCP_FLAG_RST | TCP_FLAG_ACK)) ==
     (TCP_FLAG_RST | TCP_FLAG_ACK));
 TWC(((last_output[2] << 8) | last_output[3]) == 49163);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
     pa220_web_connection.remote_port == 49161);
 tw_inject(49161, 6102, 5000 + 0x10001 + 2, TCP_FLAG_ACK | TCP_FLAG_PSH,
           peer_mac);
 /* v18/v19: a terminal-state slot (half-closed zombie) adopts a
  * foreign SYN immediately -- nothing live can be preempted there.
  * v20: even while the closing flags are set (the device log showed
  * LAST_ACK SYNs being RST'd in v19). */
 pa220_web_conn_served = 1;
 pa220_web_response_closing = 1;
 pa220_web_connection.state = TCP_CORE_LAST_ACK;
 tw_inject(49174, 6290, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 pa220_web_response_closing = 0;
 tw_inject(49174, 6291, pa220_web_connection.snd_nxt, TCP_FLAG_ACK,
           peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
 pa220_web_conn_served = 1;
 pa220_web_connection.state = TCP_CORE_CLOSE_WAIT;
 tw_inject(49175, 6300, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 TWC(pa220_web_connection.remote_port == 49175);
 TWC(!pa220_web_conn_served);
 /* A foreign SYN while the new connection is still handshaking waits
  * silently (no RST -- the v16 preemption regression). */
 tw_inject(49176, 6310, 0, TCP_FLAG_SYN, peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED &&
     pa220_web_connection.remote_port == 49175);
 tw_inject(49175, 6301, pa220_web_connection.snd_nxt, TCP_FLAG_ACK,
           peer_mac);
 TWC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);

 printf("WEB TIME_WAIT quarantine: %u checks, %u failures\n", tw_checks, tw_failures);
 return tw_failures ? 1 : 0;
}
