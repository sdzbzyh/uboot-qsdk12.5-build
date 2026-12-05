/*
 * K7.5(C) in-page U-Boot upgrade: the gated chunked apply walk over a
 * fake SPI flash.  Drives upload (multipart, field "uboot"), the /result
 * U-Boot plan arm, the literal confirm gate, the 64 KiB erase/write/
 * readback chunk walk, and the final whole-window CRC verification.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx uboot_fixture_eth_rx
#define http_handler_storage_fill foreground_noop_storage_fill
#include "test_foreground.c"
#undef eth_rx
#undef main
#undef http_handler_storage_fill
/* The eth_rx macro rename also rewrote the shim prototype; restore the
 * declaration the dispatcher include below relies on (GCC 14 turns the
 * implicit call into an error). */
void eth_rx(void);
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned ub_checks, ub_failures;
#define UBC(x) do { ub_checks++; if (!(x)) { ub_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
  response_capture_len < 520 ? (int)response_capture_len : 520, \
  (const char *)response_capture); } } while (0)

/* Host RAM sink standing in for the device load area. */
static u8 uboot_sink[192 * 1024];
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(uboot_sink)) return -1;
 *base = uboot_sink;
 return 0;
}

/* K7.5(B): storage snapshot the /sysinfo card (and nothing in the uboot
 * apply path — it re-reads the RAM image directly) would see. */
void http_handler_storage_fill(struct http_handler_storage *st)
{
 memset(st, 0, sizeof(*st));
}

/* K5: factory-like PA-220 eMMC inventory (same table as test_upload). */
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

/* Fake 16 MiB SPI flash: erase sets 0xFF, write programs bytes, read
 * copies back.  Seeded with 0x5A so unwritten windows are detectable. */
static u8 flash_image[16 * 1024 * 1024];
static int fk_read(struct spi_flash *f, u32 off, size_t len, void *buf)
{
 (void)f;
 if (off + len > sizeof(flash_image)) return -1;
 memcpy(buf, flash_image + off, len);
 return 0;
}
static int fk_write(struct spi_flash *f, u32 off, size_t len, const void *buf)
{
 (void)f;
 if (off + len > sizeof(flash_image)) return -1;
 memcpy(flash_image + off, buf, len);
 return 0;
}
/* v32: models the board driver for the W25Q128BV (SECT_4K): 64 KiB
 * sectors, erase command 0x20 with 4 KiB granularity.  Each erase call
 * records the command/size in effect, like spi_flash_cmd_erase_ops(). */
static unsigned fk_erase_calls, fk_erase_64k_calls;
static u8 fk_last_cmd;
static u32 fk_last_size;
static int fk_erase(struct spi_flash *f, u32 off, size_t len)
{
 if (off + len > sizeof(flash_image)) return -1;
 if (off % f->erase_size || len % f->erase_size) return -1;
 fk_erase_calls++;
 fk_last_cmd = f->erase_cmd;
 fk_last_size = f->erase_size;
 if (f->erase_cmd == 0xd8 && f->erase_size == 65536 && len == 65536)
  fk_erase_64k_calls++;
 memset(flash_image + off, 0xFF, len);
 return 0;
}
static struct spi_flash fake_flash = {
 .size = sizeof(flash_image),
 .page_size = 256,
 .sector_size = 64 * 1024,
 .erase_size = 4096,
 .erase_cmd = 0x20,
 .read = fk_read,
 .write = fk_write,
 .erase = fk_erase,
};
struct spi_flash *pa220_host_flash_probe(void)
{
 return &fake_flash;
}

/* K8: the uboot apply path never touches eMMC. */
struct block_dev_desc;
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return NULL;
}

/* zlib-style crc32 (per-call xor in/out), same as pa220_image.c. */
static u32 fk_crc32(u32 crc, const u8 *p, u32 len)
{
 u32 bit;
 u32 i;

 crc ^= 0xffffffffU;
 for (i = 0; i < len; i++) {
  crc ^= p[i];
  for (bit = 0; bit < 8; bit++)
   crc = (crc >> 1) ^ ((crc & 1U) ? 0xedb88320U : 0U);
 }
 return crc ^ 0xffffffffU;
}

static void fk_put16(u8 *p, u16 v) { p[0]=(u8)(v>>8); p[1]=(u8)v; }
static void fk_put32(u8 *p, u32 v)
{
 p[0]=(u8)(v>>24); p[1]=(u8)(v>>16); p[2]=(u8)(v>>8); p[3]=(u8)v;
}

/* OCTEON bootloader image, 0xC0 header + patterned payload. */
static u32 ub_build_octeon(u8 *out, u32 payload_len)
{
 u32 hlen = 0xC0, total = hlen + payload_len, i, dcrc, hcrc;

 memset(out, 0, hlen);
 out[8] = 'B'; out[9] = 'O'; out[10] = 'O'; out[11] = 'T';
 fk_put16(out + 16, hlen);
 fk_put16(out + 18, 1);              /* major */
 fk_put16(out + 20, 1);              /* minor */
 fk_put16(out + 22, 20021);          /* PA-220 board type */
 fk_put32(out + 24, payload_len);    /* dlen */
 /* dcrc filled below; hcrc covers [0,12) ++ [16,hlen) */
 fk_put32(out + 32, 0xFFFFFFFFu);    /* load addr hi (LE view; parser reads BE64) */
 out[32] = 0xFF; out[33] = 0xFF; out[34] = 0xFF; out[35] = 0xFF;
 out[36] = 0xC0; out[37] = 0x00; out[38] = 0x00; out[39] = 0x00;
 fk_put16(out + 44, 3);              /* type 3 = NOR bootloader */
 for (i = 0; i < payload_len; i++)
  out[hlen + i] = (u8)((i * 13u + 5u) & 0xffu);
 dcrc = fk_crc32(0, out + hlen, payload_len);
 fk_put32(out + 28, dcrc);
 hcrc = fk_crc32(0, out, 12);
 hcrc = fk_crc32(hcrc, out + 16, hlen - 16);
 fk_put32(out + 12, hcrc);
 return total;
}

/* Exchange script state (same pacing scheme as test_upload). */
static u32 ub_seq;
static const u8 *ub_data;
static u32 ub_len;
static u32 ub_pos;
static u32 ub_chunk_size = 500;
static u8 ub_body[16 * 1024];

void eth_rx(void)
{
 u32 ack = last_server_end();
 u8 flags = last_output_len >= 20 ? last_output[13] : 0;


 if (rx_events == 0) {
  inject(5000, 0, TCP_FLAG_SYN, NULL, 0);
  rx_events++;
  return;
 }
 if (rx_events == 1) {
  ub_seq = 5001;
  inject(ub_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (ub_pos < ub_len) {
  u32 n = ub_len - ub_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > ub_chunk_size)
   n = ub_chunk_size;
  if (ub_pos + n >= ub_len)
   f |= TCP_FLAG_FIN;
  inject(ub_seq, ack, f, ub_data + ub_pos, (u16)n);
  ub_seq += n;
  if (f & TCP_FLAG_FIN)
   ub_seq++;
  ub_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(ub_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(ub_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int ub_exchange(const char *label)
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

static void ub_set_wire(const char *head, const u8 *tail, u32 tail_len)
{
 static u8 wire[64 * 1024];
 u32 hn = (u32)strlen(head);

 memcpy(wire, head, hn);
 memcpy(wire + hn, tail, tail_len);
 ub_data = wire;
 ub_len = hn + tail_len;
 ub_pos = 0;
}

static int ub_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

/* v28c: the auto_reboot form value posted by ub_post_form. */
static const char *ub_auto_reboot = "false";

static u32 ub_build_form(const char *confirm, const char *offset)
{
 u32 n = 0;

 n += (u32)sprintf((char *)ub_body + n,
                   "--7f3b9e2a\r\n"
                   "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
                   "\r\n%s\r\n", ub_auto_reboot);
 if (confirm)
  n += (u32)sprintf((char *)ub_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"confirm\"\r\n"
                    "\r\n%s\r\n", confirm);
 if (offset)
  n += (u32)sprintf((char *)ub_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"offset\"\r\n"
                    "\r\n%s\r\n", offset);
 n += (u32)sprintf((char *)ub_body + n, "--7f3b9e2a--\r\n");
 return n;
}

static int ub_post_form(const char *label, const char *uri,
                        const char *confirm, const char *offset)
{
 char head[512];
 u32 mlen = ub_build_form(confirm, offset);

 sprintf(head,
         "POST %s HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", uri, mlen);
 ub_set_wire(head, ub_body, mlen);
 return ub_exchange(label);
}

static int ub_upload(const char *label, const u8 *file, u32 file_len)
{
 char head[512];
 static u8 wire[192 * 1024 + 1024];
 u32 n = 0, i, hn;

 n += (u32)sprintf((char *)wire,
                   "--7f3b9e2a\r\n"
                   "Content-Disposition: form-data; name=\"uboot\"; "
                   "filename=\"u-boot.bin\"\r\n"
                   "Content-Type: application/octet-stream\r\n\r\n");
 for (i = 0; i < file_len; i++)
  wire[n++] = file[i];
 n += (u32)sprintf((char *)wire + n, "\r\n--7f3b9e2a--\r\n");
 sprintf(head,
         "POST /upload HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", n);
 hn = (u32)strlen(head);
 fprintf(stderr, "[dbg] upload hn=%u body=%u total=%u file=%u\n",
         hn, n, hn + n, file_len);
 memmove(wire + hn, wire, n);
 memcpy(wire, head, hn);
 ub_data = wire;
 ub_len = hn + n;
 ub_pos = 0;
 return ub_exchange(label);
}

/* Copy the confirm token out of the last response. */
static int ub_take_token(char *out, u32 cap)
{
 const char *p = (const char *)response_capture;
 u16 i;

 for (i = 0; (u32)(i + 12) < response_capture_len; i++)
  if (!memcmp(p + i, "\"confirm\":\"", 11)) {
   u32 n = 0;

   i += 11;
   while (i < response_capture_len && p[i] != '"' &&
          n + 1 < cap)
    out[n++] = p[i++];
   out[n] = '\0';
   return 1;
  }
 return 0;
}

int main(void)
{
 static u8 image[0x110C0];

 char token[24];
 u32 total, payload_len;

 /* Fixture globals normally set by the renamed fixture main(). */
 memcpy(&NetOurIP, local_ip, 4);
 memset(&device, 0, sizeof(device));
 strcpy(device.name, "octrgmii0");
 memcpy(device.enetaddr, (u8[]){0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee}, 6);
 device.state = ETH_STATE_ACTIVE;
 board_data.bi_memstart = 0;
 board_data.bi_memsize = 1024ULL * 1024ULL * 1024ULL;
 global_data_storage.bd = &board_data;
 global_data_storage.cpu_clk = 800000000ULL;
 service_argv[0] = "pa220";
 service_argv[1] = "web";
 service_argv[2] = NULL;
 memset(flash_image, 0x5A, sizeof(flash_image));

 /* ub-1: method gates on the new endpoints. */
 ub_set_wire("GET /uboot/apply HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (ub_exchange("ub-get-apply-405")) return 1;
 UBC(ub_contains("HTTP/1.1 405 Method Not Allowed"));
 UBC(ub_contains("Allow: POST"));
 ub_set_wire("POST /uboot/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (ub_exchange("ub-post-plan-405")) return 1;
 UBC(ub_contains("HTTP/1.1 405 Method Not Allowed"));
 UBC(ub_contains("Allow: GET"));

 /* ub-2: fresh boot — nothing armed. */
 ub_set_wire("GET /uboot/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (ub_exchange("ub-plan-not-armed")) return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("not_armed"));
 if (ub_post_form("ub-apply-not-armed", "/uboot/apply", "APPLY-x", "0x0"))
  return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("not_armed"));

 /* ub-3: multi-chunk OCTEON image upload (field name "uboot"). */
 payload_len = 0x11000;
 total = ub_build_octeon(image, payload_len);
 if (ub_upload("ub-upload", image, total)) return 1;
 UBC(ub_contains("\"status\":\"success\""));
 UBC(ub_contains("\"size\":69824"));
 /* K4 /upload contract: the RAM type probe only distinguishes elf/raw;
  * the OCTEON classification happens in /result. */
 UBC(ub_contains("\"type\":\"raw\""));

 /* ub-4: plan is not armed until /result arms it. */
 ub_set_wire("GET /uboot/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (ub_exchange("ub-plan-after-upload")) return 1;
 UBC(ub_contains("not_armed"));

 /* ub-5: POST /result (frozen contract) arms the U-Boot window plan. */
 if (ub_post_form("ub-result", "/result", NULL, NULL)) return 1;
 UBC(ub_contains("\"status\":\"success\""));
 UBC(ub_contains("\"mode\":\"uboot\""));
 UBC(ub_contains("\"target_flash\":\"spi\""));
 UBC(ub_contains("\"window_base\":2424832")); /* 0x250000 */
 UBC(ub_contains("\"window_size\":131072"));
 UBC(ub_contains("\"erase_blocks\":2"));
 UBC(ub_contains("\"payload_offset\":192"));
 UBC(ub_contains("\"payload_size\":69632"));
 UBC(ub_contains("\"confirm\":\"APPLY-"));
 UBC(!ub_take_token(token, sizeof(token)) ? 0 : 1);
 UBC(ub_take_token(token, sizeof(token)));
 UBC(strlen(token) == 14); /* APPLY-xxxxxxxx */

 /* ub-6: wrong token refuses to write. */
 if (ub_post_form("ub-apply-wrong-token", "/uboot/apply", "APPLY-deadbeef",
                  "0x0")) return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("confirm_mismatch"));
 UBC(flash_image[0x250000] == 0x5A); /* nothing was written */

 /* ub-7: bad offsets refuse to write. */
 if (ub_post_form("ub-apply-oob", "/uboot/apply", token, "0x20000"))
  return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("bad_offset"));
 if (ub_post_form("ub-apply-unaligned", "/uboot/apply", token, "4096"))
  return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("bad_offset"));

 /* ub-8: the chunk walk — erase+write+readback per 64 KiB block. */
 if (ub_post_form("ub-apply-chunk0", "/uboot/apply", token, "0x0"))
  return 1;
 UBC(ub_contains("\"status\":\"success\""));
 UBC(ub_contains("\"mode\":\"uboot_apply\""));
 UBC(ub_contains("\"written\":65536"));
 UBC(ub_contains("\"next_offset\":65536"));
 UBC(ub_contains("\"done\":0"));
 UBC(memcmp(flash_image + 0x250000, image, 65536) == 0);
 /* ub-8a (v32): one 64 KiB block erase (0xD8) per chunk, and the
  * driver's own erase command/size are restored afterwards. */
 UBC(fk_erase_calls == 1 && fk_erase_64k_calls == 1);
 UBC(fk_last_cmd == 0xd8 && fk_last_size == 65536);
 UBC(fake_flash.erase_cmd == 0x20 && fake_flash.erase_size == 4096);
 if (ub_post_form("ub-apply-chunk1", "/uboot/apply", token, "0x10000"))
  return 1;
 UBC(ub_contains("\"status\":\"success\""));
 UBC(ub_contains("\"written\":4288"));
 UBC(ub_contains("\"done\":1"));
 UBC(ub_contains("\"verified\":1"));
 UBC(memcmp(flash_image + 0x250000, image, total) == 0);
 {
  u32 i;

  for (i = total; i < (u32)131072; i++)
   if (flash_image[0x250000 + i] != 0xFF) break;
  UBC(i == (u32)131072); /* window tail erased */
 }
 UBC(fk_erase_calls == 2 && fk_erase_64k_calls == 2);
 UBC(fake_flash.erase_cmd == 0x20 && fake_flash.erase_size == 4096);

 /* ub-9: completion disarms; a further apply is refused. */
 /* ub-9b (v25): after completion, an apply carrying the completed
  * plan's own token is answered idempotently with the stored done
  * payload; a wrong token still gets the honest refusal. */
 if (ub_post_form("ub-apply-after-done", "/uboot/apply", token, "0x0"))
  return 1;
 UBC(ub_contains("\"status\":\"success\""));
 UBC(ub_contains("\"done\":1"));
 UBC(ub_contains("\"verified\":1"));
 UBC(ub_contains("\"written\":0"));
 UBC(ub_contains("\"offset\":69824"));
 if (ub_post_form("ub-apply-after-done-wrong", "/uboot/apply",
                  "APPLY-deadbeef", "0x0")) return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("not_armed"));

 /* ub-10: a fresh upload invalidates any armed plan. */
 if (ub_upload("ub-upload-again", image, total)) return 1;
 UBC(ub_contains("\"status\":\"success\""));
 if (ub_post_form("ub-result-2", "/result", NULL, NULL)) return 1;
 UBC(ub_contains("\"mode\":\"uboot\""));
 UBC(ub_take_token(token, sizeof(token)));

 /* ub-10b (v33): apply no longer re-parses + re-CRCs the RAM image per
  * chunk; an upload started half-way through the plan must disarm it. */
 if (ub_post_form("ub-apply-mid-0", "/uboot/apply", token, "0x0"))
  return 1;
 UBC(ub_contains("\"done\":0"));
 if (ub_upload("ub-upload-mid", image, total)) return 1;
 UBC(ub_contains("\"status\":\"success\""));
 if (ub_post_form("ub-apply-mid-1", "/uboot/apply", token, "0x10000"))
  return 1;
 UBC(ub_contains("\"status\":\"fail\""));
 UBC(ub_contains("not_armed"));

 /* ub-11: single-chunk image finishes in one call. */
 {
  static u8 small[0x12F4];

  payload_len = 0x1234;
  total = ub_build_octeon(small, payload_len);
  if (ub_upload("ub-upload-small", small, total)) return 1;
  UBC(ub_contains("\"status\":\"success\""));
  if (ub_post_form("ub-result-3", "/result", NULL, NULL)) return 1;
  UBC(ub_contains("\"window_size\":65536"));
  UBC(ub_take_token(token, sizeof(token)));
  if (ub_post_form("ub-apply-small", "/uboot/apply", token, "0x0"))
   return 1;
  UBC(ub_contains("\"done\":1"));
  UBC(ub_contains("\"verified\":1"));
  UBC(memcmp(flash_image + 0x250000, small, total) == 0);
 }

 /* ub-11b (v28c): "Update & Reboot" on the U-Boot page.  auto_reboot
  * =true at /result must not reset (the plan is only armed), nor may an
  * intermediate chunk; the reset fires exactly once after the final
  * chunk verifies.  auto_reboot=false (ub-8/ub-11 above) never resets. */
 {
  int resets_before = do_reset_stub_count;

  UBC(do_reset_stub_count == resets_before);
  payload_len = 0x11000;
  total = ub_build_octeon(image, payload_len);
  if (ub_upload("ub-upload-reboot", image, total)) return 1;
  UBC(ub_contains("\"status\":\"success\""));
  ub_auto_reboot = "true";
  if (ub_post_form("ub-result-reboot", "/result", NULL, NULL)) return 1;
  ub_auto_reboot = "false";
  UBC(ub_contains("\"mode\":\"uboot\""));
  UBC(do_reset_stub_count == resets_before); /* /result only arms */
  UBC(ub_take_token(token, sizeof(token)));
  if (ub_post_form("ub-apply-reboot-0", "/uboot/apply", token, "0x0"))
   return 1;
  UBC(ub_contains("\"done\":0"));
  UBC(do_reset_stub_count == resets_before); /* not before the end */
  if (ub_post_form("ub-apply-reboot-1", "/uboot/apply", token, "0x10000"))
   return 1;
  UBC(ub_contains("\"done\":1"));
  UBC(ub_contains("\"verified\":1"));
  UBC(memcmp(flash_image + 0x250000, image, total) == 0);
  UBC(do_reset_stub_count == resets_before + 1); /* after verify */
  /* the done-replay must not reset a second time */
  if (ub_post_form("ub-apply-reboot-replay", "/uboot/apply", token, "0x0"))
   return 1;
  UBC(ub_contains("\"done\":1"));
  UBC(do_reset_stub_count == resets_before + 1);
 }

 /* ub-12: reboot contract — GET is 405, POST answers 200 and fires the
  * reset stub only after the response was fully drained. */
 {
  int resets_before = do_reset_stub_count;

  ub_set_wire("GET /reboot HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (ub_exchange("ub-get-reboot-405")) return 1;
  UBC(ub_contains("HTTP/1.1 405 Method Not Allowed"));
  UBC(ub_contains("Allow: POST"));
  UBC(do_reset_stub_count == resets_before);
  ub_set_wire("POST /reboot HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (ub_exchange("ub-post-reboot")) return 1;
  UBC(ub_contains("HTTP/1.1 200 OK"));
  UBC(ub_contains("\"mode\":\"reboot\""));
  UBC(do_reset_stub_count == resets_before + 1);
 }

 /* ub-13: forced reset — a drain that never completes must still reset
  * once the bounded deadline passes (device-side silent-stall guard). */
 {
  int resets_before = do_reset_stub_count;

  pa220_web_reboot_pending = 1;
  pa220_web_reboot_deadline = 0;
  /* Progress is fresh: the guard must stay out of the force path. */
  pa220_web_progress_ms = 1000000;
  /* First tick latches the deadline and must not fire. */
  pa220_web_service(1000000);
  UBC(do_reset_stub_count == resets_before);
  UBC(pa220_web_reboot_pending == 1);
  /* Past the 5s force deadline the reset fires and clears state. */
  pa220_web_service(1000000 + 6000);
  UBC(do_reset_stub_count == resets_before + 1);
  UBC(pa220_web_reboot_pending == 0);
  UBC(pa220_web_reboot_deadline == 0);
 }

 /* ub-14: listener guard — a silent non-LISTEN slot (stalled drain /
  * dead peer) recovers to LISTEN; device evidence: after a 48 MiB
  * upload the /mmc/plan polls timed out with zero responses because
  * the slot never returned to LISTEN. */
 {
  int resets_before = do_reset_stub_count;

  pa220_web_connection.state = TCP_CORE_FIN_WAIT_2;
  pa220_web_reboot_pending = 0;
  pa220_web_reboot_deadline = 0;
  pa220_web_response_ready = 0;
  pa220_web_response_closing = 1; /* we owe the FIN: 4s drain-stall class */
  pa220_web_request_started = 0;
  pa220_web_progress_ms = 2000000;
  pa220_web_service(2000000 + 4500);
  UBC(pa220_web_connection.state == TCP_CORE_LISTEN);
  UBC(do_reset_stub_count == resets_before);
  /* An armed reboot is forced instead of swallowed by the recovery. */
  pa220_web_connection.state = TCP_CORE_FIN_WAIT_2;
  pa220_web_reboot_pending = 1;
  pa220_web_reboot_deadline = 0;
  pa220_web_response_closing = 1;
  pa220_web_progress_ms = 3000000;
  pa220_web_service(3000000 + 4500);
  UBC(do_reset_stub_count == resets_before + 1);
  UBC(pa220_web_reboot_pending == 0);
  pa220_web_reboot_pending = 0;
  pa220_web_reboot_deadline = 0;
  pa220_web_response_closing = 0;
 }

 /* ub-15: idle keep-alive is spared at the 4s in-flight deadline, and
  * the recovery emits a RST so the browser drops the half-open socket
  * immediately (device evidence: a silent recovery left the browser
  * reusing dead pooled sockets - RESET/TIMED_OUT storms). */
 {
  pa220_web_connection.state = TCP_CORE_ESTABLISHED;
  memcpy(pa220_web_connection.local_ip, local_ip, 4);
  memcpy(pa220_web_connection.remote_ip, pa220_web_peer.ip, 4);
  pa220_web_connection.remote_port = 5000;
  /* A retired exchange clears the L2 peer; a real stuck slot always
   * has one, so re-arm it for the RST emit. */
  pa220_web_peer.valid = 1;
  pa220_web_reboot_pending = 0;
  pa220_web_reboot_deadline = 0;
  pa220_web_response_ready = 0;
  pa220_web_response_closing = 0;
  pa220_web_request_started = 0;
  pa220_web_progress_ms = 2000000;
  pa220_web_service(2000000 + 5000);
  UBC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
  pa220_web_service(2000000 + 31000);
  UBC(pa220_web_connection.state == TCP_CORE_LISTEN);
  UBC(last_output_len >= 20 && (last_output[13] & TCP_FLAG_RST) != 0);
 }

 /* ub-16: an upload in progress is NOT an in-flight stall -- the
  * 4s deadline applies only when the server owes bytes.  Device
  * evidence: the guard killed a 48 MiB upload at ~11% (4s at the
  * measured ~1.3 MB/s); the RX refresh + idle classification fix it. */
 {
  pa220_web_connection.state = TCP_CORE_ESTABLISHED;
  memcpy(pa220_web_connection.local_ip, local_ip, 4);
  memcpy(pa220_web_connection.remote_ip, pa220_web_peer.ip, 4);
  pa220_web_connection.remote_port = 5000;
  pa220_web_response_ready = 0;
  pa220_web_response_closing = 0;
  pa220_web_request_started = 1; /* mid-upload */
  pa220_web_progress_ms = 5000000;
  /* Far past the old 4s deadline: an upload survives. */
  pa220_web_service(5000000 + 10000);
  UBC(pa220_web_connection.state == TCP_CORE_ESTABLISHED);
  /* A truly silent upload stall is reaped at the idle window. */
  pa220_web_service(5000000 + 35000);
  UBC(pa220_web_connection.state == TCP_CORE_LISTEN);
 }

 /* ub-17 (v29b): SPI window 0x250000 + 0x200000.  An image whose 64 KiB
  * erase blocks leave the window is refused at /result and at apply. */
 {
  UBC(PA220_WEB_UBOOT_WINDOW == 0x200000ULL);
  UBC(pa220_web_uboot_fits(0x17d3e8ULL));      /* v29 product BIN */
  UBC(pa220_web_uboot_fits(0x180001ULL));      /* past the old window */
  UBC(pa220_web_uboot_fits(0x200000ULL));
  UBC(!pa220_web_uboot_fits(0x1f0001ULL + 0x10000ULL));
  UBC(!pa220_web_uboot_fits(0x200001ULL));
  UBC(!pa220_web_uboot_fits(0ULL));
  {
   struct pa220_image_info big;
   u32 n;

   memset(&big, 0, sizeof(big));
   big.total_size = 0x200001ULL;
   pa220_web_uboot_armed = 0;
   pa220_web_build_uboot_result(&big);
   n = (u32)strlen(pa220_web_json_buf);
   UBC(n > 0 && strstr(pa220_web_json_buf, "too_large") != NULL);
   UBC(pa220_web_uboot_armed == 0);
  }
 }

 fprintf(stderr, "UBOOT HOST: checks=%u failures=%u\n", ub_checks,
         ub_failures);
 if (ub_failures) return 1;
 fprintf(stderr, "UBOOT HOST: PASS\n");
 return 0;
}
