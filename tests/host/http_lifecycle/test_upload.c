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
  response_capture_len < 460 ? (int)response_capture_len : 460, \
  (const char *)response_capture); } } while (0)

/* Host RAM sink standing in for the device load area. */
static u8 upload_sink[128 * 1024];
/* K7.5(C): the upload tests never drive the U-Boot apply path; the weak
 * probe stub only has to resolve the reference. */
struct spi_flash;
struct spi_flash *pa220_host_flash_probe(void)
{
 return NULL;
}

/* K8: these tests never drive the eMMC apply path. */
struct block_dev_desc;
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return NULL;
}

int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(upload_sink)) return -1;
 *base = upload_sink;
 return 0;
}

/* K5: factory-like PA-220 eMMC inventory (P7-3A live numbers). */
int pa220_host_storage_scan(struct pa220_partition_table *out)
{
 static const struct { u32 index; u64 start, sectors; u8 type, kind; } parts[] = {
  {1, 16, 3952, 0x83, PA220_PART_PRIMARY},
  {2, 3968, 8000064, 0x83, PA220_PART_PRIMARY},
  {3, 8004032, 8000064, 0x83, PA220_PART_PRIMARY},
  {5, 16004112, 24000048, 0x83, PA220_PART_LOGICAL},
  {6, 40004176, 8000048, 0x83, PA220_PART_LOGICAL},
  {7, 48004240, 3952, 0x82, PA220_PART_LOGICAL},
  {8, 48008208, 9794544, 0x83, PA220_PART_LOGICAL},
 };
 u32 i;

 memset(out, 0, sizeof(*out));
 out->status = PA220_PT_OK;
 out->format = PA220_PT_DOS_MBR;
 out->capacity = 57802752ULL;
 out->count = (u32)(sizeof(parts) / sizeof(parts[0]));
 for (i = 0; i < out->count; i++) {
  out->parts[i].index = parts[i].index;
  out->parts[i].start_lba = parts[i].start;
  out->parts[i].sectors = parts[i].sectors;
  out->parts[i].type = parts[i].type;
  out->parts[i].kind = parts[i].kind;
 }
 return 0;
}

/* Upload exchange script state. */
static u32 up_seq;
static const u8 *up_data;
static u32 up_len;
static u32 up_pos;
static u32 up_chunk_size = 500;
static u32 up_truncate_at; /* 0 = send everything; else FIN once pos reaches it */
static u8 up_body[128 * 1024];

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
 static u8 wire[160 * 1024];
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

/* Valid minimal MIPS big-endian ELF64: header + one PT_LOAD + filler. */
static void up_build_elf64(u8 *out, u32 total)
{
 static const u8 ident[16] = {0x7f, 'E', 'L', 'F', 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
 u32 i;

 memset(out, 0x5a, total);
 memcpy(out, ident, 16);
 memset(out + 24, 0, 40);                  /* e_entry..e_shstrndx */
 out[16] = 0; out[17] = 2;                 /* e_type = EXEC */
 out[18] = 0; out[19] = 8;                 /* e_machine = EM_MIPS */
 out[20] = 0; out[21] = 0; out[22] = 0; out[23] = 1; /* e_version */
 out[32+7] = 64;                           /* e_phoff = 64 (BE64) */
 out[52] = 0; out[53] = 64;                /* e_ehsize = 64 */
 out[54] = 0; out[55] = 56;                /* e_phentsize = 56 */
 out[56] = 0; out[57] = 1;                 /* e_phnum = 1 */
 out[58] = 0; out[59] = 64;                /* e_shentsize = 64 */
 /* program header at 64 */
 out[64] = 0; out[65] = 0; out[66] = 0; out[67] = 1;      /* PT_LOAD */
 out[68] = 0; out[69] = 0; out[70] = 0; out[71] = 5;      /* R+X */
 out[72+7] = (u8)((64 + 56) & 0xff);       /* p_offset = 120 (LE byte 7 in BE64) */
 memset(out + 72, 0, 40);                  /* p_offset..p_memsz */
 out[96+7] = (u8)((total - 120) & 0xff);   /* p_filesz low byte (BE64) */
 out[104+7] = (u8)((total - 120) & 0xff);  /* p_memsz low byte (BE64) */
 for (i = 120; i < total; i++)
  out[i] = 0x30 + (u8)(i % 10);
}

static u32 up_build_result_form(const char *mode, const char *target,
                                const char *sizes)
{
 u32 n = 0;

 n += (u32)sprintf((char *)up_body + n,
                   "--7f3b9e2a\r\n"
                   "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
                   "\r\nfalse\r\n");
 if (mode)
  n += (u32)sprintf((char *)up_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"mode\"\r\n"
                    "\r\n%s\r\n", mode);
 if (target)
  n += (u32)sprintf((char *)up_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"target\"\r\n"
                    "\r\n%s\r\n", target);
 if (sizes)
  n += (u32)sprintf((char *)up_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"sizes\"\r\n"
                    "\r\n%s\r\n", sizes);
 n += (u32)sprintf((char *)up_body + n, "--7f3b9e2a--\r\n");
 return n;
}

int main(void)
{
 static u8 elf_file[96 * 1024];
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

 up_build_elf64(elf_file, sizeof(elf_file));

 /* K5-1: GET /api/storage returns the read-only inventory. */
 up_set_wire("GET /api/storage HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (up_exchange("k5-storage")) return 1;
 UPC(up_contains("HTTP/1.1 200 OK"));
 UPC(up_contains("\"capacity_sectors\":57802752"));
 UPC(up_contains("\"index\":2,\"kind\":\"PRIMARY\""));
 UPC(up_contains("\"start_lba\":3968"));
 /* v28c: well-formed close (was "]}]"); p8 is the last entry. */
 UPC(up_contains("\"index\":8,\"kind\":\"LOGICAL\""));
 /* v31 label; v34 fs column ("" -- no readable superblock here) */
 UPC(up_contains("\"mb\":4782,\"label\":\"part8\",\"fs\":\"\"}]}}"));
 UPC(!up_contains("}]}]"));

 /* K5-2: POST /result without a validated upload fails honestly. */
 mlen = up_build_result_form("existing", "2", NULL);
 sprintf(head,
         "POST /result HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 if (up_exchange("k5-result-no-upload")) return 1;
 UPC(up_contains("\"status\":\"fail\""));

 /* K5-3: method gates on the web-owned resources. */
 up_set_wire("GET /result HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (up_exchange("k5-get-result-405")) return 1;
 UPC(up_contains("HTTP/1.1 405 Method Not Allowed"));
 UPC(up_contains("Allow: POST"));
 up_set_wire("POST /api/storage HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (up_exchange("k5-post-storage-405")) return 1;
 UPC(up_contains("HTTP/1.1 405 Method Not Allowed"));
 UPC(up_contains("Allow: GET"));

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
 UPC(up_contains("\"size\":98304"));
 UPC(up_contains("\"type\":\"elf\""));
 UPC(memcmp(upload_sink, elf_file, sizeof(elf_file)) == 0);

 /* v28c: part2 (factory rollback slot, LBA 3968) is never a target;
  * the refusal arms nothing. */
 mlen = up_build_result_form("existing", "2", NULL);
 sprintf(head,
         "POST /result HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 if (up_exchange("v28c-result-part2-refused")) return 1;
 UPC(up_contains("\"status\":\"fail\""));
 UPC(up_contains("target overlaps protected part2"));
 UPC(!up_contains("\"install\""));
 up_set_wire("GET /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (up_exchange("v28c-part2-not-armed")) return 1;
 UPC(up_contains("not_armed"));

 /* K5-4: POST /result plans the install into the selected partition. */
 mlen = up_build_result_form("existing", "3", NULL);
 sprintf(head,
         "POST /result HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 if (up_exchange("k5-result-plan")) return 1;
 UPC(up_contains("\"status\":\"success\""));
 UPC(up_contains("\"type\":\"ELF64\""));
 UPC(up_contains("\"manifest\":\"pa220-web-install-v1\""));
 UPC(up_contains("\"mode\":\"existing\""));
 UPC(up_contains("\"target_partition\":3"));
 UPC(up_contains("\"target_start_lba\":8004032"));
 UPC(up_contains("\"target_sectors\":8000064"));
 UPC(up_contains("\"required_sectors\":192"));
 UPC(up_contains("\"repartition\":null"));
 UPC(up_contains("\"reboot\":false"));

 /* K5-5: an out-of-range target is rejected by the planner. */
 mlen = up_build_result_form("existing", "99", NULL);
 sprintf(head,
         "POST /result HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 if (up_exchange("k5-result-bad-target")) return 1;
 UPC(up_contains("\"status\":\"fail\""));
 UPC(up_contains("TARGET_MISMATCH"));

 /* K5-7: the frozen uBootKit main.js posts only auto_reboot; the
	 * default target partition (3) must complete the continue contract. */
 {
  static const char mainjs_body[] =
   "--7f3b9e2a\r\n"
   "Content-Disposition: form-data; name=\"auto_reboot\"\r\n\r\n"
   "false\r\n--7f3b9e2a--\r\n";
  sprintf(head,
          "POST /result HTTP/1.1\r\nHost: h\r\n"
          "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
          "Content-Length: %u\r\n\r\n",
          (u32)(sizeof(mainjs_body) - 1));
  up_set_wire(head, (const u8 *)mainjs_body, (u32)(sizeof(mainjs_body) - 1));
 }
 if (up_exchange("k5-result-mainjs-default")) return 1;
 UPC(up_contains("\"status\":\"success\""));
 /* K8 device session: absent target now defaults to part3. */
 UPC(up_contains("\"target_partition\":3"));
 UPC(up_contains("\"reboot\":false"));

 /* K5-6 (v28c): the v24 plan-only repartition mode is removed -- it
  * armed a write against a table that was never written.  Refused
  * outright; repartitioning is P3. */
 mlen = up_build_result_form("repartition", "5", "2048,2048,1024");
 sprintf(head,
         "POST /result HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 up_set_wire(head, up_body, mlen);
 if (up_exchange("k5-result-repartition")) return 1;
 UPC(up_contains("\"status\":\"fail\""));
 UPC(up_contains("install mode not supported"));
 UPC(!up_contains("\"proposed\""));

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
