/*
 * K8 ptable + cdt: the uBootKit PTABLE and CDT web flows.  Drives a
 * partition-table upload (multipart, field "ptable"), the /result
 * validate + eMMC LBA-0 write + reboot arm, an invalid-table refusal,
 * a device-tree upload (field "cdt"), the /result validate + SPI-flash
 * DTB-window write + reboot arm, and an invalid-DTB refusal.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx ptable_fixture_eth_rx
#define http_handler_storage_fill foreground_noop_storage_fill
#include "test_foreground.c"
#undef eth_rx
#undef main
#undef http_handler_storage_fill
void eth_rx(void);
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned pt_checks, pt_failures;
#define PTC(x) do { pt_checks++; if (!(x)) { pt_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
 response_capture_len < 520 ? (int)response_capture_len : 520, \
 (const char *)response_capture); } } while (0)

static u8 upload_sink[192 * 1024];
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(upload_sink)) return -1;
 *base = upload_sink;
 return 0;
}

void http_handler_storage_fill(struct http_handler_storage *st)
{
 memset(st, 0, sizeof(*st));
}

int pa220_host_storage_scan(struct pa220_partition_table *out)
{
 memset(out, 0, sizeof(*out));
 out->status = PA220_PT_OK;
 out->format = PA220_PT_DOS_MBR;
 out->capacity = 57802752ULL;
 return 0;
}

/* ---- fake eMMC: captures the LBA-0 partition-table write ---- */
static u8 mmc_lba0[512];
static unsigned mmc_write_count;
static unsigned long mmc_block_write(int dev, unsigned long start,
                                     lbaint_t blkcnt, const void *buffer)
{
 (void)dev;
 if (start == 0 && blkcnt == 1) {
  memcpy(mmc_lba0, buffer, 512);
  mmc_write_count++;
 }
 return (unsigned long)blkcnt;
}
static unsigned long mmc_block_read(int dev, unsigned long start,
                                    lbaint_t blkcnt, void *buffer)
{
 (void)dev; (void)start; (void)blkcnt; (void)buffer;
 return 0;
}
static block_dev_desc_t fake_mmc = {
 .dev = 0, .type = 0x83, .blksz = 512, .lba = 57802752ULL,
 .block_read = mmc_block_read, .block_write = mmc_block_write,
};
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return &fake_mmc;
}

/* ---- fake SPI flash: captures the DTB-window write ---- */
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
static int fk_erase(struct spi_flash *f, u32 off, size_t len)
{
 (void)f;
 if (off + len > sizeof(flash_image)) return -1;
 memset(flash_image + off, 0xFF, len);
 return 0;
}
static struct spi_flash fake_flash = {
 .size = sizeof(flash_image), .page_size = 256, .sector_size = 4096,
 .erase_size = 64 * 1024, .read = fk_read, .write = fk_write,
 .erase = fk_erase,
};
struct spi_flash *pa220_host_flash_probe(void)
{
 return &fake_flash;
}

/* ---- image builders ---- */

/* Minimal DOS/MBR: 512 bytes, 0xAA55 signature, one primary entry. */
static u32 pt_build_mbr(u8 *out)
{
 memset(out, 0, 512);
 out[446] = 0x80;        /* boot flag */
 out[450] = 0x83;        /* type 0x83 Linux */
 /* LBA start = 1 (little-endian at offset 454, rd32 in partition.c) */
 out[454] = 1; out[455] = 0; out[456] = 0; out[457] = 0;
 /* sector count = 8 (little-endian at offset 458) */
 out[458] = 8; out[459] = 0; out[460] = 0; out[461] = 0;
 out[510] = 0x55; out[511] = 0xAA; /* signature */
 return 512;
}

/* Minimal valid FDT (128 bytes): magic + header + terminated
 * mem_rsvmap + empty struct/string blocks.  See parse_fdt constraints. */
static u32 pt_build_fdt(u8 *out)
{
 u32 total = 128;

 memset(out, 0, total);
 /* big-endian header */
 out[0] = 0xd0; out[1] = 0x0d; out[2] = 0xfe; out[3] = 0xed; /* magic */
 out[4] = 0; out[5] = 0; out[6] = 0; out[7] = (u8)total;      /* totalsize */
 out[8] = 0; out[9] = 0; out[10] = 0; out[11] = 64;            /* off_dt_struct */
 out[12] = 0; out[13] = 0; out[14] = 0; out[15] = 96;          /* off_dt_str */
 out[16] = 0; out[17] = 0; out[18] = 0; out[19] = 40;          /* off_mem_rsvmap */
 out[20] = 0; out[21] = 0; out[22] = 0; out[23] = 17;          /* version */
 out[24] = 0; out[25] = 0; out[26] = 0; out[27] = 16;          /* last_comp */
 /* out[28..32) boot_cpuid_phys = 0 */
 out[32] = 0; out[33] = 0; out[34] = 0; out[35] = 32;          /* size_dt_strings */
 out[36] = 0; out[37] = 0; out[38] = 0; out[39] = 32;          /* size_dt_struct */
 /* mem_rsvmap at 40: one entry, address=0, length=0 (terminated) */
 return total;
}

/* ---- exchange plumbing (same pacing as test_initramfs) ---- */

static u32 pt_seq;
static const u8 *pt_data;
static u32 pt_len;
static u32 pt_pos;
static u32 pt_chunk_size = 500;
static u8 pt_body[16 * 1024];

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
  pt_seq = 5001;
  inject(pt_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (pt_pos < pt_len) {
  u32 n = pt_len - pt_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > pt_chunk_size)
   n = pt_chunk_size;
  if (pt_pos + n >= pt_len)
   f |= TCP_FLAG_FIN;
  inject(pt_seq, ack, f, pt_data + pt_pos, (u16)n);
  pt_seq += n;
  if (f & TCP_FLAG_FIN)
   pt_seq++;
  pt_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(pt_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(pt_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int pt_exchange(const char *label)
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

static void pt_set_wire(const char *head, const u8 *tail, u32 tail_len)
{
 static u8 wire[64 * 1024];
 u32 hn = (u32)strlen(head);

 memcpy(wire, head, hn);
 memcpy(wire + hn, tail, tail_len);
 pt_data = wire;
 pt_len = hn + tail_len;
 pt_pos = 0;
}

static int pt_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

static u32 pt_build_form(void)
{
 u32 n = 0;

 n += (u32)sprintf((char *)pt_body + n,
                  "--7f3b9e2a\r\n"
                  "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
                  "\r\nfalse\r\n"
                  "--7f3b9e2a--\r\n");
 return n;
}

static int pt_post_form(const char *label, const char *uri)
{
 char head[512];
 u32 mlen = pt_build_form();

 sprintf(head,
         "POST %s HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", uri, mlen);
 pt_set_wire(head, pt_body, mlen);
 return pt_exchange(label);
}

static int pt_upload(const char *label, const char *field,
                     const u8 *file, u32 file_len)
{
 char head[512];
 static u8 wire[192 * 1024 + 1024];
 u32 n = 0, i, hn;

 n += (u32)sprintf((char *)wire,
                  "--7f3b9e2a\r\n"
                  "Content-Disposition: form-data; name=\"%s\"; "
                  "filename=\"%s\"\r\n"
                  "Content-Type: application/octet-stream\r\n\r\n",
                  field, field);
 for (i = 0; i < file_len; i++)
  wire[n++] = file[i];
 n += (u32)sprintf((char *)wire + n, "\r\n--7f3b9e2a--\r\n");
 sprintf(head,
         "POST /upload HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", n);
 hn = (u32)strlen(head);
 memmove(wire + hn, wire, n);
 memcpy(wire, head, hn);
 pt_data = wire;
 pt_len = hn + n;
 pt_pos = 0;
 return pt_exchange(label);
}

int main(void)
{
 static u8 image[192 * 1024];
 u32 total;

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
 memset(mmc_lba0, 0x5A, sizeof(mmc_lba0));

 /* pt-1: MBR partition-table upload -- /upload classifies it ptable. */
 total = pt_build_mbr(image);
 mmc_write_count = 0;
 if (pt_upload("pt-upload-mbr", "ptable", image, total)) return 1;
 PTC(pt_contains("\"status\":\"success\""));
 PTC(pt_contains("\"type\":\"ptable\""));
 PTC(mmc_write_count == 0); /* no write during upload */

 /* pt-2: /result validates + writes to eMMC LBA 0 + arms reboot. */
 if (pt_post_form("pt-result-mbr", "/result")) return 1;
 PTC(pt_contains("\"status\":\"success\""));
 PTC(pt_contains("\"type\":\"ptable\""));
 PTC(pt_contains("\"reboot\":true"));
 PTC(mmc_write_count == 1);
 PTC(memcmp(mmc_lba0, image, 512) == 0);
 PTC(do_reset_stub_count >= 1); /* reboot fired after drain */

 /* pt-3: an invalid partition table is refused by /result. */
 {
  unsigned resets_before = do_reset_stub_count;
  unsigned writes_before = mmc_write_count;

  memset(image, 0, 512); /* no signature, no entries */
  if (pt_upload("pt-upload-bad", "ptable", image, 512)) return 1;
  PTC(pt_contains("\"status\":\"success\""));
  if (pt_post_form("pt-result-bad", "/result")) return 1;
  PTC(pt_contains("\"status\":\"fail\""));
  PTC(pt_contains("not a valid partition table"));
  PTC(mmc_write_count == writes_before); /* nothing written */
  PTC(do_reset_stub_count == resets_before); /* no reboot */
 }

 /* pt-4: DTB upload -- /upload classifies it cdt. */
 total = pt_build_fdt(image);
 if (pt_upload("pt-upload-fdt", "cdt", image, total)) return 1;
 PTC(pt_contains("\"status\":\"success\""));
 PTC(pt_contains("\"type\":\"cdt\""));

 /* pt-5: /result validates + writes to SPI-flash DTB window + reboot. */
 {
  unsigned resets_before = do_reset_stub_count;

  if (pt_post_form("pt-result-fdt", "/result")) return 1;
  PTC(pt_contains("\"status\":\"success\""));
  PTC(pt_contains("\"type\":\"cdt\""));
  PTC(pt_contains("\"reboot\":true"));
  /* DTB window at 0x400000 holds the written blob */
  PTC(memcmp(flash_image + 0x400000, image, total) == 0);
  /* the 64 KiB window was erased first (tail is 0xFF) */
  PTC(flash_image[0x400000 + total] == 0xFF);
  PTC(do_reset_stub_count >= resets_before + 1);
 }

 /* pt-6: an invalid DTB is refused by /result. */
 {
  unsigned resets_before = do_reset_stub_count;

  memset(image, 0, 128); /* no FDT magic */
  if (pt_upload("pt-upload-bad-fdt", "cdt", image, 128)) return 1;
  PTC(pt_contains("\"status\":\"success\""));
  if (pt_post_form("pt-result-bad-fdt", "/result")) return 1;
  PTC(pt_contains("\"status\":\"fail\""));
  PTC(pt_contains("not a device tree"));
  PTC(do_reset_stub_count == resets_before);
 }

 fprintf(stderr, "ptable/cdt checks: %u, failures: %u\n", pt_checks,
         pt_failures);
 return pt_failures ? 1 : 0;
}
