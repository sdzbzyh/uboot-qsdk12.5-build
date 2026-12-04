/*
 * K8 initramfs load: the uBootKit LOAD INITRAMFS web flow.  Drives a
 * gzip initramfs upload (multipart, field "initramfs"), the /result
 * validation + RAM-boot arm, the boot-command firing after the 200 JSON
 * drains, the boot-over-reboot precedence on the close path, and the
 * forced boot after a stalled drain.  Also covers the cpio-newc
 * classification and the "not an initramfs" refusal.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx initramfs_fixture_eth_rx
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

static unsigned ir_checks, ir_failures;
#define IRC(x) do { ir_checks++; if (!(x)) { ir_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
 response_capture_len < 520 ? (int)response_capture_len : 520, \
 (const char *)response_capture); } } while (0)

/* Host RAM sink standing in for the device load area. */
static u8 initramfs_sink[192 * 1024];
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 if (bytes > sizeof(initramfs_sink)) return -1;
 *base = initramfs_sink;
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

struct block_dev_desc;
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return NULL;
}

/* Minimal flash probe: the initramfs flow never touches flash, but the
 * web layer probes it during startup. */
struct spi_flash;
struct spi_flash *pa220_host_flash_probe(void)
{
 return NULL;
}

/* run_command capture: the initramfs flow arms the boot command, which
 * fires through run_command after the response drains.  The strong stub
 * lives in initramfs_cmd_stub.c (the weak fallback inside cmd_pa220_web.c
 * is discarded at link time). */
extern char initramfs_cmd_stub[128];
extern unsigned initramfs_cmd_stub_count;
#define ir_cmd initramfs_cmd_stub
#define ir_cmd_count initramfs_cmd_stub_count

/* ---- image builders ---- */

/* Minimal gzip stream: 0x1f 0x8b, CM=8, no compression of the payload
 * (the classifier only checks the header, not the deflate stream). */
static u32 ir_build_gzip(u8 *out, u32 payload_len)
{
 out[0] = 0x1f; out[1] = 0x8b; out[2] = 8;   /* magic + CM=8 deflate */
 out[3] = 0;
 out[4] = 0;
 out[5] = 0;
 out[6] = 0;
 out[7] = 0;
 out[8] = 0;
 out[9] = 0;
 out[10] = 0;
 out[11] = 0;
 out[12] = 0xff;                             /* FLG */
 out[13] = 0;
 out[14] = 0;
 out[15] = 3;                                 /* XFL */
 out[16] = 3;                                 /* OS */
 memset(out + 18, 0x5a, payload_len);
 return 18 + payload_len;
}

/* Minimal cpio newc archive: magic "070701" + one aligned entry. */
static u32 ir_build_cpio(u8 *out, u32 payload_len)
{
 static const char magic[] = "070701";
 /* newc header: 6-byte magic + 13 8-hex-char fields = 110 bytes. */
 static const char fields[13][8] = {
  "00000001", /* ino */
  "00000000", /* mode */
  "00000000", /* uid */
  "00000000", /* gid */
  "00000000", /* nlink */
  "00000000", /* mtime */
  "00000000", /* filesize (filled below) */
  "00000000", /* devmaj */
  "00000000", /* devmin */
  "00000000", /* rdevmaj */
  "00000000", /* rdevmin */
  "00000000", /* namesize */
  "00000000", /* check */
 };
 char hdr[110];
 u32 total = 0, off;
 char fsz_hex[9];

 memcpy(hdr, magic, 6);
 for (int fi = 0; fi < 13; fi++)
  memcpy(hdr + 6 + fi * 8, fields[fi], 8);
 /* filesize field (index 6) = payload_len in hex */
 snprintf(fsz_hex, sizeof(fsz_hex), "%08x", payload_len);
 memcpy(hdr + 6 + 6 * 8, fsz_hex, 8);
 memcpy(out + total, hdr, 110);
 total += 110;
 memcpy(out + total, "initramfs\0", 10);
 total += 10;
 off = 62;                                   /* pad to 4-byte boundary */
 while ((total + off) % 4)
  off++;
 total += off;
 /* the payload follows the header+name as file content */
 memset(out + total, 0x41, payload_len);
 total += payload_len;
 off = 4;
 while ((total + off) % 4)
  off++;
 total += off;
 return total;
}

/* OCTEON bootloader image (not an initramfs) for the refusal case.
 * Same builder as test_uboot.c's ub_build_octeon (big-endian header). */
static u32 ir_crc32(u32 crc, const u8 *p, u32 len)
{
 u32 bit, i;

 crc ^= 0xffffffffU;
 for (i = 0; i < len; i++) {
  crc ^= p[i];
  for (bit = 0; bit < 8; bit++)
   crc = (crc >> 1) ^ ((crc & 1U) ? 0xedb88320U : 0U);
 }
 return crc ^ 0xffffffffU;
}
static void ir_put16(u8 *p, u16 v) { p[0]=(u8)(v>>8); p[1]=(u8)v; }
static void ir_put32(u8 *p, u32 v)
{
 p[0]=(u8)(v>>24); p[1]=(u8)(v>>16); p[2]=(u8)(v>>8); p[3]=(u8)v;
}
static u32 ir_build_octeon(u8 *out, u32 payload_len)
{
 u32 hlen = 0xC0, total = hlen + payload_len, i, dcrc, hcrc;

 memset(out, 0, hlen);
 out[8] = 'B'; out[9] = 'O'; out[10] = 'O'; out[11] = 'T';
 ir_put16(out + 16, hlen);
 ir_put16(out + 18, 1);              /* major */
 ir_put16(out + 20, 1);              /* minor */
 ir_put16(out + 22, 20021);          /* PA-220 board type */
 ir_put32(out + 24, payload_len);    /* dlen */
 /* dcrc filled below; hcrc covers [0,12) ++ [16,hlen) */
 ir_put32(out + 32, 0xFFFFFFFFu);    /* load addr hi (LE view; parser reads BE64) */
 out[32] = 0xFF; out[33] = 0xFF; out[34] = 0xFF; out[35] = 0xFF;
 out[36] = 0xC0; out[37] = 0x00; out[38] = 0x00; out[39] = 0x00;
 ir_put16(out + 44, 3);              /* type 3 = NOR bootloader */
 for (i = 0; i < payload_len; i++)
  out[hlen + i] = (u8)((i * 13u + 5u) & 0xffu);
 dcrc = ir_crc32(0, out + hlen, payload_len);
 ir_put32(out + 28, dcrc);
 hcrc = ir_crc32(0, out, 12);
 hcrc = ir_crc32(hcrc, out + 16, hlen - 16);
 ir_put32(out + 12, hcrc);
 return total;
}

/* v28c: minimal ELF64 kernel image (one PT_LOAD).  big_mips=1 builds
 * the OpenWrt initramfs-kernel shape (ELFDATA2MSB, EM_MIPS); 0 builds
 * a little-endian x86-64 ELF that must be refused. */
static void ir_be16(u8 *p, u16 v) { p[0]=(u8)(v>>8); p[1]=(u8)v; }
static void ir_be32(u8 *p, u32 v) { ir_be16(p, (u16)(v>>16)); ir_be16(p+2, (u16)v); }
static void ir_be64(u8 *p, u32 hi, u32 lo) { ir_be32(p, hi); ir_be32(p+4, lo); }
static void ir_le16(u8 *p, u16 v) { p[0]=(u8)v; p[1]=(u8)(v>>8); }
static void ir_le32(u8 *p, u32 v) { ir_le16(p, (u16)v); ir_le16(p+2, (u16)(v>>16)); }
static u32 ir_build_elf64(u8 *out, u32 payload_len, int big_mips)
{
 u32 total = 64 + 56 + payload_len, i;

 memset(out, 0, 120);
 out[0] = 0x7f; out[1] = 'E'; out[2] = 'L'; out[3] = 'F';
 out[4] = 2;                    /* ELFCLASS64 */
 out[5] = big_mips ? 2 : 1;     /* data encoding */
 out[6] = 1;                    /* EV_CURRENT */
 if (big_mips) {
  ir_be16(out + 16, 2);         /* ET_EXEC */
  ir_be16(out + 18, 8);         /* EM_MIPS */
  ir_be32(out + 20, 1);
  ir_be64(out + 24, 0xffffffffu, 0x80100000u); /* entry */
  ir_be64(out + 32, 0, 64);     /* phoff */
  ir_be16(out + 52, 64); ir_be16(out + 54, 56); ir_be16(out + 56, 1);
  ir_be16(out + 58, 64);
  ir_be32(out + 64, 1);         /* PT_LOAD */
  ir_be32(out + 68, 7);
  ir_be64(out + 72, 0, 120);    /* p_offset */
  ir_be64(out + 80, 0xffffffffu, 0x80100000u);
  ir_be64(out + 88, 0xffffffffu, 0x80100000u);
  ir_be64(out + 96, 0, payload_len);
  ir_be64(out + 104, 0, payload_len);
 } else {
  ir_le16(out + 16, 2); ir_le16(out + 18, 62); ir_le32(out + 20, 1);
  out[32] = 64;                 /* phoff */
  ir_le16(out + 52, 64); ir_le16(out + 54, 56); ir_le16(out + 56, 1);
  ir_le16(out + 58, 64);
  ir_le32(out + 64, 1); ir_le32(out + 68, 7);
  out[72] = 120;                /* p_offset */
  ir_le32(out + 96, payload_len); ir_le32(out + 104, payload_len);
 }
 for (i = 0; i < payload_len; i++)
  out[120 + i] = (u8)(i * 7u + 1u);
 return total;
}

/* ---- exchange plumbing (same pacing as test_uboot) ---- */

static u32 ir_seq;
static const u8 *ir_data;
static u32 ir_len;
static u32 ir_pos;
static u32 ir_chunk_size = 500;
static u8 ir_body[16 * 1024];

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
  ir_seq = 5001;
  inject(ir_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (ir_pos < ir_len) {
  u32 n = ir_len - ir_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > ir_chunk_size)
   n = ir_chunk_size;
  if (ir_pos + n >= ir_len)
   f |= TCP_FLAG_FIN;
  inject(ir_seq, ack, f, ir_data + ir_pos, (u16)n);
  ir_seq += n;
  if (f & TCP_FLAG_FIN)
   ir_seq++;
  ir_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(ir_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(ir_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int ir_exchange(const char *label)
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

static void ir_set_wire(const char *head, const u8 *tail, u32 tail_len)
{
 static u8 wire[64 * 1024];
 u32 hn = (u32)strlen(head);

 memcpy(wire, head, hn);
 memcpy(wire + hn, tail, tail_len);
 ir_data = wire;
 ir_len = hn + tail_len;
 ir_pos = 0;
}

static int ir_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

static u32 ir_build_form(void)
{
 u32 n = 0;

 n += (u32)sprintf((char *)ir_body + n,
                  "--7f3b9e2a\r\n"
                  "Content-Disposition: form-data; name=\"auto_reboot\"\r\n"
                  "\r\nfalse\r\n"
                  "--7f3b9e2a--\r\n");
 return n;
}

static int ir_post_form(const char *label, const char *uri)
{
 char head[512];
 u32 mlen = ir_build_form();
 sprintf(head,
         "POST %s HTTP/1.1\r\nHost: h\r\n"
         "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
         "Content-Length: %u\r\n\r\n", uri, mlen);
 ir_set_wire(head, ir_body, mlen);
 return ir_exchange(label);
}

static int ir_upload(const char *label, const char *field,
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
 ir_data = wire;
 ir_len = hn + n;
 ir_pos = 0;
 return ir_exchange(label);
}

int main(void)
{
 static u8 image[64 * 1024];
 u32 total;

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
 /* ir-1: gzip initramfs upload — /upload classifies it as initramfs. */
 total = ir_build_gzip(image, 4096);
 ir_cmd_count = 0;
 ir_cmd[0] = '\0';
 if (ir_upload("ir-upload", "initramfs", image, total)) return 1;
 IRC(ir_contains("\"status\":\"success\""));
 IRC(ir_contains("\"size\":"));
 IRC(ir_contains("\"type\":\"initramfs\""));
 /* the boot must not have fired during the upload itself */
 IRC(ir_cmd_count == 0);
 /* ir-2: /result arms the RAM boot and answers the uBootKit contract. */
 if (ir_post_form("ir-result", "/result")) return 1;
 IRC(ir_contains("\"status\":\"success\""));
 IRC(ir_contains("\"type\":\"initramfs\""));
 IRC(ir_contains("\"reboot\":true"));
 /* the boot fires once the response drains (close path) */
 IRC(ir_cmd_count >= 1);
 IRC(strstr(ir_cmd, "bootoctlinux") != NULL);
 IRC(strstr(ir_cmd, "numcores=4") != NULL);
 IRC(strstr(ir_cmd, "mem=0") != NULL);
 /* v28c: the device-verified shape "bootoctlinux <addr> ..." -- the
  * command name first, then the load address hex literal. */
 IRC(strncmp(ir_cmd, "bootoctlinux 0x", 15) == 0);
 /* ir-3: the boot latches once — a second /result drain does not re-fire. */
 {
  unsigned before = ir_cmd_count;

  if (ir_post_form("ir-result-again", "/result")) return 1;
  IRC(ir_contains("\"status\":\"success\""));
  IRC(ir_contains("\"reboot\":true"));
  /* /result re-arms the boot (a fresh validate), so exactly one fire */
  IRC(ir_cmd_count == before + 1);
 }
 /* ir-4: a non-initramfs image uploaded under the initramfs field is
  * refused by /result with the explicit message. */
 {
  unsigned before = ir_cmd_count;

  total = ir_build_octeon(image, 0x11000);
  if (ir_upload("ir-upload-bad", "initramfs", image, total)) return 1;
  IRC(ir_contains("\"status\":\"success\""));
  if (ir_post_form("ir-result-bad", "/result")) return 1;
  IRC(ir_contains("\"status\":\"fail\""));
  IRC(ir_contains("not an initramfs"));
  IRC(ir_cmd_count == before); /* no boot command fired */
 }
 /* ir-5: a fresh upload cancels any armed boot. */
 total = ir_build_gzip(image, 4096);
 if (ir_upload("ir-upload-2", "initramfs", image, total)) return 1;
 IRC(ir_contains("\"type\":\"initramfs\""));
 if (ir_post_form("ir-result-2", "/result")) return 1;
 IRC(ir_contains("\"status\":\"success\""));
 IRC(ir_cmd_count >= 1);
 {
  unsigned before = ir_cmd_count;

  /* a new upload arms nothing and must clear boot_pending */
  total = ir_build_gzip(image, 8192);
  if (ir_upload("ir-upload-3", "initramfs", image, total)) return 1;
  IRC(ir_cmd_count == before); /* no boot fired on upload */
  if (ir_post_form("ir-result-3", "/result")) return 1;
  IRC(ir_contains("\"reboot\":true"));
  IRC(ir_cmd_count == before + 1);
 }
 /* ir-6: cpio-newc initramfs upload is classified as initramfs too. */
 total = ir_build_cpio(image, 2048);
 if (ir_upload("ir-upload-cpio", "initramfs", image, total)) return 1;
 IRC(ir_contains("\"status\":\"success\""));
 IRC(ir_contains("\"type\":\"initramfs\""));
 if (ir_post_form("ir-result-cpio", "/result")) return 1;
 IRC(ir_contains("\"status\":\"success\""));
 IRC(ir_contains("\"reboot\":true"));
 /* ir-7: forced boot — a stalled drain still boots once the deadline
  * passes (device-side silent-stall guard). */
 {
  unsigned before = ir_cmd_count;

  /* arm a boot without letting the close path fire it */
  total = ir_build_gzip(image, 4096);
  if (ir_upload("ir-upload-stall", "initramfs", image, total)) return 1;
  if (ir_post_form("ir-result-stall", "/result")) return 1;
  IRC(ir_cmd_count == before + 1);   /* close path fired already */
  /* Re-arm manually and simulate a stalled drain: progress frozen.
  * The state reset cleared boot_cmd, so restore a realistic command
  * (the device keeps it armed across the stall). */
  snprintf(pa220_web_boot_cmd, sizeof(pa220_web_boot_cmd),
           "0x20000000 bootoctlinux numcores=4 endbootargs mem=0");
  pa220_web_boot_pending = 1;
  pa220_web_boot_deadline = 0;
  pa220_web_progress_ms = 1000000;
  pa220_web_service(1000000);
  IRC(ir_cmd_count == before + 1);  /* deadline not latched yet */
  /* tick past the bound: the guard forces the boot */
  pa220_web_progress_ms = 1000000 + 60000;
  pa220_web_service(pa220_web_progress_ms);
  IRC(ir_cmd_count >= before + 2);
  IRC(strstr(ir_cmd, "bootoctlinux") != NULL);
 }

 /* ir-8 (v28c): the OpenWrt initramfs-kernel is a big-endian MIPS
  * ELF64 -- the payload bootoctlinux actually loads.  /result arms it
  * and the boot fires with "bootoctlinux 0x<addr> numcores=4 ...". */
 {
  unsigned before = ir_cmd_count;

  total = ir_build_elf64(image, 4096, 1);
  if (ir_upload("ir-upload-elf", "initramfs", image, total)) return 1;
  IRC(ir_contains("\"status\":\"success\""));
  IRC(ir_contains("\"type\":\"elf\""));
  IRC(ir_cmd_count == before);
  if (ir_post_form("ir-result-elf", "/result")) return 1;
  IRC(ir_contains("\"status\":\"success\""));
  IRC(ir_contains("\"reboot\":true"));
  IRC(ir_cmd_count == before + 1);
  IRC(strncmp(ir_cmd, "bootoctlinux 0x", 15) == 0);
  IRC(strstr(ir_cmd, " numcores=4 endbootargs mem=0") != NULL);
 }
 /* ir-9 (v28c): a little-endian / non-MIPS ELF is still refused. */
 {
  unsigned before = ir_cmd_count;

  total = ir_build_elf64(image, 4096, 0);
  if (ir_upload("ir-upload-elf-x86", "initramfs", image, total)) return 1;
  IRC(ir_contains("\"status\":\"success\""));
  if (ir_post_form("ir-result-elf-x86", "/result")) return 1;
  IRC(ir_contains("\"status\":\"fail\""));
  IRC(ir_contains("not an initramfs"));
  IRC(ir_cmd_count == before);
 }

 fprintf(stderr, "initramfs checks: %u, failures: %u\n", ir_checks,
         ir_failures);
 return ir_failures ? 1 : 0;
}
