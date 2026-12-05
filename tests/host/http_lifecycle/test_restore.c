/*
 * R stage: full-image restore (/restore/plan, /restore/segment,
 * /restore/zero) against a 40 MiB in-RAM fake eMMC (three segments:
 * 16 + 16 + 8 MiB).  Asserts: plan validation writes nothing; allow_p2 is
 * mandatory; the token gates every segment; a corrupted upload (CRC) is
 * refused before any write; segment 0 is accepted only last and LBA 0 is
 * the very last sector programmed; the group holding LBA 0 is never
 * erased; a zero segment is not programmed when the erase already reads
 * back zero, and is programmed when it does not; a replay never rewrites;
 * a re-plan of the same file resumes with the same token; the restored
 * disk equals the image and its table is reported.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx restore_fixture_eth_rx
#define http_handler_storage_fill foreground_noop_storage_fill
#include "test_foreground.c"
#undef eth_rx
#undef main
#undef http_handler_storage_fill
void eth_rx(void);
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned rs_checks, rs_failures;
#define RSC(x) do { rs_checks++; if (!(x)) { rs_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
 response_capture_len < 900 ? (int)response_capture_len : 900, \
 (const char *)response_capture); } } while (0)

#define SEG (16u * 1024u * 1024u)
#define DISK_SECTORS 81920u /* 40 MiB */
#define DISK_BYTES (DISK_SECTORS * 512u)

static u8 sink[SEG];
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(sink)) return -1;
 *base = sink;
 return 0;
}

void http_handler_storage_fill(struct http_handler_storage *st)
{
 memset(st, 0, sizeof(*st));
}

/* ---- fake eMMC ---- */
static u8 disk[DISK_BYTES];
static u8 image[DISK_BYTES];
static u8 erase_val;
static unsigned disk_writes, erase_calls;
static unsigned long last_write_lba, min_erase_lba;

static unsigned long rs_block_write(int dev, unsigned long start,
                                    lbaint_t n, const void *buf)
{
 (void)dev;
 if (start + n > DISK_SECTORS) return 0;
 memcpy(disk + start * 512u, buf, n * 512u);
 disk_writes += (unsigned)n;
 last_write_lba = start + n - 1;
 return n;
}
static unsigned long rs_block_read(int dev, unsigned long start,
                                   lbaint_t n, void *buf)
{
 (void)dev;
 if (start + n > DISK_SECTORS) return 0;
 memcpy(buf, disk + start * 512u, n * 512u);
 return n;
}
static unsigned long rs_block_erase(int dev, unsigned long start,
                                    lbaint_t n)
{
 (void)dev;
 if (start + n > DISK_SECTORS) return 0;
 /* the card works in whole 1024-sector groups */
 if (start % 1024u || n % 1024u) return 0;
 memset(disk + start * 512u, erase_val, n * 512u);
 erase_calls++;
 if (start < min_erase_lba) min_erase_lba = start;
 return n;
}
static block_dev_desc_t fake_mmc = {
 .dev = 0, .type = 0, .blksz = 512, .lba = DISK_SECTORS,
 .block_read = rs_block_read, .block_write = rs_block_write,
 .block_erase = rs_block_erase,
};
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return &fake_mmc;
}
static int rs_read(void *ctx, uint64_t lba, uint8_t sector[512])
{
 (void)ctx;
 return rs_block_read(0, (unsigned long)lba, 1, sector) == 1 ? 0 : -1;
}
int pa220_host_storage_scan(struct pa220_partition_table *out)
{
 return pa220_partition_scan(rs_read, NULL, DISK_SECTORS, out);
}
struct spi_flash *pa220_host_flash_probe(void)
{
 return NULL;
}

static void put32le(u8 *p, u32 v)
{
 p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static void mbr(u8 *m, u32 s1, u32 n1, u32 s2, u32 n2)
{
 memset(m + 446, 0, 64);
 m[446 + 4] = 0x83; put32le(m + 446 + 8, s1); put32le(m + 446 + 12, n1);
 m[462 + 4] = 0x83; put32le(m + 462 + 8, s2); put32le(m + 462 + 12, n2);
 m[510] = 0x55; m[511] = 0xaa;
}

/* Old disk: one partition, garbage everywhere.  Image: two partitions,
 * patterned data in segments 0 and 2, segment 1 entirely zero. */
static void fixtures(void)
{
 u32 i;

 for (i = 0; i < DISK_BYTES; i++) disk[i] = (u8)(i * 13 + 5);
 mbr(disk, 2048, 40000, 42048, 1000);
 memset(image, 0, sizeof(image));
 for (i = 0; i < SEG; i++) image[i] = (u8)(i * 7 + 1);
 for (i = 2 * SEG; i < DISK_BYTES; i++) image[i] = (u8)(i * 3 + 2);
 mbr(image, 2048, 30720, 32768, 49152);
}

/* ---- exchange plumbing (test_repart pacing) ---- */
static u32 rs_seq;
static const u8 *rs_data;
static u32 rs_len, rs_pos;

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
  rs_seq = 5001;
  inject(rs_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (rs_pos < rs_len) {
  u32 n = rs_len - rs_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > 536) n = 536;
  if (rs_pos + n >= rs_len) f |= TCP_FLAG_FIN;
  inject(rs_seq, ack, f, rs_data + rs_pos, (u16)n);
  rs_seq += n;
  if (f & TCP_FLAG_FIN) rs_seq++;
  rs_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(rs_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(rs_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int has(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

static u8 wire[SEG + 1024];
static int exchange(const char *uri, const char *ctype, const u8 *body,
                    u32 n)
{
 u32 hn;
 int rc;

 hn = (u32)sprintf((char *)wire,
                   "POST %s HTTP/1.1\r\nHost: h\r\n"
                   "Content-Type: %s\r\nContent-Length: %u\r\n\r\n",
                   uri, ctype, n);
 if (n) memcpy(wire + hn, body, n);
 rs_data = wire;
 rs_len = hn + n;
 rs_pos = 0;
 reset_exchange("");
 rc = do_pa220_web(NULL, 0, 2, service_argv);
 if (rc || !service_complete || !fin_seen || !response_capture_len) {
  fprintf(stderr, "POST %s: incomplete exchange rc=%d\n", uri, rc);
  return -1;
 }
 return 0;
}

static int plan(const char *kv)
{
 static char body[2048];
 u32 n = 0;
 const char *p = kv;

 while (p && *p) {
  const char *eq = strchr(p, '='), *amp = strchr(p, '&');
  if (!eq) break;
  if (!amp) amp = p + strlen(p);
  n += (u32)sprintf(body + n,
                    "--7f3b9e2a\r\nContent-Disposition: form-data; "
                    "name=\"%.*s\"\r\n\r\n%.*s\r\n",
                    (int)(eq - p), p, (int)(amp - eq - 1), eq + 1);
  p = *amp ? amp + 1 : amp;
 }
 n += (u32)sprintf(body + n, "--7f3b9e2a--\r\n");
 return exchange("/restore/plan", "multipart/form-data; boundary=7f3b9e2a",
                 (const u8 *)body, n);
}

static char token[32];
static int grab_token(void)
{
 const char *k = "\"confirm\":\"";
 u32 i, kl = (u32)strlen(k);

 token[0] = 0;
 for (i = 0; i + kl + 16 <= response_capture_len; i++)
  if (!memcmp(response_capture + i, k, kl)) {
   memcpy(token, response_capture + i + kl, 16);
   token[16] = 0;
   return !memcmp(token, "RESTORE-", 8);
  }
 return 0;
}

static u32 seg_bytes(u32 i)
{
 u32 off = i * SEG;
 return DISK_BYTES - off > SEG ? SEG : DISK_BYTES - off;
}

static int segment(u32 i, const char *tok, int corrupt)
{
 char uri[128];
 u32 crc = pa220_web_crc32(0, image + i * SEG, seg_bytes(i));

 sprintf(uri, "/restore/segment?i=%u&c=%08x&t=%s", i,
         corrupt ? crc ^ 1u : crc, tok);
 return exchange(uri, "application/octet-stream", image + i * SEG,
                 seg_bytes(i));
}
static int zero(u32 i, const char *tok)
{
 char uri[96];

 sprintf(uri, "/restore/zero?i=%u&t=%s", i, tok);
 return exchange(uri, "application/octet-stream", NULL, 0);
}

int main(void)
{
 char kv[160], old_token[32];
 u8 old_lba0[512];
 unsigned w;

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
 fixtures();
 memcpy(old_lba0, disk, 512);
 erase_val = 0x00;
 min_erase_lba = ~0UL;

 /* rs-1: validation; nothing written. */
 disk_writes = 0;
 sprintf(kv, "size=%u&allow_p2=0&name=disk.img", DISK_BYTES);
 if (plan(kv)) return 1;
 RSC(has("\"p2_protected\""));
 sprintf(kv, "size=%u&allow_p2=1", DISK_BYTES + 100u);
 if (plan(kv)) return 1;
 RSC(has("\"bad_size\""));
 sprintf(kv, "size=%u&allow_p2=1", DISK_BYTES + 512u);
 if (plan(kv)) return 1;
 RSC(has("\"too_large\""));
 sprintf(kv, "size=%u&length=1000&allow_p2=1", DISK_BYTES);
 if (plan(kv)) return 1;
 RSC(has("\"bad_size\""));
 RSC(disk_writes == 0 && erase_calls == 0);
 if (zero(1, "RESTORE-00000000")) return 1;
 RSC(has("\"not_planned\""));

 /* rs-2: plan. */
 sprintf(kv, "size=%u&allow_p2=1&name=disk.img", DISK_BYTES);
 if (plan(kv)) return 1;
 RSC(has("\"status\":\"success\"") && grab_token());
 RSC(has("\"segments\":3") && has("\"done\":0") && has("\"map\":\"00\""));
 RSC(has("\"segment\":16777216") && has("\"format\":\"DOS/MBR\""));
 RSC(has("\"current\":[{\"index\":1"));
 RSC(disk_writes == 0);

 /* rs-3: gates. */
 if (segment(0, token, 0)) return 1;
 RSC(has("\"order\"") && disk_writes == 0);
 if (segment(2, "RESTORE-deadbeef", 0)) return 1;
 RSC(has("\"confirm_mismatch\"") && disk_writes == 0);
 if (segment(2, token, 1)) return 1;
 RSC(has("\"crc_mismatch\"") && disk_writes == 0 && erase_calls == 0);
 RSC(!memcmp(disk, old_lba0, 512));

 /* rs-4: data segment 2 (8 MiB tail). */
 if (segment(2, token, 0)) return 1;
 RSC(has("\"verified\":1") && has("\"index\":2") && has("\"done\":1"));
 RSC(!memcmp(disk + 2 * SEG, image + 2 * SEG, seg_bytes(2)));
 RSC(!memcmp(disk, old_lba0, 512)); /* old table still live */

 /* rs-5: zero segment 1; the erase reads back zero -> no programming. */
 w = disk_writes;
 if (zero(1, token)) return 1;
 RSC(has("\"verified\":1") && has("\"zero_skipped\":32"));
 RSC(disk_writes == w);
 RSC(!memcmp(disk + SEG, image + SEG, SEG));

 /* rs-6: replay never rewrites. */
 w = disk_writes;
 if (segment(2, token, 0)) return 1;
 RSC(has("\"replay\":1") && disk_writes == w);

 /* rs-7: re-plan of the same file resumes with the same token. */
 strcpy(old_token, token);
 if (plan(kv)) return 1;
 RSC(grab_token() && !strcmp(token, old_token));
 RSC(has("\"done\":2") && has("\"map\":\"06\""));

 /* rs-8: segment 0 last; LBA 0 is the final sector; group 0 never
  * erased. */
 if (segment(0, token, 0)) return 1;
 RSC(has("\"complete\":1") && has("\"done\":3"));
 RSC(has("\"table\":[{\"index\":1,\"kind\":\"PRIMARY\",\"type\":\"0x83\","
         "\"start_lba\":2048,\"sectors\":30720,"
         "\"label\":\"part1\"}")); /* v31 label (host: no fs) */
 RSC(has("\"start_lba\":32768,\"sectors\":49152"));
 RSC(last_write_lba == 0);
 RSC(min_erase_lba >= 1024);
 RSC(!memcmp(disk, image, DISK_BYTES));

 /* rs-9: after completion a replay still answers, a new segment does
  * not write. */
 w = disk_writes;
 if (segment(1, token, 0)) return 1;
 RSC(has("\"replay\":1") && disk_writes == w);

 /* rs-10: fresh plan, erase reads back 0xff -> zero segment is
  * programmed and verified; length limits the segment count. */
 fixtures();
 erase_val = 0xff;
 sprintf(kv, "size=%u&length=%u&allow_p2=1&name=disk2.img", DISK_BYTES,
         2u * SEG);
 if (plan(kv)) return 1;
 RSC(grab_token() && has("\"segments\":2") && has("\"done\":0"));
 if (zero(1, token)) return 1;
 RSC(has("\"verified\":1") && has("\"zero_skipped\":0"));
 RSC(!memcmp(disk + SEG, image + SEG, SEG));
 if (segment(0, token, 0)) return 1;
 RSC(has("\"complete\":1"));
 RSC(!memcmp(disk, image, 2 * SEG));
 /* bytes past the written length are untouched */
 RSC(disk[2 * SEG] == (u8)((2u * SEG) * 13u + 5u));

 fprintf(stderr, "RESTORE HOST: checks=%u failures=%u\n", rs_checks,
         rs_failures);
 if (rs_failures) return 1;
 fprintf(stderr, "RESTORE HOST: PASS\n");
 return 0;
}
