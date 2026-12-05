/*
 * K8 eMMC install writer: the armed-plan / chunked apply walk over a fake
 * block device.  Drives upload (field "firmware"), the frozen POST /result
 * dry-run (which arms the writer silently), GET /mmc/plan discovery, the
 * literal confirm gate, 128 KiB chunk writes with readback verification,
 * the final whole-region CRC, and the disarm rules.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx emmc_fixture_eth_rx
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

static unsigned mc_checks, mc_failures;
#define MCC(x) do { mc_checks++; if (!(x)) { mc_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
  response_capture_len < 520 ? (int)response_capture_len : 520, \
  (const char *)response_capture); } } while (0)

/* Host RAM sink standing in for the device load area (v26: the
 * multipart upload carries the 1280 KiB image). */
static u8 emmc_sink[2 * 1024 * 1024];
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(emmc_sink)) return -1;
 *base = emmc_sink;
 return 0;
}

/* K7.5(B): /sysinfo storage snapshot fixture (the writer re-reads the
 * RAM image directly; nothing here consumes the snapshot). */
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

/* v31: label fixture -- superblock / swap-header sectors for the factory
 * table; every other sector reads as zero. */
static u8 lb_sb[8][512], lb_swap[512];
static u64 lb_sb_lba[8];
static u64 lb_swap_lba;
static int lb_read(void *ctx, uint64_t lba, uint8_t sector[512])
{
 u32 i;
 (void)ctx;
 memset(sector, 0, 512);
 for (i = 0; i < 8; i++)
  if (lb_sb_lba[i] && lba == lb_sb_lba[i]) memcpy(sector, lb_sb[i], 512);
 if (lb_swap_lba && lba == lb_swap_lba) memcpy(sector, lb_swap, 512);
 return 0;
}
static void lb_ext(u32 slot, u64 start, const char *label)
{
 lb_sb_lba[slot] = start + 2;
 memset(lb_sb[slot], 0, 512);
 lb_sb[slot][0x38] = 0x53; lb_sb[slot][0x39] = 0xef;
 memcpy(lb_sb[slot] + 0x78, label, strlen(label) > 16 ? 16 : strlen(label));
}

/* Fake eMMC: 32 MiB ramdisk behind block_write/block_read.  Seeded with
 * 0x5A so unwritten regions are detectable. */
/* K8 v26: the window extends one full erase group below part3 so the
 * snap-erase of the group prefix (448 sectors of part2's tail on the
 * real card) is observable and the save/restore is testable. */
#define EMMC_ERASE_GROUP 1024ull
#define EMMC_PART3_BASE 8004032ull
#define EMMC_WINDOW_BASE (EMMC_PART3_BASE - EMMC_ERASE_GROUP)
#define EMMC_WINDOW_SECTORS 95040u
#define EMMC_PART3_OFF ((size_t)(EMMC_PART3_BASE - EMMC_WINDOW_BASE) * 512)
static u8 ramdisk[EMMC_WINDOW_SECTORS * 512];
/* v34: nothing below part3 (part2's tail) may ever be written. */
static unsigned fk_writes_below_p3;
static u64 fk_erase_start, fk_erase_count;
static unsigned long fk_block_write(int dev, unsigned long start,
				    lbaint_t blkcnt, const void *buffer)
{
 (void)dev;
 if (start < EMMC_PART3_BASE)
  fk_writes_below_p3++;
 if (start < EMMC_WINDOW_BASE ||
     start + blkcnt > EMMC_WINDOW_BASE + EMMC_WINDOW_SECTORS)
  return 0;
 memcpy(ramdisk + (size_t)(start - EMMC_WINDOW_BASE) * 512, buffer,
        (size_t)blkcnt * 512);
 return blkcnt;
}
static unsigned long fk_block_read(int dev, unsigned long start,
				   lbaint_t blkcnt, void *buffer)
{
 (void)dev;
 if (start < EMMC_WINDOW_BASE ||
     start + blkcnt > EMMC_WINDOW_BASE + EMMC_WINDOW_SECTORS)
  return 0;
 memcpy(buffer, ramdisk + (size_t)(start - EMMC_WINDOW_BASE) * 512,
        (size_t)blkcnt * 512);
 return blkcnt;
}
/* K8 v25/v26: the writer bulk-erases the planned span once per armed
 * plan before the first chunk; count calls so the suite can assert the
 * once-per-plan invariant.  Like the real mmc_berase, the fixture
 * SNAPS the range to whole erase groups (device evidence: "The erase
 * range would be changed to 0x7a2000~0x7b93ff"), so the group prefix
 * below the span really is wiped here. */
static unsigned fk_erase_calls;
static unsigned long fk_block_erase(int dev, unsigned long start,
				    lbaint_t blkcnt)
{
 u64 s, e;
 (void)dev;
 fk_erase_start = start;
 fk_erase_count = blkcnt;
 s = start & ~(EMMC_ERASE_GROUP - 1);
 e = ((start + (u64)blkcnt + EMMC_ERASE_GROUP - 1) &
      ~(EMMC_ERASE_GROUP - 1));
 if (s < EMMC_WINDOW_BASE ||
     e > EMMC_WINDOW_BASE + EMMC_WINDOW_SECTORS)
  return 0;
 memset(ramdisk + (size_t)(s - EMMC_WINDOW_BASE) * 512, 0xff,
        (size_t)(e - s) * 512);
 fk_erase_calls++;
 return (unsigned long)blkcnt;
}
static struct block_dev_desc fake_desc = {
 .dev = 0,
 .type = 0,
 .blksz = 512,
 /* v34: the real capacity (reads outside the window still fail in
  * fk_block_read); the system scan bounds reads by it. */
 .lba = 57802752ULL,
 .block_read = fk_block_read,
 .block_write = fk_block_write,
 .block_erase = fk_block_erase,
};
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return &fake_desc;
}

/* K8: the eMMC apply path never touches SPI flash. */
struct spi_flash;
struct spi_flash *pa220_host_flash_probe(void)
{
 return NULL;
}

/* Valid minimal MIPS big-endian ELF64 with exact BE64 sizes. */
static void emmc_build_elf64(u8 *out, u32 total)
{
 static const u8 ident[16] = {0x7f, 'E', 'L', 'F', 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
 u32 i;

 memset(out, 0x5a, total);
 memcpy(out, ident, 16);
 memset(out + 24, 0, 40);
 out[16] = 0; out[17] = 2;                 /* e_type = EXEC */
 out[18] = 0; out[19] = 8;                 /* e_machine = EM_MIPS */
 out[20] = 0; out[21] = 0; out[22] = 0; out[23] = 1;
 out[32+7] = 64;                           /* e_phoff = 64 (BE64) */
 out[52] = 0; out[53] = 64;                /* e_ehsize = 64 */
 out[54] = 0; out[55] = 56;                /* e_phentsize = 56 */
 out[56] = 0; out[57] = 1;                 /* e_phnum = 1 */
 out[58] = 0; out[59] = 64;                /* e_shentsize = 64 */
 out[64] = 0; out[65] = 0; out[66] = 0; out[67] = 1;      /* PT_LOAD */
 out[68] = 0; out[69] = 0; out[70] = 0; out[71] = 5;      /* R+X */
 out[72+7] = (u8)((64 + 56) & 0xff);       /* p_offset = 120 (BE64 low) */
 memset(out + 72, 0, 40);
 for (i = 0; i < 8; i++) {                 /* p_filesz / p_memsz, BE64 */
  out[96 + i]  = (u8)(((u64)(total - 120) >> ((7 - i) * 8)) & 0xff);
  out[104 + i] = (u8)(((u64)(total - 120) >> ((7 - i) * 8)) & 0xff);
 }
 for (i = 120; i < total; i++)
  out[i] = 0x30 + (u8)(i % 10);
}

/* Exchange script state (same pacing scheme as test_upload). */
static u32 mc_seq;
static const u8 *mc_data;
static u32 mc_len;
static u32 mc_pos;
static u32 mc_chunk_size = 500;
static u8 mc_body[8192];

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
  mc_seq = 5001;
  inject(mc_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (mc_pos < mc_len) {
  u32 n = mc_len - mc_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > mc_chunk_size)
   n = mc_chunk_size;
  if (mc_pos + n >= mc_len)
   f |= TCP_FLAG_FIN;
  inject(mc_seq, ack, f, mc_data + mc_pos, (u16)n);
  mc_seq += n;
  if (f & TCP_FLAG_FIN)
   mc_seq++;
  mc_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(mc_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(mc_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int mc_exchange(const char *label)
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

static void mc_set_wire(const char *head, const u8 *tail, u32 tail_len)
{
 static u8 wire[1024 * 1024 + 1024];
 u32 hn = (u32)strlen(head);

 memcpy(wire, head, hn);
 memcpy(wire + hn, tail, tail_len);
 mc_data = wire;
 mc_len = hn + tail_len;
 mc_pos = 0;
}

static int mc_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

/* K8 v24 regression: the v22/v23 armed /mmc/plan body shipped with the
 * root closing "}" missing (builder format ended "}}").  The device
 * served a self-consistent Content-Length, so every layer "worked" --
 * but fetch().json() on the page threw at EOF and the pollPlan catch
 * swallowed it: the armed branch never ran, no panel, no apply, no
 * error.  A substring suite cannot see that; only structural balance
 * can.  Walk the JSON body (string-aware) and require depth 0. */
static int mc_json_balanced(void)
{
 const u8 *p = response_capture;
 u32 n = response_capture_len;
 u32 i;
 long depth = 0;
 int in_str = 0, esc = 0, seen = 0, body = -1;

 for (i = 0; i + 3 < n; i++) {
  if (p[i] == '\r' && p[i + 1] == '\n' &&
      p[i + 2] == '\r' && p[i + 3] == '\n') {
   body = (int)(i + 4);
   break;
  }
 }
 if (body < 0)
  return 0;
 for (i = (u32)body; i < n; i++) {
  int c = p[i];
  if (in_str) {
   if (esc) { esc = 0; continue; }
   if (c == '\\') { esc = 1; continue; }
   if (c == '"') in_str = 0;
   continue;
  }
  if (c == '"') { in_str = 1; continue; }
  if (c == '{') { depth++; seen = 1; }
  else if (c == '}') { depth--; if (depth < 0) return 0; }
 }
 return seen && depth == 0 && !in_str;
}

static u32 mc_build_form(const char *confirm, const char *offset)
{
 u32 n = 0;

 if (confirm)
  n += (u32)sprintf((char *)mc_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"confirm\"\r\n"
                    "\r\n%s\r\n", confirm);
 if (offset)
  n += (u32)sprintf((char *)mc_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"offset\"\r\n"
                    "\r\n%s\r\n", offset);
 n += (u32)sprintf((char *)mc_body + n, "--7f3b9e2a--\r\n");
 return n;
}

static int mc_post_form(const char *label, const char *uri,
                        const char *confirm, const char *offset)
{
 char head[512];
 u32 mlen = mc_build_form(confirm, offset);

 sprintf(head,
         "POST %s HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", uri, mlen);
 mc_set_wire(head, mc_body, mlen);
 return mc_exchange(label);
}

static int mc_upload(const char *label, const u8 *file, u32 file_len)
{
 char head[512];
 /* v26: the multipart body carries the 1280 KiB image. */
 static u8 wire[1280 * 1024 + 4096];
 u32 n = 0, i, hn;

 n += (u32)sprintf((char *)wire,
                   "--7f3b9e2a\r\n"
                   "Content-Disposition: form-data; name=\"firmware\"; "
                   "filename=\"firmware.bin\"\r\n"
                   "Content-Type: application/octet-stream\r\n\r\n");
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
 mc_data = wire;
 mc_len = hn + n;
 mc_pos = 0;
 return mc_exchange(label);
}

/* v34: POST a small multipart form of name/value pairs (NULL-ended). */
static int mc_post_pairs(const char *label, const char *uri,
                         const char *const *kv)
{
 char head[512];
 u32 n = 0;

 for (; kv[0]; kv += 2)
  n += (u32)sprintf((char *)mc_body + n,
                    "--7f3b9e2a\r\n"
                    "Content-Disposition: form-data; name=\"%s\"\r\n"
                    "\r\n%s\r\n", kv[0], kv[1]);
 n += (u32)sprintf((char *)mc_body + n, "--7f3b9e2a--\r\n");
 sprintf(head,
         "POST %s HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", uri, n);
 mc_set_wire(head, mc_body, n);
 return mc_exchange(label);
}

/* v34: fake ext filesystem behind pa220_web_ext_read.  Partition 3 holds
 * /boot/vmlinux.oct3-mp: an ELF head with the OpenWrt built-in command
 * line at the real kernel's offset (0x141b), built for p2. */
extern int (*pa220_host_ext_read)(u32 part, const char *path, u8 *buf,
                                  u32 cap);
extern int pa220_host_boot_load(u32 part, const char *file, u8 *buf, u32 cap);
static u8 fx_kernel[8192];
static u8 fx_has_bak;
static u8 fx_mount_fail;   /* v34 fix: device "Failed to mount ext2" */
static u32 fx_ext_calls;
static int fx_ext_read(u32 part, const char *path, u8 *buf, u32 cap)
{
 u32 n = sizeof(fx_kernel);

 fx_ext_calls++;
 if (part != 3)
  return -1;
 if (fx_mount_fail)
  return -2;
 if (strcmp(path, "/boot/vmlinux.oct3-mp") &&
     (!fx_has_bak || strcmp(path, "/boot/vmlinux.oct3-mp.bak")))
  return -1;
 if (!cap)
  return (int)n;
 if (n > cap)
  n = cap;
 memcpy(buf, fx_kernel, n);
 return (int)n;
}
static void fx_build_kernel(int twice)
{
 static const char cl[] = "CMDLINE:-root=/dev/mmcblk0p2 rootfstype=ext4 "
                          "rootwait console=ttyS0,115200";

 emmc_build_elf64(fx_kernel, sizeof(fx_kernel));
 memset(fx_kernel + 0x1400, 0, 0x400);
 memcpy(fx_kernel + 0x141b, cl, sizeof(cl));
 if (twice)
  memcpy(fx_kernel + 0x1a00, cl, sizeof(cl));
}
/* ext4 superblock (no 64bit) at part3 + 1024, label "openwrt". */
static void fx_seed_p3_ext4(int on)
{
 u8 *sb = ramdisk + EMMC_PART3_OFF + 1024;

 memset(sb, 0, 512);
 if (!on)
  return;
 sb[0x38] = 0x53; sb[0x39] = 0xef;
 sb[0x5c] = 0x3c;                  /* compat: has_journal, ... */
 sb[0x60] = 0x46; sb[0x61] = 0x02; /* filetype|recover|extents|flex_bg */
 memcpy(sb + 0x78, "openwrt", 7);
}

/* Copy the confirm token out of the last response. */
static int mc_take_token(char *out, u32 cap)
{
 const char *p = (const char *)response_capture;
 u16 i;

 for (i = 0; (u32)(i + 12) < response_capture_len; i++)
  if (!memcmp(p + i, "\"confirm\":\"", 11)) {
   u32 n = 0;

   i += 11;
   while (i < response_capture_len && p[i] != '"' && n + 1 < cap)
    out[n++] = p[i++];
   out[n] = '\0';
   return 1;
  }
 return 0;
}

int main(void)
{
 static u8 image[1280 * 1024];
 char token[24];
 char head[512];
 u32 total;
 u64 off;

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
 memset(ramdisk, 0x5A, sizeof(ramdisk));

 /* mc-1: method gates on the new endpoints. */
 mc_set_wire("GET /mmc/apply HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (mc_exchange("mc-get-apply-405")) return 1;
 MCC(mc_contains("HTTP/1.1 405 Method Not Allowed"));
 MCC(mc_contains("Allow: POST"));
 mc_set_wire("POST /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (mc_exchange("mc-post-plan-405")) return 1;
 MCC(mc_contains("HTTP/1.1 405 Method Not Allowed"));
 MCC(mc_contains("Allow: GET"));

 /* mc-2: fresh boot — nothing armed. */
 mc_set_wire("GET /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (mc_exchange("mc-plan-not-armed")) return 1;
 MCC(mc_contains("\"status\":\"fail\""));
 MCC(mc_contains("not_armed"));
 MCC(mc_json_balanced());
 if (mc_post_form("mc-apply-not-armed", "/mmc/apply", "APPLY-x", "0x0"))
  return 1;
 MCC(mc_contains("not_armed"));

 /* mc-3: 320 KiB ELF upload (field "firmware") + frozen /result plan. */
 total = sizeof(image);
 emmc_build_elf64(image, total);
 if (mc_upload("mc-upload", image, total)) return 1;
 MCC(mc_contains("\"status\":\"success\""));
 MCC(mc_contains("\"size\":1310720"));
 {
  sprintf((char *)mc_body,
          "--7f3b9e2a\r\n"
          "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
          "\r\nfalse\r\n"
          "--7f3b9e2a\r\n"
          "Content-Disposition: form-data; name=\"mode\"\r\n"
          "\r\nexisting\r\n"
          "--7f3b9e2a\r\n"
          "--7f3b9e2a--\r\n");
  sprintf(head,
          "POST /result HTTP/1.1\r\nHost: h\r\n"
          "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
          "Content-Length: %u\r\n\r\n",
          (u32)strlen((char *)mc_body));
  mc_set_wire(head, mc_body, (u32)strlen((char *)mc_body));
 }
 if (mc_exchange("mc-result")) return 1;
 /* Frozen /result contract unchanged (same assertions as test_upload). */
 MCC(mc_contains("\"status\":\"success\""));
 MCC(mc_contains("\"type\":\"ELF64\""));
 MCC(mc_contains("\"mode\":\"existing\""));
 MCC(mc_contains("\"target_partition\":3"));
 MCC(mc_contains("\"target_start_lba\":8004032"));
 MCC(mc_contains("\"repartition\":null"));
 /* ...and the writer armed silently (discoverable via /mmc/plan). */
 mc_set_wire("GET /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
 if (mc_exchange("mc-plan-armed")) return 1;
 MCC(mc_json_balanced());
 MCC(mc_contains("\"mode\":\"mmc\""));
 MCC(mc_contains("\"target_flash\":\"mmc\""));
 MCC(mc_contains("\"target_partition\":3"));
 MCC(mc_contains("\"start_lba\":8004032"));
 MCC(mc_contains("\"payload_offset\":0"));
 MCC(mc_contains("\"payload_size\":1310720"));
 MCC(mc_contains("\"chunk_bytes\":524288"));
 MCC(mc_take_token(token, sizeof(token)));
 MCC(strlen(token) == 14);

 /* mc-4: wrong token refuses to write. */
 if (mc_post_form("mc-wrong-token", "/mmc/apply", "APPLY-deadbeef", "0x0"))
  return 1;
 MCC(mc_contains("\"status\":\"fail\""));
 MCC(mc_contains("confirm_mismatch"));
 MCC(ramdisk[0] == 0x5A);

 /* mc-5: bad offsets refuse to write. */
 if (mc_post_form("mc-bad-offset", "/mmc/apply", token, "0x201"))
  return 1;
 MCC(mc_contains("bad_offset"));
 if (mc_post_form("mc-oob-offset", "/mmc/apply", token, "0x140000"))
  return 1; /* 1310720 == payload_size: just past the end */
 MCC(mc_contains("bad_offset"));

 /* mc-6 (v26): the chunk walk — 1280 KiB = 512 + 512 + 256 KiB. */
 if (mc_post_form("mc-chunk0", "/mmc/apply", token, "0x0")) return 1;
 MCC(mc_contains("\"status\":\"success\""));
 MCC(mc_contains("\"mode\":\"mmc_apply\""));
 MCC(mc_contains("\"written\":524288"));
 MCC(mc_contains("\"next_offset\":524288"));
 MCC(mc_contains("\"done\":0"));
 MCC(memcmp(ramdisk + EMMC_PART3_OFF, image, 524288) == 0);
 /* K8 v25/v26: the planned span is bulk-erased exactly once, on the
  * first chunk of an armed plan (device evidence: programming over
  * live NAND cost ~2.6 s per 128 KiB chunk; 48 MiB took ~17 minutes). */
 MCC(fk_erase_calls == 1);
 if (mc_post_form("mc-chunk1", "/mmc/apply", token, "0x80000")) return 1;
 MCC(mc_contains("\"written\":524288"));
 MCC(mc_contains("\"next_offset\":1048576"));
 MCC(mc_contains("\"done\":0"));
 MCC(fk_erase_calls == 1); /* later chunks of the same plan skip it */
 if (mc_post_form("mc-chunk1", "/mmc/apply", token, "0x80000")) return 1;
 MCC(mc_contains("\"written\":524288"));
 MCC(fk_erase_calls == 1);
 if (mc_post_form("mc-chunk2", "/mmc/apply", token, "0x100000")) return 1;
 MCC(mc_contains("\"status\":\"success\""));
 MCC(mc_contains("\"written\":262144"));
 MCC(mc_contains("\"done\":1"));
 MCC(mc_contains("\"verified\":1"));
 MCC(memcmp(ramdisk + EMMC_PART3_OFF, image, total) == 0);
 /* v34: the erase covers only whole groups INSIDE the payload: start
  * 8004032 rounds up to 8004608, end 8006592 rounds down to 8005632.
  * The card therefore never snaps into part2's tail (v26-v33 erased
  * those 448 sectors and wrote them back from RAM); nothing below
  * part3 is erased or written. */
 MCC(fk_erase_start == 8004608ULL);
 MCC(fk_erase_count == 1024ULL);
 MCC(fk_writes_below_p3 == 0);
 MCC(ramdisk[0] == 0x5A);
 MCC(ramdisk[229375] == 0x5A);
 {
  size_t i;

  for (i = 0; i < (size_t)229376; i++)
   if (ramdisk[i] == 0xff) break;
  MCC(i == (size_t)229376);
 }
 /* P3-3: the erase now ENDS on the last group boundary inside the
  * payload, so the group tail beyond the payload end (window bytes
  * [1835008..1867776) -- on a full slot that is the NEXT partition)
  * is never snap-erased: the seed pattern survives untouched. */
 MCC(ramdisk[1835008] == 0x5A);
 MCC(ramdisk[1867775] == 0x5A);
 MCC(ramdisk[1867776] == 0x5A);
 /* No set_bootcmd in this /result: bootcmd untouched. */
 MCC(mc_contains("\"bootcmd_state\":\"none\""));
 MCC(pa220_host_getenv("bootcmd") == NULL);

 /* mc-7 (v25): completion disarms.  A further apply carrying the
  * completed plan's own token is answered idempotently with the
  * stored done payload (the v24 device walk lost the final response
  * once; the automatic retry must not surface a bogus failure). */
 if (mc_post_form("mc-after-done", "/mmc/apply", token, "0x0")) return 1;
 MCC(mc_contains("\"status\":\"success\""));
 MCC(mc_contains("\"done\":1"));
 MCC(mc_contains("\"verified\":1"));
 MCC(mc_contains("\"written\":0"));
 MCC(mc_json_balanced());
 /* A different (wrong) token still gets the honest refusal. */
 if (mc_post_form("mc-after-done-wrong", "/mmc/apply",
                  "APPLY-deadbeef", "0x0")) return 1;
 MCC(mc_contains("\"status\":\"fail\""));
 MCC(mc_contains("not_armed"));

 /* mc-8: a fresh upload invalidates any armed plan. */
 {
  static u8 small[96 * 1024];

  emmc_build_elf64(small, sizeof(small));
  if (mc_upload("mc-upload-2", small, sizeof(small))) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  {
   sprintf((char *)mc_body,
           "--7f3b9e2a\r\n"
           "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
           "\r\nfalse\r\n"
           "--7f3b9e2a\r\n"
           "Content-Disposition: form-data; name=\"mode\"\r\n"
           "\r\nexisting\r\n"
           "--7f3b9e2a\r\n"
           "Content-Disposition: form-data; name=\"set_bootcmd\"\r\n"
           "\r\ntrue\r\n"
           "--7f3b9e2a--\r\n");
   sprintf(head,
           "POST /result HTTP/1.1\r\nHost: h\r\n"
           "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
           "Content-Length: %u\r\n\r\n",
           (u32)strlen((char *)mc_body));
   mc_set_wire(head, mc_body, (u32)strlen((char *)mc_body));
  }
  if (mc_exchange("mc-result-2")) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  /* The token lives in the armed-plan endpoint, not the frozen JSON. */
  mc_set_wire("GET /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("mc-plan-2")) return 1;
  MCC(mc_json_balanced());
  MCC(mc_contains("\"mode\":\"mmc\""));
  MCC(mc_take_token(token, sizeof(token)));
  /* Single-chunk payload finishes in one call; the fresh plan
   * bulk-erases exactly once more before programming it. */
  if (mc_post_form("mc-single", "/mmc/apply", token, "0x0")) return 1;
  MCC(mc_contains("\"done\":1"));
  MCC(mc_contains("\"verified\":1"));
  MCC(memcmp(ramdisk + EMMC_PART3_OFF, small, sizeof(small)) == 0);
  /* P3-3: 192 sectors from LBA 8004032 hold no whole erase group:
   * no erase at all (programming covers it). */
  MCC(fk_erase_calls == 1);
  /* P3-3 / v33: set_bootcmd=true + ELF64 -> the installed disk system
   * (p1 /vmlinux.oct3-mp, as CONFIG_BOOTCOMMAND) first, then the ELF
   * just written to the slot. */
  MCC(mc_contains("\"bootcmd_state\":\"saved\""));
  MCC(pa220_host_getenv("bootcmd") != NULL &&
      !strcmp(pa220_host_getenv("bootcmd"),
              "ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp || "
              "ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp.bak; "
              "bootoctlinux 0x21000000 numcores=4 endbootargs; "
              "mmc read 0x21000000 0x7a21c0 0xc0 && bootoctlinux "
              "0x21000000 numcores=4 endbootargs mem=0"));
  MCC(mc_contains("/vmlinux.oct3-mp.bak; bootoctlinux"));
 }
 /* mc-9 (v22, uBootKit one-click): /result with auto_reboot=true arms
  * the reset at verify time -- the apply response drains and the
  * service close path fires do_reset (stub counted). */
 {
  int resets_before = do_reset_stub_count;

  sprintf((char *)mc_body,
          "--7f3b9e2a\r\n"
          "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
          "\r\ntrue\r\n"
          "--7f3b9e2a\r\n"
          "Content-Disposition: form-data; name=\"mode\"\r\n"
          "\r\nexisting\r\n"
          "--7f3b9e2a\r\n"
          "--7f3b9e2a--\r\n");
  sprintf(head,
          "POST /result HTTP/1.1\r\nHost: h\r\n"
          "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
          "Content-Length: %u\r\n\r\n",
          (u32)strlen((char *)mc_body));
  mc_set_wire(head, mc_body, (u32)strlen((char *)mc_body));
  if (mc_exchange("mc-result-reboot")) return 1;
  if (mc_post_form("mc-apply-reboot", "/mmc/apply", token, "0x0"))
   return 1;
  MCC(mc_contains("\"done\":1"));
  MCC(do_reset_stub_count == resets_before + 1);
 }
 /* mc-10 (v33): apply no longer re-parses / re-CRCs the payload per
  * chunk, so starting any upload must disarm the plan.  An OpenWrt
  * sysupgrade tar is then refused at /result with a clear message. */
 {
  static u8 tarball[4096];

  sprintf((char *)mc_body,
          "--7f3b9e2a\r\n"
          "Content-Disposition: form-data; name=\"mode\"\r\n"
          "\r\nexisting\r\n"
          "--7f3b9e2a--\r\n");
  sprintf(head,
          "POST /result HTTP/1.1\r\nHost: h\r\n"
          "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
          "Content-Length: %u\r\n\r\n",
          (u32)strlen((char *)mc_body));
  mc_set_wire(head, mc_body, (u32)strlen((char *)mc_body));
  if (mc_exchange("mc-result-rearm")) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  mc_set_wire("GET /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("mc-plan-rearm")) return 1;
  MCC(mc_take_token(token, sizeof(token)));

  memset(tarball, 0, sizeof(tarball));
  memcpy(tarball, "sysupgrade-pan_pa-220/", 22);
  memcpy(tarball + 257, "ustar", 5);
  if (mc_upload("mc-upload-tar", tarball, sizeof(tarball))) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  if (mc_post_form("mc-apply-stale", "/mmc/apply", token, "0x0"))
   return 1;
  MCC(mc_contains("\"status\":\"fail\""));
  MCC(mc_contains("not_armed"));
  sprintf((char *)mc_body,
          "--7f3b9e2a\r\n"
          "Content-Disposition: form-data; name=\"mode\"\r\n"
          "\r\nexisting\r\n"
          "--7f3b9e2a--\r\n");
  mc_set_wire(head, mc_body, (u32)strlen((char *)mc_body));
  if (mc_exchange("mc-result-tar")) return 1;
  MCC(mc_contains("\"status\":\"fail\""));
  MCC(mc_contains("sysupgrade .tar"));
  MCC(mc_contains("pa220-install"));
  MCC(mc_json_balanced());
 }
 (void)off;

 /* v31: partition display names from ext/swap labels. */
 {
  static struct pa220_partition_table t;
  static char names[12][PA220_PART_LABEL_MAX];

  pa220_host_storage_scan(&t);
  lb_ext(0, 16, "maint");
  lb_ext(1, 3968, "sysroot0");
  /* p3: raw initramfs, no superblock */
  lb_ext(2, 16004112, "pancfg");
  lb_ext(3, 40004176, "panrepo");
  lb_swap_lba = 48004240 + 7;               /* p7 swap, no label */
  memcpy(lb_swap + 502, "SWAPSPACE2", 10);
  lb_ext(4, 48008208, "panlogs");
  pa220_partition_names(lb_read, NULL, &t, names, 12);
  MCC(!strcmp(names[0], "maint"));
  MCC(!strcmp(names[1], "sysroot0"));
  MCC(!strcmp(names[2], "part3"));
  MCC(!strcmp(names[3], "pancfg"));
  MCC(!strcmp(names[4], "panrepo"));
  MCC(!strcmp(names[5], "part7"));
  MCC(!strcmp(names[6], "panlogs"));
  /* labelled swap */
  lb_sb_lba[5] = 48004240 + 2;
  memset(lb_sb[5], 0, 512);
  memcpy(lb_sb[5] + 0x1c, "swap0", 5);
  pa220_partition_names(lb_read, NULL, &t, names, 12);
  MCC(!strcmp(names[5], "swap0"));
  /* unsafe characters, 16-char cap, duplicates, partN look-alikes */
  lb_ext(0, 16, "my disk/1\"x");
  lb_ext(2, 16004112, "abcdefghijklmnopqrst");
  lb_ext(3, 40004176, "panlogs");
  lb_ext(1, 3968, "part3");
  pa220_partition_names(lb_read, NULL, &t, names, 12);
  MCC(!strcmp(names[0], "my_disk_1_x"));
  MCC(!strcmp(names[3], "abcdefghijklmnop"));
  MCC(!strcmp(names[4], "part6"));
  MCC(!strcmp(names[6], "part8"));
  MCC(!strcmp(names[1], "part2"));
 }

 /* v34 (A6/A1/A2/A3/A4): installed-system guard, scan and boot
  * selection. */
 {
  static u8 elf96[96 * 1024];
  static u8 kbuf[16384];
  char tok[24];
  const char *const res_default[] = { "auto_reboot", "false",
                                      "mode", "existing", NULL };
  const char *const res_over[] = { "auto_reboot", "false",
                                   "mode", "existing",
                                   "overwrite_fs", "true", NULL };
  const char *const plan_fix[] = { "target", "3", "fix_root", "1", NULL };
  const char *const plan_plain[] = { "target", "3", "fix_root", "0", NULL };
  const char *const plan_p1[] = { "target", "1", NULL };
  const char *apply_kv[] = { "confirm", NULL, NULL };

  fx_build_kernel(0);
  pa220_host_ext_read = fx_ext_read;
  fx_seed_p3_ext4(1);

  /* A6: the default target (p3) now holds the OpenWrt ext4 root: the
   * raw write is refused until overwrite_fs is ticked. */
  emmc_build_elf64(elf96, sizeof(elf96));
  if (mc_upload("v34-upload", elf96, sizeof(elf96))) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  if (mc_post_pairs("v34-result-guard", "/result", res_default)) return 1;
  MCC(mc_contains("\"status\":\"fail\""));
  MCC(mc_contains("fs_present"));
  MCC(mc_contains("p3 holds an ext4 filesystem (label openwrt)"));
  MCC(mc_json_balanced());
  mc_set_wire("GET /mmc/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-plan-not-armed")) return 1;
  MCC(mc_contains("not_armed"));
  if (mc_post_pairs("v34-result-over", "/result", res_over)) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  MCC(mc_contains("\"target_partition\":3"));

  /* /api/storage carries the fs column. */
  mc_set_wire("GET /api/storage HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-storage")) return 1;
  MCC(mc_contains("\"label\":\"part3\",\"fs\":\"ext4\""));
  MCC(mc_json_balanced());

  /* A1/A3: the scan finds the kernel and its built-in root=. */
  mc_set_wire("GET /api/systems HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-systems")) return 1;
  MCC(mc_json_balanced());
  MCC(mc_contains("\"index\":3,\"label\":\"part3\""));
  MCC(mc_contains("\"fs\":\"ext4\",\"readable\":1,"
                  "\"kernel\":\"/boot/vmlinux.oct3-mp\",\"bak\":0"));
  MCC(mc_contains("\"root\":\"/dev/mmcblk0p2\",\"root_part\":2,"
                  "\"patchable\":1"));
  MCC(mc_contains("\"bootcmd\":\"ext4load mmc 0:3 0x21000000 "
                  "/boot/vmlinux.oct3-mp && bootoctlinux 0x21000000 "
                  "numcores=4 endbootargs\""));
  MCC(mc_contains("\"bootcmd_fix\":\"pa220boot mmc 0:3 "
                  "/boot/vmlinux.oct3-mp\""));
  mc_set_wire("POST /api/systems HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-systems-405")) return 1;
  MCC(mc_contains("HTTP/1.1 405 Method Not Allowed"));

  /* .bak present -> the "a || b; c" chain. */
  fx_has_bak = 1;
  mc_set_wire("GET /api/systems HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-systems-bak")) return 1;
  MCC(mc_contains("\"bak\":1"));
  MCC(mc_contains("\"bootcmd\":\"ext4load mmc 0:3 0x21000000 "
                  "/boot/vmlinux.oct3-mp || ext4load mmc 0:3 0x21000000 "
                  "/boot/vmlinux.oct3-mp.bak; bootoctlinux 0x21000000 "
                  "numcores=4 endbootargs\""));

  /* A2: plan -> token -> apply -> read-back. */
  if (mc_post_pairs("v34-boot-p1", "/boot/plan", plan_p1)) return 1;
  MCC(mc_contains("no_system"));
  apply_kv[1] = "BOOT-00000000";
  if (mc_post_pairs("v34-apply-unplanned", "/boot/apply", apply_kv))
   return 1;
  MCC(mc_contains("not_planned"));
  if (mc_post_pairs("v34-boot-plan", "/boot/plan", plan_fix)) return 1;
  MCC(mc_json_balanced());
  MCC(mc_contains("\"index\":3,\"bootcmd\":\"pa220boot mmc 0:3 "
                  "/boot/vmlinux.oct3-mp\""));
  MCC(mc_take_token(tok, sizeof(tok)));
  MCC(!strncmp(tok, "BOOT-", 5) && strlen(tok) == 13);
  if (mc_post_pairs("v34-apply-wrong", "/boot/apply", apply_kv)) return 1;
  MCC(mc_contains("confirm_mismatch"));
  apply_kv[1] = tok;
  if (mc_post_pairs("v34-apply", "/boot/apply", apply_kv)) return 1;
  MCC(mc_contains("\"verified\":1"));
  MCC(pa220_host_getenv("bootcmd") != NULL &&
      !strcmp(pa220_host_getenv("bootcmd"),
              "pa220boot mmc 0:3 /boot/vmlinux.oct3-mp"));
  if (mc_post_pairs("v34-apply-again", "/boot/apply", apply_kv)) return 1;
  MCC(mc_contains("not_planned"));
  if (mc_post_pairs("v34-boot-plain", "/boot/plan", plan_plain)) return 1;
  MCC(mc_contains("\"bootcmd\":\"ext4load mmc 0:3 "));
  MCC(mc_contains("\"current\":\"pa220boot mmc 0:3 "));
  mc_set_wire("GET /boot/plan HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-boot-405")) return 1;
  MCC(mc_contains("HTTP/1.1 405 Method Not Allowed"));
  fx_has_bak = 0;

  /* A4: pa220boot fixes a single CMDLINE root= in RAM only. */
  MCC(pa220_host_boot_load(3, NULL, kbuf, sizeof(kbuf)) == 8192);
  MCC(!memcmp(kbuf + 0x141b, "CMDLINE:-root=/dev/mmcblk0p3 rootfstype", 39));
  MCC(fx_kernel[0x141b + 27] == '2');           /* the "file" is untouched */
  MCC(pa220_host_boot_load(3, "/boot/vmlinux.oct3-mp", kbuf,
                           sizeof(kbuf)) == 8192);
  MCC(kbuf[0x141b + 27] == '3');
  MCC(pa220_host_boot_load(2, NULL, kbuf, sizeof(kbuf)) == -1);
  MCC(pa220_host_boot_load(3, "/vmlinux.oct3-mp", kbuf, sizeof(kbuf)) == -1);
  fx_build_kernel(1);                            /* ambiguous: no patch */
  MCC(pa220_host_boot_load(3, NULL, kbuf, sizeof(kbuf)) == 8192);
  MCC(kbuf[0x141b + 27] == '2' && kbuf[0x1a00 + 27] == '2');

  /* v34 fix: an ext partition the driver cannot mount is reported
   * unreadable, probed once (not once per kernel path + .bak), and the
   * request still succeeds. */
  fx_mount_fail = 1;
  fx_ext_calls = 0;
  mc_set_wire("GET /api/systems HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-systems-mount-fail")) return 1;
  MCC(mc_contains("\"status\":\"success\""));
  MCC(mc_json_balanced());
  MCC(mc_contains("\"index\":3,\"label\":\"part3\""));
  MCC(mc_contains("\"fs\":\"ext4\",\"readable\":0,\"kernel\":\"\""));
  MCC(fx_ext_calls == 1);
  fx_mount_fail = 0;

  /* A1: with the superblock gone p3 shows the raw 96 KiB ELF the
   * overwrite plan would write (written by the earlier single-chunk
   * apply): mmc read of exactly its 192 sectors. */
  fx_seed_p3_ext4(0);
  mc_set_wire("GET /api/systems HTTP/1.1\r\nHost: h\r\n\r\n", NULL, 0);
  if (mc_exchange("v34-systems-elf")) return 1;
  MCC(mc_contains("\"fs\":\"elf\",\"readable\":0,\"kernel\":\"\""));
  MCC(mc_contains("\"elf_sectors\":192"));
  MCC(mc_contains("\"bootcmd\":\"mmc read 0x21000000 0x7a21c0 0xc0 && "
                  "bootoctlinux 0x21000000 numcores=4 endbootargs mem=0\""));
  MCC(mc_contains("\"bootcmd_fix\":\"\""));
  pa220_host_ext_read = NULL;
 }

 fprintf(stderr, "EMMC HOST: checks=%u failures=%u\n", mc_checks,
         mc_failures);
 if (mc_failures) return 1;
 fprintf(stderr, "EMMC HOST: PASS\n");
 return 0;
}
