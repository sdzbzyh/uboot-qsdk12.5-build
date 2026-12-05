/*
 * K7.5(A) flash backup export: the uBootKit POST /backup contract over a
 * paced wire stream through the real foreground service loop.
 * Drives multipart form requests (mode/target/start/size) and asserts the
 * octet-stream window arithmetic, the Content-Disposition filename, the
 * 405/400/413 failure surface, and the flash-refill chunk continuity.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx backup_fixture_eth_rx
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

static unsigned bk_checks, bk_failures;
#define BKC(x) do { bk_checks++; if (!(x)) { bk_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
  response_capture_len < 460 ? (int)response_capture_len : 460, \
  (const char *)response_capture); } } while (0)

/* Host RAM sink standing in for the device load area (unused here but
 * linked through the shared upload drain). */
static u8 backup_sink[64 * 1024];
/* K7.5(C): the backup tests never drive the U-Boot apply path; the weak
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
 if (bytes > sizeof(backup_sink)) return -1;
 *base = backup_sink;
 return 0;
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

/* K7.5(A): storage snapshot the page would see on /sysinfo.  Deliberately
 * scaled down (64 KiB flash) so full exports stay inside the capture
 * window while still crossing several 8 KiB refill chunk boundaries. */
void http_handler_storage_fill(struct http_handler_storage *st)
{
 memset(st, 0, sizeof(*st));
 st->spi_present = 1;
 st->spi_size = 0x10000ULL;
 st->spi_page_size = 256;
 st->spi_sector_size = 4096;
 st->spi_block_size = 64 * 1024;
 st->spi_erase_size = 4096;
 st->spi_parts = 3;
 st->spi_part[0] = (struct http_handler_partition){"stage1", 0x0000ULL, 0x0800ULL, 0};
 st->spi_part[1] = (struct http_handler_partition){"stage2", 0x1000ULL, 0x2000ULL, 0};
 st->spi_part[2] = (struct http_handler_partition){"uboot-oem", 0x4000ULL, 0x8000ULL, 0};
 st->mmc_present = 1;
 st->mmc_size = 0x6C0000000ULL;
 st->mmc_block_size = 512;
 strcpy(st->mmc_version, "Host MMC 0");
 st->mmc_parts = 2;
 st->mmc_part[0] = (struct http_handler_partition){"part1", 0x200000ULL, 0x100000ULL, 1};
 /* v31: rows carry the filesystem label; "partN" stays an alias. */
 st->mmc_part[1] = (struct http_handler_partition){"sysroot0", 0x1200000ULL, 0x20000ULL, 2};
}

/* Exchange script state (same pacing scheme as test_upload). */
static u32 bk_seq;
static const u8 *bk_data;
static u32 bk_len;
static u32 bk_pos;
static u32 bk_chunk_size = 500;
static u8 bk_body[8192];
/* v32 sliding window: when set, the peer ACKs only the oldest 1460
 * outstanding bytes per tick (deliberately not segment aligned), so data
 * is always in flight.  bk_sliding_seen counts ticks where the device sent
 * new data although the previous partial ACK left bytes outstanding --
 * impossible with the v31 stop-and-wait gate. */
static int bk_partial_ack;
static u32 bk_partial_nxt;
static int bk_partial_armed;
static unsigned bk_sliding_seen;
static unsigned bk_partial_ticks;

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
  bk_seq = 5001;
  inject(bk_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (bk_pos < bk_len) {
  u32 n = bk_len - bk_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > bk_chunk_size)
   n = bk_chunk_size;
  if (bk_pos + n >= bk_len)
   f |= TCP_FLAG_FIN;
  inject(bk_seq, ack, f, bk_data + bk_pos, (u16)n);
  bk_seq += n;
  if (f & TCP_FLAG_FIN)
   bk_seq++;
  bk_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(bk_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 if (bk_partial_ack) {
  u32 una = pa220_web_connection.snd_una;
  u32 nxt = pa220_web_connection.snd_nxt;

  if (bk_partial_armed && nxt != bk_partial_nxt)
   bk_sliding_seen++;
  bk_partial_armed = 0;
  if (nxt - una > 1460) {
   ack = una + 1460;
   bk_partial_nxt = nxt;
   bk_partial_armed = 1;
   bk_partial_ticks++;
  }
 }
 inject(bk_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int bk_exchange(const char *label)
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

static void bk_set_wire(const char *head, const u8 *tail, u32 tail_len)
{
 static u8 wire[64 * 1024];
 u32 hn = (u32)strlen(head);

 memcpy(wire, head, hn);
 memcpy(wire + hn, tail, tail_len);
 bk_data = wire;
 bk_len = hn + tail_len;
 bk_pos = 0;
}

static int bk_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

/* Offset of the response body inside the capture (after CRLFCRLF). */
static u32 bk_body_offset(void)
{
 u16 i;

 for (i = 0; (u32)(i + 3) < response_capture_len; i++)
  if (response_capture[i] == '\r' && response_capture[i + 1] == '\n' &&
      response_capture[i + 2] == '\r' && response_capture[i + 3] == '\n')
   return (u32)i + 4;
 return 0;
}

/* The host stub content: byte(off) = (off*31 + 7) & 0xff. */
static u8 bk_expected(u64 off)
{
 return (u8)((off * 31u + 7u) & 0xffu);
}

static u32 bk_build_form(const char *mode, const char *target,
                         const char *start, const char *size)
{
 u32 n = 0;

 if (mode)
  n += (u32)sprintf((char *)bk_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"mode\"\r\n"
                    "\r\n%s\r\n", mode);
 if (target)
  n += (u32)sprintf((char *)bk_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"target\"\r\n"
                    "\r\n%s\r\n", target);
 if (start)
  n += (u32)sprintf((char *)bk_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"start\"\r\n"
                    "\r\n%s\r\n", start);
 if (size)
  n += (u32)sprintf((char *)bk_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"size\"\r\n"
                    "\r\n%s\r\n", size);
 n += (u32)sprintf((char *)bk_body + n, "--7f3b9e2a--\r\n");
 return n;
}

static int bk_post(const char *label, const char *mode, const char *target,
                   const char *start, const char *size)
{
 char head[512];
 u32 mlen = bk_build_form(mode, target, start, size);

 sprintf(head,
         "POST /backup HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", mlen);
 bk_set_wire(head, bk_body, mlen);
 return bk_exchange(label);
}

int main(void)
{
 u32 off;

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

 /* bk-1: GET /backup is method-gated with the per-URI Allow list. */
 bk_set_wire("GET /backup HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (bk_exchange("bk-get-405")) return 1;
 BKC(bk_contains("HTTP/1.1 405 Method Not Allowed"));
 BKC(bk_contains("Allow: POST"));

 /* bk-2: HEAD gets the same gate with no body. */
 bk_set_wire("HEAD /backup HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (bk_exchange("bk-head-405")) return 1;
 BKC(bk_contains("HTTP/1.1 405 Method Not Allowed"));

 /* bk-3: full raw SPI export — header, disposition, length, and the
  * streamed body follow the stub pattern across refill boundaries. */
 if (bk_post("bk-full-spi", "full", "raw:spi", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 200 OK"));
 BKC(bk_contains("Content-Type: application/octet-stream"));
 BKC(bk_contains("Content-Disposition: attachment; filename="
                 "\"raw_spi_00000000_00010000.bin\""));
 BKC(bk_contains("Content-Length: 65536"));
 off = bk_body_offset();
 BKC(off);
 BKC(response_capture[off] == bk_expected(0));
 BKC(response_capture[off + 8191] == bk_expected(8191));
 BKC(response_capture[off + 8192] == bk_expected(8192));
 BKC(response_capture[off + 65535] == bk_expected(65535));

 /* bk-4: full smem partition export resolves its window from the
  * snapshot rows (base 0x1000, size 0x2000). */
 if (bk_post("bk-full-smem", "full", "smem:stage2", NULL, NULL)) return 1;
 BKC(bk_contains("Content-Disposition: attachment; filename="
                 "\"smem_stage2_00001000_00002000.bin\""));
 BKC(bk_contains("Content-Length: 8192"));
 off = bk_body_offset();
 BKC(response_capture[off] == bk_expected(0x1000));
 BKC(response_capture[off + 8191] == bk_expected(0x1fff));

 /* bk-5: range over raw SPI, decimal window. */
 if (bk_post("bk-range-spi", "range", "raw:spi", "4096", "256")) return 1;
 BKC(bk_contains("Content-Length: 256"));
 off = bk_body_offset();
 BKC(response_capture[off] == bk_expected(4096));
 BKC(response_capture[off + 255] == bk_expected(4096 + 255));

 /* bk-6: the same window in hex form. */
 if (bk_post("bk-range-hex", "range", "raw:spi", "0x1000", "0x100")) return 1;
 BKC(bk_contains("Content-Length: 256"));
 off = bk_body_offset();
 BKC(response_capture[off] == bk_expected(4096));

 /* bk-7: range on a live MBR partition (MMC source). */
 if (bk_post("bk-range-mmc", "range", "mmc:part2", "512", "4096")) return 1;
 BKC(bk_contains("Content-Length: 4096"));
 off = bk_body_offset();
 BKC(response_capture[off] == bk_expected(0x1200000 + 512));
 BKC(response_capture[off + 4095] == bk_expected(0x1200000 + 512 + 4095));

 /* bk-7b (v31): the same partition by its label. */
 if (bk_post("bk-range-mmc-label", "range", "mmc:sysroot0", "512", "4096")) return 1;
 BKC(bk_contains("Content-Length: 4096"));
 off = bk_body_offset();
 BKC(response_capture[off] == bk_expected(0x1200000 + 512));

 /* bk-8: a whole-device MMC export exceeds the u32 Content-Length
  * contract and is rejected before any header is sent. */
 if (bk_post("bk-full-mmc-oversize", "full", "raw:mmc", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));

 /* bk-9: absent targets fail closed. */
 if (bk_post("bk-raw-nand", "full", "raw:nand", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-unknown-smem", "full", "smem:nope", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-unknown-mmc", "full", "mmc:part9", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-unknown-token", "full", "p1", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));

 /* bk-10: out-of-window range requests fail closed. */
 if (bk_post("bk-range-oob", "range", "raw:spi", "0xFE00", "0x400")) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-range-zero", "range", "raw:spi", "0", "0")) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-range-below", "range", "smem:stage2", "0x1FF0", "0x20")) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));

 /* bk-11: mode/target validation. */
 if (bk_post("bk-mode-bogus", "bogus", "raw:spi", NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-range-no-num", "range", "raw:spi", "0xZZ", "16")) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));
 if (bk_post("bk-no-target", "full", NULL, NULL, NULL)) return 1;
 BKC(bk_contains("HTTP/1.1 400 Bad Request"));

 /* bk-12: a form larger than the capture window is a 413. */
 {
  char head[512];

  sprintf(head,
          "POST /backup HTTP/1.1\r\nHost: h\r\n"
          "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
          "Content-Length: %u\r\n\r\n", 5000);
  bk_set_wire(head, NULL, 0);
 }
 if (bk_exchange("bk-413")) return 1;
 BKC(bk_contains("HTTP/1.1 413"));

 /* bk-13: a healthy export still streams after the failure cases
  * (state was cleared between connections). */
 if (bk_post("bk-full-smem-again", "full", "smem:uboot-oem", NULL, NULL))
  return 1;
 BKC(bk_contains("Content-Disposition: attachment; filename="
                 "\"smem_uboot-oem_00004000_00008000.bin\""));
 BKC(bk_contains("Content-Length: 32768"));
 off = bk_body_offset();
 BKC(response_capture[off] == bk_expected(0x4000));
 BKC(response_capture[off + 32767] == bk_expected(0x4000 + 32767));

 /* bk-14 (v32): sliding window.  With only partial ACKs the device
  * must keep sending while bytes are outstanding, the body must stay
  * intact across the non-aligned ring head trims, and FIN still waits
  * for the final ACK (bk_exchange checks FIN + completion). */
 bk_partial_ack = 1;
 bk_partial_armed = 0;
 bk_sliding_seen = 0;
 bk_partial_ticks = 0;
 if (bk_post("bk-sliding", "full", "raw:spi", NULL, NULL)) return 1;
 bk_partial_ack = 0;
 BKC(bk_partial_ticks > 8);
 BKC(bk_sliding_seen > 8);
 BKC(bk_contains("Content-Length: 65536"));
 off = bk_body_offset();
 BKC(off);
 {
  u32 i, bad = 0;

  for (i = 0; i < 65536; i++)
   if (response_capture[off + i] != bk_expected(i))
    bad++;
  BKC(bad == 0);
  BKC(response_capture_len == off + 65536);
 }
 BKC(!pa220_web_connection.pending || pa220_web_connection.state != TCP_CORE_ESTABLISHED);

 fprintf(stderr, "BACKUP HOST: checks=%u failures=%u\n", bk_checks,
         bk_failures);
 if (bk_failures) return 1;
 fprintf(stderr, "BACKUP HOST: PASS\n");
 return 0;
}
