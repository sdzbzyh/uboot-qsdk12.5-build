/*
 * K4 RAM upload drain: multipart validation and the uBootKit JSON contract.
 * Drives the real foreground service loop with a paced multi-segment POST
 * body through a scripted eth_rx.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx upload_fixture_eth_rx
#include "test_foreground.c"
#undef eth_rx
#undef main
/* The eth_rx macro rename also rewrote the shim prototype; restore the
 * declaration the dispatcher include below relies on (GCC 14 turns the
 * implicit call into an error). */
void eth_rx(void);
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned up_checks, up_failures;
#define UPC(x) do { up_checks++; if (!(x)) { up_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
  response_capture_len < 260 ? (int)response_capture_len : 260, \
  (const char *)response_capture); } } while (0)

/* Host RAM sink standing in for the device load area. */
static u8 upload_sink[64 * 1024];
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(upload_sink)) return -1;
 *base = upload_sink;
 return 0;
}

/* Upload exchange script state. */
static u32 up_seq;
static const u8 *up_data;
static u32 up_len;
static u32 up_pos;
static u32 up_chunk_size = 500;
static u32 up_truncate_at; /* 0 = send everything; else FIN once pos reaches it */
static u8 up_body[64 * 1024];

void eth_rx(void)
{
 u32 ack = last_server_end();
 u8 flags = last_output_len >= 20 ? last_output[13] : 0;
 if (rx_events < 200) fprintf(stderr, "[eth_rx] ev=%u pos=%u/%u seq=%u outlen=%u flags=%02x fin_seen=%d complete=%d\n", rx_events, up_pos, up_len, up_seq, last_output_len, flags, fin_seen, service_complete);

 if (rx_events == 0) {
  inject(5000, 0, TCP_FLAG_SYN, NULL, 0);
  rx_events++;
  return;
 }
 if (rx_events == 1) {
  up_seq = 5001;
  inject(up_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (up_pos < up_len) {
  u32 n = up_len - up_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (up_truncate_at && up_pos >= up_truncate_at) {
   /* Early FIN: announce less than Content-Length promised. */
   inject(up_seq, ack, f | TCP_FLAG_FIN, NULL, 0);
   up_seq++; /* FIN consumes one sequence number */
   up_pos = up_len;
   rx_events++;
   return;
  }
  if (n > up_chunk_size)
   n = up_chunk_size;
  if (up_pos + n >= up_len && !up_truncate_at)
   f |= TCP_FLAG_FIN;
  inject(up_seq, ack, f, up_data + up_pos, (u16)n);
  up_seq += n;
  if (f & TCP_FLAG_FIN)
   up_seq++; /* FIN consumes one sequence number */
  up_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(up_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(up_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int up_exchange(const char *label)
{
 int rc;

 reset_exchange("");
 rc = do_pa220_web(NULL, 0, 2, service_argv);
 if (rc != 0) {
  fprintf(stderr, "%s: foreground command returned %d\n", label, rc);
  return -1;
 }
 if (!service_complete || !fin_seen || !response_capture_len) {
  fprintf(stderr, "%s: incomplete exchange: complete=%d fin=%d bytes=%u\n",
          label, service_complete, fin_seen, response_capture_len);
  return -1;
 }
 return 0;
}

static u32 up_build_multipart(const char *boundary, const char *filename,
                              const u8 *file, u32 file_len)
{
 u32 n = 0;
 u32 i;

 n += (u32)sprintf((char *)up_body + n,
                   "--%s\r\n"
                   "Content-Disposition: form-data; name=\"firmware\"; "
                   "filename=\"%s\"\r\n"
                   "Content-Type: application/octet-stream\r\n\r\n",
                   boundary, filename);
 for (i = 0; i < file_len; i++)
  up_body[n++] = file[i];
 n += (u32)sprintf((char *)up_body + n, "\r\n--%s--\r\n", boundary);
 return n;
}

/* Send head+body as one paced wire stream. */
static void up_set_wire(const char *head, const u8 *tail, u32 tail_len)
{
 static u8 wire[80 * 1024];
 u32 hn = (u32)strlen(head);

 memcpy(wire, head, hn);
 memcpy(wire + hn, tail, tail_len);
 up_data = wire;
 up_len = hn + tail_len;
 up_pos = 0;
 up_truncate_at = 0;
}

static int up_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

int main(void)
{
 static u8 elf_file[12288];
 char head[512];
 u32 mlen;

 /* Fixture globals normally set by the renamed fixture main(). */
 memcpy(&NetOurIP, local_ip, 4);
 memset(&device, 0, sizeof(device));
 strcpy(device.name, "eth0");
 memcpy(device.enetaddr, (u8[]){0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee}, 6);
 device.state = ETH_STATE_ACTIVE;
 strcpy(device.name, "octrgmii0");
 board_data.bi_memstart = 0;
 board_data.bi_memsize = 1024ULL * 1024ULL * 1024ULL;
 global_data_storage.bd = &board_data;
 global_data_storage.cpu_clk = 800000000ULL;
 service_argv[0] = "pa220";
 service_argv[1] = "web";
 service_argv[2] = NULL;

 memset(elf_file, 0x5a, sizeof(elf_file));
 elf_file[0] = 0x7f; elf_file[1] = 'E'; elf_file[2] = 'L'; elf_file[3] = 'F';

 /* 1. Successful multipart upload of an ELF image (multi-segment drain). */
 mlen = up_build_multipart("XBOUND123", "vmlinux.oct3-mp",
                           elf_file, sizeof(elf_file));
 sprintf(head,
         "POST /upload HTTP/1.1\r\n"
         "Host: h\r\n"
         "Content-Type: multipart/form-data; boundary=XBOUND123\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 if (up_exchange("upload-success")) return 1;
 UPC(up_contains("\"status\":\"success\""));
 UPC(up_contains("\"name\":\"vmlinux.oct3-mp\""));
 UPC(up_contains("\"size\":12288"));
 UPC(up_contains("\"type\":\"elf\""));
 UPC(memcmp(upload_sink, elf_file, sizeof(elf_file)) == 0);

 /* 2. Truncated body (FIN before Content-Length bytes arrived). */
 mlen = up_build_multipart("XBOUND123", "vmlinux.oct3-mp",
                           elf_file, sizeof(elf_file));
 sprintf(head,
         "POST /upload HTTP/1.1\r\n"
         "Host: h\r\n"
         "Content-Type: multipart/form-data; boundary=XBOUND123\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 up_truncate_at = (u32)strlen(head) + 4096;
 if (up_exchange("upload-truncated")) return 1;
 UPC(up_contains("\"status\":\"fail\""));
 UPC(up_contains("\"type\":\"part_not_found\""));
 UPC(!up_contains("\"status\":\"success\""));

 /* 3. POST with a body to a non-upload route: drained, semantics kept. */
 {
  char body[101];
  memset(body, 0x41, 100);
  body[100] = '\0';
  sprintf(head,
          "POST /api/status HTTP/1.1\r\n"
          "Host: h\r\n"
          "Content-Length: 100\r\n\r\n");
  up_set_wire(head, (const u8 *)body, 100);
 }
 if (up_exchange("post-api-body-drained")) return 1;
 UPC(up_contains("HTTP/1.1 405 Method Not Allowed"));
 UPC(up_contains("Allow: GET, HEAD"));

 /* 4. GET /upload keeps 405 with the POST-only Allow list. */
 up_set_wire("GET /upload HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (up_exchange("get-upload-405")) return 1;
 UPC(up_contains("HTTP/1.1 405 Method Not Allowed"));
 UPC(up_contains("Allow: POST"));

 /* 5. Announced body beyond the RAM receive cap: 413 without draining. */
 up_set_wire("POST /upload HTTP/1.1\r\nHost: h\r\n"
             "Content-Type: multipart/form-data; boundary=XBOUND123\r\n"
             "Content-Length: 68157440\r\n\r\n", NULL, 0);
 if (up_exchange("upload-413")) return 1;
 UPC(up_contains("HTTP/1.1 413 Payload Too Large"));

 /* 6. Non-multipart POST /upload: drained, then an honest failure JSON. */
 up_set_wire("POST /upload HTTP/1.1\r\nHost: h\r\n"
             "Content-Type: application/octet-stream\r\n"
             "Content-Length: 64\r\n\r\n"
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
             NULL, 0);
 if (up_exchange("upload-bad-framing")) return 1;
 UPC(up_contains("\"status\":\"fail\""));
 UPC(up_contains("\"type\":\"part_not_found\""));

 printf("UPLOAD HOST: PASS; checks=%u failures=%u\n",
        up_checks, up_failures);
 return up_failures ? 1 : 0;
}
