/* Characterize, rather than accept as a product requirement, the existing
 * one-slot TIME_WAIT limitation. This is not a device/network integration test.
 */
#define main p5_original_host_main
#include "test_http_lifecycle.c"
#undef main

int main(void)
{
 struct tcp_core_connection c;
 struct wire w = {0};
 u8 syn[TCP_CORE_HEADER_MIN];
 unsigned sent;

 connected(&c, &w);
 CHECK(tcp_core_close(&c, 30, emit, &w) == 0);
 CHECK(input(&c, &w, 5001, 1002, TCP_FLAG_ACK, 4096, NULL, 0, 40) == 0);
 CHECK(input(&c, &w, 5001, 1002, TCP_FLAG_ACK | TCP_FLAG_FIN,
             4096, NULL, 0, 50) == 0);
 CHECK(c.state == TCP_CORE_TIME_WAIT);
 sent = w.count;
 /* A different client port is a different TCP four-tuple. */
 CHECK(make_segment(syn, 49153, 80, 9000, 0, TCP_FLAG_SYN,
                    4096, NULL, 0) == sizeof(syn));
 CHECK(tcp_core_input(&c, peer_ip, local_ip, syn, sizeof(syn), 51,
                      emit, &w) == 0);
 CHECK(w.count == sent && c.state == TCP_CORE_TIME_WAIT);
 CHECK(tcp_core_poll(&c, 60049, emit, &w) == 0);
 CHECK(c.state == TCP_CORE_TIME_WAIT);
 CHECK(tcp_core_poll(&c, 60050, emit, &w) == 0);
 CHECK(c.state == TCP_CORE_LISTEN);
 CHECK(tcp_core_input(&c, peer_ip, local_ip, syn, sizeof(syn), 60051,
                      emit, &w) == 1);
 CHECK(c.state == TCP_CORE_SYN_RECEIVED && w.count == sent + 1);
 printf("TIME_WAIT single-slot characterization: %u checks, %u failures; "
        "new tuple blocked until expiry (known limitation)\n", checks, failures);
 return failures ? 1 : 0;
}
