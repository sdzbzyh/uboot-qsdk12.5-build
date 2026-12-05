/* Exercise the K8.5 /env API end to end through the real device
 * dispatcher (cmd_pa220_web.c), one request per fresh connection. */
#define main foreground_original_main
#include "test_foreground.c"
#undef main
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned we_checks, we_failures;
#define WEC(x) do { we_checks++; if (!(x)) { we_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static u16 we_port_last;

static void we_inject_payload(u16 port, u32 seq, u32 ack, u8 flags,
                              const u8 *payload, u16 payload_len)
{
 u8 segment[TCP_CORE_WIRE_MAX];
 u16 len = build_segment(segment, seq, ack, flags, payload, payload_len);
 put16(segment, port);
 put16(segment+16, 0);
 put16(segment+16, tcp_checksum_ipv4(peer_ip, local_ip, segment, len));
 we_port_last = port;
 pa220_web_tcp_rx(segment, len, ip_value(peer_ip), ip_value(local_ip),
                  peer_mac);
}

static void we_connect(u16 port, u32 iss)
{
 /* Full service reset between exchanges (the real server does the
  * same when the previous connection closes).  reset_listener keeps
  * the connection's local IP, so seed it first like the service
  * start does. */
 memcpy(pa220_web_connection.local_ip, local_ip, 4);
 pa220_web_reset_listener();
 WEC(pa220_web_connection.state == TCP_CORE_LISTEN);
 we_inject_payload(port, iss, 0, TCP_FLAG_SYN, NULL, 0);
 WEC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 we_inject_payload(port, iss + 1, pa220_web_connection.snd_nxt,
                   TCP_FLAG_ACK, NULL, 0);
 WEC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
}

/* One full request/response: fresh connection, then head and body.
 * Asserts the response landed and returns a NUL-terminated body copy. */
static u32 we_request(u16 port, u32 iss, const char *head,
                      const char *body, char *out, u32 cap)
{
 u32 hlen = (u32)strlen(head);
 u32 blen = body ? (u32)strlen(body) : 0;
 /* The handshake ACK consumes no sequence number: data starts at
  * iss+1 (mirrors the foreground/timewait harnesses). */
 u32 seq = iss + 1;
 u32 n;

 pa220_web_response_ready = 0;
 we_inject_payload(port, seq, pa220_web_connection.snd_nxt,
                   TCP_FLAG_ACK | TCP_FLAG_PSH,
                   (const u8 *)head, (u16)hlen);
 if (blen) {
  seq += hlen;
  we_inject_payload(port, seq, pa220_web_connection.snd_nxt,
                    TCP_FLAG_ACK | TCP_FLAG_PSH,
                    (const u8 *)body, (u16)blen);
 }
 WEC(pa220_web_response_ready == 1);
 if (!pa220_web_response_ready || !pa220_web_body_data) {
  if (cap) out[0] = '\0';
  return 0;
 }
 n = pa220_web_body_len;
 if (n > cap - 1) n = cap - 1;
 memcpy(out, pa220_web_body_data, n);
 out[n] = '\0';
 return n;
}

static u32 we_form(char *out, u32 cap, const char *k, const char *v)
{
 return (u32)snprintf(out, cap,
  "--7f3b9e2a\r\n"
  "Content-Disposition: form-data; name=\"%s\"\r\n"
  "\r\n"
  "%s\r\n"
  "--7f3b9e2a--\r\n", k, v);
}

static void we_head(char *out, u32 cap, const char *method,
                    const char *uri, u32 blen)
{
 snprintf(out, cap,
  "%s %s HTTP/1.1\r\nHost: h\r\n"
  "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
  "Content-Length: %u\r\n\r\n", method, uri, blen);
}

int main(void)
{
	char body[1024];
	char form[512];
	char head[256];
	u32 blen;

	fake_time = 100;
	global_data_storage.bd = &board_data;
	board_data.bi_memsize = 1024ULL * 1024ULL * 1024ULL;
	memcpy(&NetOurIP, local_ip, sizeof(local_ip));
	memset(pa220_web_timewait, 0, sizeof(pa220_web_timewait));

	/* we-1: GET /env/list prints the editable set, printenv style.
	 * v28c: only variables that are set (upstream printenv list) --
	 * an unset editable name must not appear as an empty row, or the
	 * page's Add refuses it as "already exists". */
	pa220_host_setenv("bootdelay", "5");
	we_connect(50000, 1000);
	we_head(head, sizeof(head), "GET", "/env/list", 0);
	we_request(50000, 1000, head, NULL, body, sizeof(body));
	WEC(pa220_host_getenv("bootdelay") != NULL);
	WEC(strstr(body, "bootdelay="));
	WEC(!strstr(body, "bootargs"));
	WEC(pa220_host_getenv("gatewayip") == NULL);
	WEC(!strstr(body, "gatewayip="));
	WEC(!strstr(body, "=\n"));

	/* we-2: POST /env/set bootcmd answers "ok" and persists. */
	we_connect(50001, 2000);
	blen = (u32)snprintf(form, sizeof(form),
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"name\"\r\n\r\n"
	 "bootcmd\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"value\"\r\n\r\n"
	 "mmc read 0x21000000 0x7A3120 0x18000 && "
	 "bootoctlinux 0x21000000 numcores=4 endbootargs mem=0\r\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/env/set", blen);
	we_request(50001, 2000, head, form, body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(pa220_host_getenv("bootcmd") &&
	    strstr(pa220_host_getenv("bootcmd"), "bootoctlinux"));

	/* we-3: default-deny on names outside the allowlist (400 text). */
	we_connect(50002, 3000);
	blen = we_form(form, sizeof(form), "name", "bootargs");
	blen += snprintf(form + blen, sizeof(form) - blen,
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"value\"\r\n\r\n"
	 "console=ttyS0,115200\r\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/env/set", blen);
	we_request(50002, 3000, head, form, body, sizeof(body));
	WEC(strcmp(body, "ok"));
	WEC(strstr(body, "editable"));
	WEC(!pa220_host_getenv("bootargs"));

	/* we-4: POST /env/unset removes a set variable. */
	we_connect(50003, 4000);
	blen = we_form(form, sizeof(form), "name", "bootcmd");
	we_head(head, sizeof(head), "POST", "/env/unset", blen);
	we_request(50003, 4000, head, form, body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(!pa220_host_getenv("bootcmd"));

	/* we-5: POST /env/reset/single restores the stub default. */
	we_connect(50004, 5000);
	blen = we_form(form, sizeof(form), "name", "bootdelay");
	we_head(head, sizeof(head), "POST", "/env/reset/single", blen);
	we_request(50004, 5000, head, form, body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(!strcmp(pa220_host_getenv("bootdelay"), "2"));

	/* we-6: /env/reset/single without a default fails honestly. */
	we_connect(50005, 6000);
	blen = we_form(form, sizeof(form), "name", "bootcmd");
	we_head(head, sizeof(head), "POST", "/env/reset/single", blen);
	we_request(50005, 6000, head, form, body, sizeof(body));
	WEC(strcmp(body, "ok"));
	WEC(strstr(body, "no default"));

	/* we-7: method gates. */
	we_connect(50006, 7000);
	we_head(head, sizeof(head), "GET", "/env/set", 0);
	we_request(50006, 7000, head, NULL, body, sizeof(body));
	WEC(strstr((const char *)pa220_web_response, "405"));

	/* we-8: POST /env/restore imports the editable keys of a full
	 * printenv dump and skips contract keys. */
	we_connect(50007, 8000);
	blen = (u32)snprintf(form, sizeof(form),
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"envfile\"; "
	 "filename=\"env.txt\"\r\n\r\n"
	 "bootcmd=run factory\n"
	 "bootargs=console=ttyS0,115200\n"
	 "bootdelay=5\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/env/restore", blen);
	we_request(50007, 8000, head, form, body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(pa220_host_getenv("bootcmd") &&
	    !strcmp(pa220_host_getenv("bootcmd"), "run factory"));
	WEC(!strcmp(pa220_host_getenv("bootdelay"), "5"));
	WEC(!pa220_host_getenv("bootargs"));

	/* we-9: POST /env/reset/all restores the defaults only. */
	we_connect(50008, 9000);
	we_head(head, sizeof(head), "POST", "/env/reset/all", 0);
	we_request(50008, 9000, head, "", body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(!strcmp(pa220_host_getenv("bootdelay"), "2"));
	WEC(pa220_host_getenv("bootcmd") &&
	    !strcmp(pa220_host_getenv("bootcmd"), "run factory"));

	/* we-10 (v25): GET /network/info reports the editable trio. */
	we_connect(50009, 10000);
	we_head(head, sizeof(head), "GET", "/network/info", 0);
	we_request(50009, 10000, head, NULL, body, sizeof(body));
	WEC(strstr(body, "\"ipaddr\":\"192.168.1.1\"") != NULL);
	WEC(strstr(body, "\"netmask\":\"255.255.255.0\"") != NULL);
	WEC(strstr(body, "\"serverip\":\"192.168.1.2\"") != NULL);
	WEC(strstr(body, "gatewayip") == NULL); /* exactly three keys */

	/* we-11 (v25): POST /network/set validates and persists all three. */
	we_connect(50010, 11000);
	blen = (u32)snprintf(form, sizeof(form),
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"ipaddr\"\r\n\r\n"
	 "10.0.0.7\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"netmask\"\r\n\r\n"
	 "255.255.0.0\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"serverip\"\r\n\r\n"
	 "10.0.0.1\r\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/network/set", blen);
	we_request(50010, 11000, head, form, body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(!strcmp(pa220_host_getenv("ipaddr"), "10.0.0.7"));
	WEC(!strcmp(pa220_host_getenv("netmask"), "255.255.0.0"));
	WEC(!strcmp(pa220_host_getenv("serverip"), "10.0.0.1"));

	/* we-12 (v25): invalid values are refused with honest text. */
	we_connect(50011, 12000);
	blen = (u32)snprintf(form, sizeof(form),
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"ipaddr\"\r\n\r\n"
	 "999.1.1.1\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"netmask\"\r\n\r\n"
	 "255.255.255.0\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"serverip\"\r\n\r\n"
	 "10.0.0.1\r\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/network/set", blen);
	we_request(50011, 12000, head, form, body, sizeof(body));
	WEC(strstr(body, "invalid ipaddr") != NULL);
	WEC(!strcmp(pa220_host_getenv("ipaddr"), "10.0.0.7")); /* unchanged */

	we_connect(50012, 13000);
	blen = (u32)snprintf(form, sizeof(form),
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"ipaddr\"\r\n\r\n"
	 "10.0.0.7\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"netmask\"\r\n\r\n"
	 "255.0.255.0\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"serverip\"\r\n\r\n"
	 "10.0.0.1\r\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/network/set", blen);
	we_request(50012, 13000, head, form, body, sizeof(body));
	WEC(strstr(body, "invalid netmask") != NULL);

	/* we-13 (v25): POST /network/reset restores the factory defaults
	 * (or removes the variable when none exists) and persists. */
	we_connect(50013, 14000);
	we_head(head, sizeof(head), "POST", "/network/reset", 0);
	we_request(50013, 14000, head, "", body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(!strcmp(pa220_host_getenv("ipaddr"), "192.168.1.1"));
	WEC(!strcmp(pa220_host_getenv("netmask"), "255.255.255.0"));
	WEC(!strcmp(pa220_host_getenv("serverip"), "192.168.1.2"));

	/* we-14 (v25): method gates. */
	we_connect(50014, 15000);
	we_head(head, sizeof(head), "POST", "/network/info", 0);
	we_request(50014, 15000, head, "", body, sizeof(body));
	WEC(strstr((const char *)pa220_web_response, "405") != NULL);
	we_connect(50015, 16000);
	we_head(head, sizeof(head), "GET", "/network/set", 0);
	we_request(50015, 16000, head, NULL, body, sizeof(body));
	WEC(strstr((const char *)pa220_web_response, "405") != NULL);
	we_connect(50016, 17000);
	we_head(head, sizeof(head), "GET", "/network/reset", 0);
	we_request(50016, 17000, head, NULL, body, sizeof(body));
	WEC(strstr((const char *)pa220_web_response, "405") != NULL);

	/* we-15 (v34 C): pa220_web_log is editable and selects the serial
	 * verbosity; unset/invalid values mean the quiet level 0. */
	we_connect(50017, 18000);
	blen = (u32)snprintf(form, sizeof(form),
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"name\"\r\n\r\n"
	 "pa220_web_log\r\n"
	 "--7f3b9e2a\r\n"
	 "Content-Disposition: form-data; name=\"value\"\r\n\r\n"
	 "2\r\n"
	 "--7f3b9e2a--\r\n");
	we_head(head, sizeof(head), "POST", "/env/set", blen);
	we_request(50017, 18000, head, form, body, sizeof(body));
	WEC(!strcmp(body, "ok"));
	WEC(pa220_host_getenv("pa220_web_log") &&
	    !strcmp(pa220_host_getenv("pa220_web_log"), "2"));
	WEC(pa220_web_log_level() == 2);
	setenv("pa220_web_log", "1");
	WEC(pa220_web_log_level() == 1);
	setenv("pa220_web_log", "7");
	WEC(pa220_web_log_level() == 0);
	setenv("pa220_web_log", "12");
	WEC(pa220_web_log_level() == 0);
	setenv("pa220_web_log", NULL);
	WEC(pa220_web_log_level() == 0);

	printf("WEBENV HOST: checks=%u failures=%u\n", we_checks, we_failures);
	printf("WEBENV HOST: %s\n", we_failures ? "FAIL" : "PASS");
	return we_failures ? 1 : 0;
}
