/* Exercise the K8 v27 /mac and /webterm endpoints end to end through
 * the real device dispatcher (cmd_pa220_web.c), one request per fresh
 * connection.  The EEPROM TLV writer and the command runner are host
 * stubs; the contracts under test are the JSON/text response shapes and
 * the gd->arch.mac_desc RAM refresh. */
/* v28c: feed /webterm/cmdlist a fake command table (the board
 * registers well over a hundred commands; usage strings carry quotes). */
struct cmd_tbl_s;
extern struct cmd_tbl_s *wm_cmd_table;
extern int wm_cmd_count;
#define ll_entry_start(_type, _list) ((_type *)(void *)wm_cmd_table)
#define ll_entry_count(_type, _list) (wm_cmd_count)
#define main foreground_original_main
#include "test_foreground.c"
#undef main
#include "../../../u-boot/common/cmd_pa220_web.c"

struct cmd_tbl_s *wm_cmd_table;
int wm_cmd_count;
#define WM_CMDS 400
static cmd_tbl_t wm_cmds[WM_CMDS];
static char wm_cmd_names[WM_CMDS][16];
static char wm_cmdlist_body[24 * 1024];

static void wm_fill_cmds(void)
{
	int i;

	for (i = 0; i < WM_CMDS; i++) {
		snprintf(wm_cmd_names[i], sizeof(wm_cmd_names[i]), "cmd%03d", i);
		wm_cmds[i].name = wm_cmd_names[i];
		wm_cmds[i].cmd = NULL;
		wm_cmds[i].usage = (i % 3) ? "print \"quoted\" text \\ with a\ttab" :
			"boot application image from memory\n";
	}
	wm_cmd_table = (struct cmd_tbl_s *)wm_cmds;
}

/* Minimal JSON shape check: strings closed, escapes legal, no raw
 * control bytes inside strings, brackets balanced to zero at the end. */
static int wm_json_valid(const char *s, u32 n)
{
	u32 i;
	int depth = 0, in_str = 0;

	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];

		if (in_str) {
			if (c < 0x20)
				return 0;
			if (c == '\\') {
				if (++i >= n || !strchr("\"\\/bfnrtu", s[i]))
					return 0;
			} else if (c == '"') {
				in_str = 0;
			}
			continue;
		}
		if (c == '"')
			in_str = 1;
		else if (c == '{' || c == '[')
			depth++;
		else if (c == '}' || c == ']') {
			if (--depth < 0)
				return 0;
		}
	}
	return !in_str && depth == 0 && n > 0;
}

static int wm_count(const char *s, u32 n, const char *needle)
{
	u32 i, k = (u32)strlen(needle);
	int c = 0;

	for (i = 0; i + k <= n; i++)
		if (!memcmp(s + i, needle, k))
			c++;
	return c;
}

static unsigned wm_checks, wm_failures;
#define WMC(x) do { wm_checks++; if (!(x)) { wm_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static u16 wm_port_last;

static void wm_inject_payload(u16 port, u32 seq, u32 ack, u8 flags,
                              const u8 *payload, u16 payload_len)
{
 u8 segment[TCP_CORE_WIRE_MAX];
 u16 len = build_segment(segment, seq, ack, flags, payload, payload_len);
 put16(segment, port);
 put16(segment+16, 0);
 put16(segment+16, tcp_checksum_ipv4(peer_ip, local_ip, segment, len));
 wm_port_last = port;
 pa220_web_tcp_rx(segment, len, ip_value(peer_ip), ip_value(local_ip),
                  peer_mac);
}

static void wm_connect(u16 port, u32 iss)
{
 memcpy(pa220_web_connection.local_ip, local_ip, 4);
 pa220_web_reset_listener();
 WMC(pa220_web_connection.state == TCP_CORE_LISTEN);
 wm_inject_payload(port, iss, 0, TCP_FLAG_SYN, NULL, 0);
 WMC(pa220_web_connection.state == TCP_CORE_SYN_RECEIVED);
 wm_inject_payload(port, iss + 1, pa220_web_connection.snd_nxt,
                   TCP_FLAG_ACK, NULL, 0);
 WMC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
}

static u32 wm_request(u16 port, u32 iss, const char *head,
                      const char *body, char *out, u32 cap)
{
 u32 hlen = (u32)strlen(head);
 u32 blen = body ? (u32)strlen(body) : 0;
 u32 seq = iss + 1;
 u32 n;

 pa220_web_response_ready = 0;
 wm_inject_payload(port, seq, pa220_web_connection.snd_nxt,
                   TCP_FLAG_ACK | TCP_FLAG_PSH,
                   (const u8 *)head, (u16)hlen);
 if (blen) {
  seq += hlen;
  wm_inject_payload(port, seq, pa220_web_connection.snd_nxt,
                    TCP_FLAG_ACK | TCP_FLAG_PSH,
                    (const u8 *)body, (u16)blen);
 }
 WMC(pa220_web_response_ready == 1);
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

static void wm_head(char *out, u32 cap, const char *method,
                    const char *uri, u32 blen)
{
 snprintf(out, cap,
  "%s %s HTTP/1.1\r\nHost: h\r\n"
  "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
  "Content-Length: %u\r\n\r\n", method, uri, blen);
}

static u32 wm_form_field(char *out, u32 cap, u32 off, const char *k,
                          const char *v)
{
 off += (u32)snprintf(out + off, cap - off,
  "--7f3b9e2a\r\n"
  "Content-Disposition: form-data; name=\"%s\"\r\n\r\n"
  "%s\r\n", k, v);
 return off;
}

int main(void)
{
	char body[2048];
	char form[768];
	char head[256];
	u32 blen, off;

	fake_time = 100;
	global_data_storage.bd = &board_data;
	board_data.bi_memsize = 1024ULL * 1024ULL * 1024ULL;
	memcpy(&NetOurIP, local_ip, sizeof(local_ip));
	memset(pa220_web_timewait, 0, sizeof(pa220_web_timewait));

	/* Seed the in-RAM EEPROM MAC descriptor (as the boot loader would). */
	{
		static const unsigned char base[6] =
			{ 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01 };
		memcpy(global_data_storage.arch.mac_desc.mac_addr_base, base, 6);
		global_data_storage.arch.mac_desc.count = 2;
	}

	/* wm-1 (v27): GET /mac/info returns part_name + the MAC list. */
	wm_connect(60000, 1000);
	wm_head(head, sizeof(head), "GET", "/mac/info", 0);
	wm_request(60000, 1000, head, NULL, body, sizeof(body));
	WMC(strstr(body, "\"part_name\":\"EEPROM\"") != NULL);
	WMC(strstr(body, "\"AA:BB:CC:DD:EE:01\"") != NULL);
	WMC(strstr(body, "\"AA:BB:CC:DD:EE:02\"") != NULL); /* base+1 */

	/* wm-2 (v27): POST /mac/set writes the tuple and refreshes RAM. */
	wm_connect(60001, 2000);
	off = 0;
	off = wm_form_field(form, sizeof(form), off, "mac_data",
	                      "12:22:33:44:55:66;12:22:33:44:55:67");
	off += (u32)snprintf(form + off, sizeof(form) - off,
	                     "--7f3b9e2a--\r\n");
	blen = off;
	wm_head(head, sizeof(head), "POST", "/mac/set", blen);
	wm_request(60001, 2000, head, form, body, sizeof(body));
	WMC(!strcmp(body, "ok"));
	WMC(global_data_storage.arch.mac_desc.count == 2);
	WMC(global_data_storage.arch.mac_desc.mac_addr_base[0] == 0x12);
	WMC(global_data_storage.arch.mac_desc.mac_addr_base[5] == 0x66);

	/* wm-2b (v31): the list length is not the count -- a 255 count is
	 * preserved when mac_count is absent, set when present, and the
	 * derived list carries into the upper octets. */
	global_data_storage.arch.mac_desc.count = 255;
	wm_connect(60020, 2100);
	off = 0;
	off = wm_form_field(form, sizeof(form), off, "mac_data",
	                    "08:30:6B:E1:BE:FE;08:30:6B:E1:BE:FF");
	off += (u32)snprintf(form + off, sizeof(form) - off, "--7f3b9e2a--\r\n");
	blen = off;
	wm_head(head, sizeof(head), "POST", "/mac/set", blen);
	wm_request(60020, 2100, head, form, body, sizeof(body));
	WMC(!strcmp(body, "ok"));
	WMC(global_data_storage.arch.mac_desc.count == 255);
	wm_connect(60021, 2200);
	wm_head(head, sizeof(head), "GET", "/mac/info", 0);
	wm_request(60021, 2200, head, NULL, body, sizeof(body));
	WMC(strstr(body, "\"count\":255") != NULL);
	WMC(strstr(body, "\"base\":\"08:30:6B:E1:BE:FE\"") != NULL);
	WMC(strstr(body, "\"08:30:6B:E1:BF:00\"") != NULL); /* carry */
	WMC(strstr(body, "\"08:30:6B:E1:BF:0D\"") != NULL); /* row 16 */
	WMC(strstr(body, "\"08:30:6B:E1:BF:0E\"") == NULL); /* capped */
	wm_connect(60022, 2300);
	off = 0;
	off = wm_form_field(form, sizeof(form), off, "mac_data", "08:30:6B:E1:BE:00");
	off = wm_form_field(form, sizeof(form), off, "mac_count", "32");
	off += (u32)snprintf(form + off, sizeof(form) - off, "--7f3b9e2a--\r\n");
	blen = off;
	wm_head(head, sizeof(head), "POST", "/mac/set", blen);
	wm_request(60022, 2300, head, form, body, sizeof(body));
	WMC(!strcmp(body, "ok"));
	WMC(global_data_storage.arch.mac_desc.count == 32);
	WMC(global_data_storage.arch.mac_desc.mac_addr_base[5] == 0x00);
	{
		static const char *const badc[] = { "0", "256", "1x" };
		static const char *const badm[] = { "01:00:5E:00:00:01",
						    "00:00:00:00:00:00" };
		int k;

		for (k = 0; k < 3; k++) {
			wm_connect((u16)(60023 + k), (u32)(2400 + k * 10));
			off = 0;
			off = wm_form_field(form, sizeof(form), off, "mac_data",
					    "08:30:6B:E1:BE:00");
			off = wm_form_field(form, sizeof(form), off, "mac_count", badc[k]);
			off += (u32)snprintf(form + off, sizeof(form) - off,
					     "--7f3b9e2a--\r\n");
			blen = off;
			wm_head(head, sizeof(head), "POST", "/mac/set", blen);
			wm_request((u16)(60023 + k), (u32)(2400 + k * 10), head,
				   form, body, sizeof(body));
			WMC(strstr(body, "invalid_mac_count") != NULL);
		}
		for (k = 0; k < 2; k++) {
			wm_connect((u16)(60030 + k), (u32)(2500 + k * 10));
			off = 0;
			off = wm_form_field(form, sizeof(form), off, "mac_data", badm[k]);
			off += (u32)snprintf(form + off, sizeof(form) - off,
					     "--7f3b9e2a--\r\n");
			blen = off;
			wm_head(head, sizeof(head), "POST", "/mac/set", blen);
			wm_request((u16)(60030 + k), (u32)(2500 + k * 10), head,
				   form, body, sizeof(body));
			WMC(strstr(body, "invalid_mac") != NULL);
		}
		WMC(global_data_storage.arch.mac_desc.count == 32);
	}

	/* wm-3 (v27): invalid MAC is refused with honest text. */
	wm_connect(60002, 3000);
	off = 0;
	off = wm_form_field(form, sizeof(form), off, "mac_data", "ZZ:22:33:44:55:66");
	off += (u32)snprintf(form + off, sizeof(form) - off,
	                     "--7f3b9e2a--\r\n");
	blen = off;
	wm_head(head, sizeof(head), "POST", "/mac/set", blen);
	wm_request(60002, 3000, head, form, body, sizeof(body));
	WMC(strstr(body, "invalid_mac") != NULL);
	WMC(global_data_storage.arch.mac_desc.mac_addr_base[0] == 0x08); /* unchanged */

	/* wm-4 (v27): GET /webterm/cmdlist returns a cmdlist array. */
	wm_connect(60003, 4000);
	wm_head(head, sizeof(head), "GET", "/webterm/cmdlist", 0);
	wm_request(60003, 4000, head, NULL, body, sizeof(body));
	WMC(strstr(body, "\"cmdlist\":[") != NULL);

	/* wm-4b (v28c): a 40-command table lists every command, usage
	 * strings JSON-escaped (quotes, backslash, tab, newline). */
	wm_fill_cmds();
	wm_cmd_count = 40;
	wm_connect(60013, 4100);
	wm_head(head, sizeof(head), "GET", "/webterm/cmdlist", 0);
	wm_request(60013, 4100, head, NULL, wm_cmdlist_body,
		   sizeof(wm_cmdlist_body));
	WMC(wm_json_valid(wm_cmdlist_body, (u32)strlen(wm_cmdlist_body)));
	WMC(wm_count(wm_cmdlist_body, (u32)strlen(wm_cmdlist_body),
		     "{\"name\":") == 40);
	WMC(strstr(wm_cmdlist_body, "\\\"quoted\\\"") != NULL);
	WMC(strstr(wm_cmdlist_body, "memory\\u000a") != NULL);

	/* wm-4c (v28c): a table larger than the buffer (400 commands) is
	 * still valid JSON -- overflowing entries are dropped whole; the
	 * old shared 4 KiB buffer truncated mid-string, so main.js's
	 * response.json() threw and every command was "unknown". */
	wm_cmd_count = WM_CMDS;
	wm_connect(60014, 4200);
	wm_head(head, sizeof(head), "GET", "/webterm/cmdlist", 0);
	wm_request(60014, 4200, head, NULL, wm_cmdlist_body,
		   sizeof(wm_cmdlist_body));
	{
		u32 bl = (u32)strlen(wm_cmdlist_body);
		int listed = wm_count(wm_cmdlist_body, bl, "{\"name\":");

		WMC(wm_json_valid(wm_cmdlist_body, bl));
		WMC(bl > 4096);              /* beyond the old shared buffer */
		WMC(listed >= 150 && listed < WM_CMDS);
		WMC(bl >= 2 && !memcmp(wm_cmdlist_body + bl - 2, "]}", 2));
	}
	wm_cmd_count = 0;

	/* wm-5 (v27): POST /webterm/exec runs the command (stub) and
	 * answers 200 text (empty output under the host stub). */
	wm_connect(60004, 5000);
	off = 0;
	off = wm_form_field(form, sizeof(form), off, "cmd", "version");
	off += (u32)snprintf(form + off, sizeof(form) - off,
	                     "--7f3b9e2a--\r\n");
	blen = off;
	wm_head(head, sizeof(head), "POST", "/webterm/exec", blen);
	wm_request(60004, 5000, head, form, body, sizeof(body));
	WMC(strstr((const char *)pa220_web_response, "200") != NULL);

	/* wm-5b (v31): commands that would take over the network / leave
	 * U-Boot / wait for console input are refused in command position
	 * only (unique-prefix resolution like U-Boot's find_cmd). */
	{
		static cmd_tbl_t t[7];
		char bad[40];

		t[0].name = "ping"; t[1].name = "printenv"; t[2].name = "tftpboot";
		t[3].name = "setenv"; t[4].name = "reset"; t[5].name = "mmc";
		t[6].name = "mm";
		wm_cmd_table = (struct cmd_tbl_s *)t;
		wm_cmd_count = 7;
		WMC(pa220_web_webterm_check("ping 192.168.1.2", bad, sizeof(bad)) &&
		    !strcmp(bad, "ping"));
		WMC(pa220_web_webterm_check("tftp 0x21000000 x", bad, sizeof(bad)));
		WMC(pa220_web_webterm_check("tftpb 0x21000000 x", bad, sizeof(bad)));
		WMC(pa220_web_webterm_check("version; reset", bad, sizeof(bad)) &&
		    !strcmp(bad, "reset"));
		WMC(pa220_web_webterm_check("if true; then 'ping' x; fi", bad, sizeof(bad)));
		WMC(pa220_web_webterm_check("a=1 run x", bad, sizeof(bad)));
		WMC(pa220_web_webterm_check("$cmd", bad, sizeof(bad)));
		WMC(pa220_web_webterm_check("mmc info && bootoctlinux 0", bad, sizeof(bad)));
		WMC(pa220_web_webterm_check("mm.l 0", bad, sizeof(bad)));
		WMC(!pa220_web_webterm_check("printenv", bad, sizeof(bad)));
		WMC(!pa220_web_webterm_check("p", bad, sizeof(bad))); /* ambiguous */
		WMC(!pa220_web_webterm_check("mmc part", bad, sizeof(bad)));
		WMC(!pa220_web_webterm_check(
			"setenv bootcmd 'mmc read 0x21000000 0 1; bootoctlinux 0x21000000'",
			bad, sizeof(bad)));
		WMC(!pa220_web_webterm_check("setenv x ping", bad, sizeof(bad)));
		WMC(!pa220_web_webterm_check("echo reset; version", bad, sizeof(bad)));
		wm_cmd_count = 0;

		wm_connect(60009, 5500);
		off = 0;
		off = wm_form_field(form, sizeof(form), off, "cmd", "ping 1.2.3.4");
		off += (u32)snprintf(form + off, sizeof(form) - off,
		                     "--7f3b9e2a--\r\n");
		blen = off;
		wm_head(head, sizeof(head), "POST", "/webterm/exec", blen);
		wm_request(60009, 5500, head, form, body, sizeof(body));
		WMC(strstr((const char *)pa220_web_response, "200") != NULL);
		WMC(strstr(body, "not available in the web terminal") != NULL);
		WMC(!pa220_web_webterm_inline);
	}

	/* wm-6 (v27): method gates. */
	wm_connect(60005, 6000);
	wm_head(head, sizeof(head), "POST", "/mac/info", 0);
	wm_request(60005, 6000, head, "", body, sizeof(body));
	WMC(strstr((const char *)pa220_web_response, "405") != NULL);
	wm_connect(60006, 7000);
	wm_head(head, sizeof(head), "GET", "/mac/set", 0);
	wm_request(60006, 7000, head, NULL, body, sizeof(body));
	WMC(strstr((const char *)pa220_web_response, "405") != NULL);
	wm_connect(60007, 8000);
	wm_head(head, sizeof(head), "POST", "/webterm/cmdlist", 0);
	wm_request(60007, 8000, head, "", body, sizeof(body));
	WMC(strstr((const char *)pa220_web_response, "405") != NULL);
	wm_connect(60008, 9000);
	wm_head(head, sizeof(head), "GET", "/webterm/exec", 0);
	wm_request(60008, 9000, head, NULL, body, sizeof(body));
	WMC(strstr((const char *)pa220_web_response, "405") != NULL);

	printf("WEBTERM-MAC HOST: checks=%u failures=%u\n", wm_checks, wm_failures);
	printf("WEBTERM-MAC HOST: %s\n", wm_failures ? "FAIL" : "PASS");
	return wm_failures ? 1 : 0;
}
