/*
 * P3: /repart/plan + /repart/apply against a sparse fake eMMC that holds
 * the real PA-220 factory table (57,802,752 sectors, p1-p3 primary,
 * p4 extended with p5-p8).  Asserts: plan writes nothing; the confirm
 * token gates apply; apply writes EBRs then LBA 0 with read-back; the
 * rescanned table equals the plan; LBA 0 boot code is preserved;
 * region 3 needs allow_p2 and releases the factory part2 guard; a GPT
 * disk is refused for regions 1/2 and converted (headers wiped) by 3.
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx repart_fixture_eth_rx
#define http_handler_storage_fill foreground_noop_storage_fill
#include "test_foreground.c"
#undef eth_rx
#undef main
#undef http_handler_storage_fill
void eth_rx(void);
#include "../../../u-boot/common/cmd_pa220_web.c"

static unsigned rp_checks, rp_failures;
#define RPC(x) do { rp_checks++; if (!(x)) { rp_failures++; \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
 fprintf(stderr, "  captured (%u): %.*s\n", response_capture_len, \
 response_capture_len < 900 ? (int)response_capture_len : 900, \
 (const char *)response_capture); } } while (0)

int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
 static u8 sink[4096];
 if (bytes > sizeof(sink)) return -1;
 *base = sink;
 return 0;
}

void http_handler_storage_fill(struct http_handler_storage *st)
{
 memset(st, 0, sizeof(*st));
}

/* ---- sparse fake eMMC: absent sectors read as zero ---- */
#define DISK_SECTORS 57802752ULL
#define DISK_SLOTS 256
static struct { u64 lba; u8 data[512]; } disk[DISK_SLOTS];
static unsigned disk_used, disk_writes;
static int disk_fail_lba_set;
static u64 disk_fail_lba;

static u8 *disk_slot(u64 lba, int create)
{
 unsigned i;
 for (i = 0; i < disk_used; i++)
  if (disk[i].lba == lba) return disk[i].data;
 if (!create || disk_used >= DISK_SLOTS) return NULL;
 disk[disk_used].lba = lba;
 memset(disk[disk_used].data, 0, 512);
 return disk[disk_used++].data;
}
static unsigned long rp_block_write(int dev, unsigned long start,
                                    lbaint_t blkcnt, const void *buffer)
{
 lbaint_t i;
 (void)dev;
 for (i = 0; i < blkcnt; i++) {
  u8 *s;
  if (start + i >= DISK_SECTORS) return i;
  if (disk_fail_lba_set && start + i == disk_fail_lba) return i;
  s = disk_slot(start + i, 1);
  if (!s) return i;
  memcpy(s, (const u8 *)buffer + i * 512, 512);
  disk_writes++;
 }
 return blkcnt;
}
static unsigned long rp_block_read(int dev, unsigned long start,
                                   lbaint_t blkcnt, void *buffer)
{
 lbaint_t i;
 (void)dev;
 for (i = 0; i < blkcnt; i++) {
  u8 *s;
  if (start + i >= DISK_SECTORS) return i;
  s = disk_slot(start + i, 0);
  if (s) memcpy((u8 *)buffer + i * 512, s, 512);
  else memset((u8 *)buffer + i * 512, 0, 512);
 }
 return blkcnt;
}
static block_dev_desc_t fake_mmc = {
 .dev = 0, .type = 0, .blksz = 512, .lba = DISK_SECTORS,
 .block_read = rp_block_read, .block_write = rp_block_write,
};
struct block_dev_desc *pa220_host_mmc_dev(void)
{
 return &fake_mmc;
}
static int rp_read(void *ctx, uint64_t lba, uint8_t sector[512])
{
 (void)ctx;
 return rp_block_read(0, (unsigned long)lba, 1, sector) == 1 ? 0 : -1;
}
int pa220_host_storage_scan(struct pa220_partition_table *out)
{
 return pa220_partition_scan(rp_read, NULL, DISK_SECTORS, out);
}
struct spi_flash *pa220_host_flash_probe(void)
{
 return NULL;
}

/* ---- factory image ---- */
static void tp_put32(u8 *p, u32 v)
{
 p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static void ent(u8 *e, u8 type, u32 start, u32 n)
{
 memset(e, 0, 16);
 e[4] = type;
 tp_put32(e + 8, start);
 tp_put32(e + 12, n);
}
static void sig(u8 *s)
{
 s[510] = 0x55; s[511] = 0xaa;
}
static void disk_factory(void)
{
 u8 *m;
 unsigned i;

 disk_used = 0;
 m = disk_slot(0, 1);
 for (i = 0; i < 446; i++) m[i] = (u8)(i * 7 + 1); /* boot code + sig */
 ent(m + 446, 0x83, 16, 3952);
 ent(m + 462, 0x83, 3968, 8000064);
 ent(m + 478, 0x83, 8004032, 8000064);
 ent(m + 494, 0x05, 16004096, 41798656);
 sig(m);
 m = disk_slot(16004096, 1);
 ent(m + 446, 0x83, 16, 24000048);
 ent(m + 462, 0x05, 24000064, 8000064);
 sig(m);
 m = disk_slot(40004160, 1);
 ent(m + 446, 0x83, 16, 8000048);
 ent(m + 462, 0x05, 32000128, 3968);
 sig(m);
 m = disk_slot(48004224, 1);
 ent(m + 446, 0x82, 16, 3952);
 ent(m + 462, 0x05, 32004096, 9794560);
 sig(m);
 m = disk_slot(48008192, 1);
 ent(m + 446, 0x83, 16, 9794544);
 sig(m);
}
static int boot_code_intact(void)
{
 u8 *m = disk_slot(0, 0);
 unsigned i;
 if (!m) return 0;
 for (i = 0; i < 446; i++) if (m[i] != (u8)(i * 7 + 1)) return 0;
 return 1;
}
static struct pa220_partition_table scanned;
static int rescan(void)
{
 return pa220_partition_scan(rp_read, NULL, DISK_SECTORS, &scanned);
}
static const struct pa220_partition *part(u32 index)
{
 u32 i;
 for (i = 0; i < scanned.count; i++)
  if (scanned.parts[i].index == index) return &scanned.parts[i];
 return NULL;
}
static int part_is(u32 index, u8 kind, u8 type, u64 start, u64 n)
{
 const struct pa220_partition *p = part(index);
 return p && p->kind == kind && p->type == type && p->start_lba == start &&
        p->sectors == n;
}

/* ---- exchange plumbing (test_ptable_reject pacing) ---- */
static u32 rp_seq;
static const u8 *rp_data;
static u32 rp_len, rp_pos;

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
  rp_seq = 5001;
  inject(rp_seq, ack, TCP_FLAG_ACK, NULL, 0);
  rx_events++;
  return;
 }
 if (rp_pos < rp_len) {
  u32 n = rp_len - rp_pos;
  u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

  if (n > 500) n = 500;
  if (rp_pos + n >= rp_len) f |= TCP_FLAG_FIN;
  inject(rp_seq, ack, f, rp_data + rp_pos, (u16)n);
  rp_seq += n;
  if (f & TCP_FLAG_FIN) rp_seq++;
  rp_pos += n;
  rx_events++;
  return;
 }
 if (flags & TCP_FLAG_FIN) {
  inject(rp_seq, ack, TCP_FLAG_ACK, NULL, 0);
  service_complete = 1;
  rx_events++;
  return;
 }
 inject(rp_seq, ack, TCP_FLAG_ACK, NULL, 0);
 rx_events++;
}

static int rp_contains(const char *needle)
{
 return contains_bytes(response_capture, response_capture_len, needle);
}

/* POST uri with "k=v&k=v" turned into multipart fields. */
static int rp_post(const char *method, const char *uri, const char *kv)
{
 static char body[2048], wire[4096];
 u32 n = 0, hn;
 const char *p = kv;
 int rc;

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
 hn = (u32)sprintf(wire,
                   "%s %s HTTP/1.1\r\nHost: h\r\n"
                   "Content-Type: multipart/form-data; boundary=7f3b9e2a\r\n"
                   "Content-Length: %u\r\n\r\n", method, uri, n);
 memcpy(wire + hn, body, n);
 rp_data = (const u8 *)wire;
 rp_len = hn + n;
 rp_pos = 0;
 reset_exchange("");
 rc = do_pa220_web(NULL, 0, 2, service_argv);
 if (rc || !service_complete || !fin_seen || !response_capture_len) {
  fprintf(stderr, "%s %s: incomplete exchange rc=%d\n", method, uri, rc);
  return -1;
 }
 return 0;
}

static char token[32];
static int grab_token(void)
{
 const char *k = "\"confirm\":\"";
 u32 i, kl = (u32)strlen(k);

 token[0] = 0;
 for (i = 0; i + kl + 15 <= response_capture_len; i++) {
  if (!memcmp(response_capture + i, k, kl)) {
   memcpy(token, response_capture + i + kl, 15);
   token[15] = 0;
   return !memcmp(token, "REPART-", 7);
  }
 }
 return 0;
}

static int plan(const char *kv)
{
 return rp_post("POST", "/repart/plan", kv);
}
static int apply(const char *tok)
{
 char kv[64];
 sprintf(kv, "confirm=%s", tok);
 return rp_post("POST", "/repart/apply", kv);
}

int main(void)
{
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

 /* rp-1: the factory fixture parses as the real 7-entry table. */
 disk_factory();
 RPC(rescan() == 0 && scanned.count == 7);
 RPC(part_is(3, PA220_PART_PRIMARY, 0x83, 8004032, 8000064));
 RPC(part_is(8, PA220_PART_LOGICAL, 0x83, 48008208, 9794544));
 RPC(pa220_web_factory_p2_present());
 if (rp_post("GET", "/api/storage", "")) return 1;
 RPC(rp_contains("\"p2_protected\":1") && rp_contains("\"image_sectors\":0"));

 /* rp-2: input validation; nothing is written. */
 disk_writes = 0;
 if (plan("region=4&sizes=100")) return 1;
 RPC(rp_contains("\"status\":\"fail\"") && rp_contains("region must be"));
 if (plan("region=1&sizes=0,100")) return 1;
 RPC(rp_contains("only valid last"));
 if (plan("region=1&sizes=1,1,1,1,1,1,1,1,1")) return 1;
 RPC(rp_contains("\"status\":\"fail\""));
 if (plan("region=1&sizes=100&types=7")) return 1;
 RPC(rp_contains("only types 83"));
 if (plan("region=1&sizes=100,0&types=83")) return 1;
 RPC(rp_contains("one type per partition"));
 if (plan("region=3&sizes=100,0")) return 1;
 RPC(rp_contains("allow_p2=1 is required"));
 if (plan("region=1&sizes=40000")) return 1;
 RPC(rp_contains("does not fit"));
 if (rp_post("GET", "/repart/plan", "")) return 1;
 RPC(rp_contains(" 405 "));
 if (apply("REPART-00000000")) return 1;
 RPC(rp_contains("not_planned"));
 RPC(disk_writes == 0);

 /* rp-3: region 1 plan: p1-p3 kept, p5 1 GiB + p6 rest, no writes. */
 if (plan("region=1&sizes=1024,0")) return 1;
 RPC(rp_contains("\"status\":\"success\""));
 RPC(rp_contains("\"affected\":[5,6,7,8]"));
 RPC(rp_contains("{\"lba\":16004096,\"what\":\"ebr\"}"));
 RPC(rp_contains("{\"index\":5,\"kind\":\"LOGICAL\",\"type\":\"0x83\","
                 "\"start_lba\":16005120,\"sectors\":2097152}"));
 RPC(rp_contains("\"gpt_wipe\":0"));
 RPC(grab_token());
 RPC(disk_writes == 0);

 /* rp-4: a wrong token writes nothing and burns nothing. */
 if (apply("REPART-deadbeef")) return 1;
 RPC(rp_contains("confirm_mismatch"));
 RPC(disk_writes == 0);

 /* rp-5: the right token commits; rescan equals the plan. */
 if (apply(token)) return 1;
 RPC(rp_contains("\"status\":\"success\"") && rp_contains("\"verified\":1"));
 RPC(rp_contains("\"replay\":0") && rp_contains("\"p2_released\":0"));
 w = disk_writes;
 RPC(w == 3); /* 2 EBRs + LBA 0 */
 RPC(rescan() == 0 && scanned.count == 5);
 RPC(part_is(1, PA220_PART_PRIMARY, 0x83, 16, 3952));
 RPC(part_is(2, PA220_PART_PRIMARY, 0x83, 3968, 8000064));
 RPC(part_is(3, PA220_PART_PRIMARY, 0x83, 8004032, 8000064));
 RPC(part_is(5, PA220_PART_LOGICAL, 0x83, 16005120, 2097152));
 RPC(part_is(6, PA220_PART_LOGICAL, 0x83, 18104320,
             DISK_SECTORS - 18104320ULL));
 RPC(boot_code_intact());
 RPC(pa220_web_factory_p2_present());

 /* rp-6: replaying the token confirms without rewriting. */
 if (apply(token)) return 1;
 RPC(rp_contains("\"replay\":1"));
 RPC(disk_writes == w);
 /* ...and the plan is one shot: a fresh plan is needed. */
 if (plan("region=1&sizes=0")) return 1;
 RPC(grab_token());
 {
  /* someone edits the table after planning: apply refuses. */
  u8 *m = disk_slot(0, 0);
  m[478 + 12] ^= 1; /* p3 size */
  if (apply(token)) return 1;
  RPC(rp_contains("table_changed"));
  m[478 + 12] ^= 1;
  RPC(disk_writes == w);
  if (apply(token)) return 1;
  RPC(rp_contains("not_planned"));
 }

 /* rp-7: region 2 keeps p1+p2; p3 start stays at 0x7A21C0. */
 if (plan("region=2&sizes=3906,0&types=83,82")) return 1;
 RPC(rp_contains("\"status\":\"success\""));
 RPC(grab_token());
 if (apply(token)) return 1;
 RPC(rp_contains("\"verified\":1"));
 RPC(rescan() == 0 && scanned.count == 4);
 RPC(part_is(3, PA220_PART_PRIMARY, 0x83, 8004032, 3906ULL * 2048ULL));
 RPC(part_is(4, PA220_PART_PRIMARY, 0x82, 16005120,
             DISK_SECTORS - 16005120ULL));
 RPC(boot_code_intact());

 /* rp-8: region 3, 3 primaries + 3 logicals, releases part2. */
 if (plan("region=3&allow_p2=1&sizes=256,100,100,100,100,0")) return 1;
 RPC(rp_contains("\"status\":\"success\"") && rp_contains("\"region\":3"));
 RPC(rp_contains("\"affected\":[1,2,3,4]"));
 RPC(grab_token());
 if (apply(token)) return 1;
 RPC(rp_contains("\"verified\":1") && rp_contains("\"p2_released\":1"));
 RPC(rescan() == 0 && scanned.count == 6);
 RPC(part_is(1, PA220_PART_PRIMARY, 0x83, 2048, 524288));
 RPC(part_is(2, PA220_PART_PRIMARY, 0x83, 526336, 204800));
 RPC(part_is(3, PA220_PART_PRIMARY, 0x83, 731136, 204800));
 RPC(part_is(5, PA220_PART_LOGICAL, 0x83, 937984, 204800));
 RPC(part_is(6, PA220_PART_LOGICAL, 0x83, 1144832, 204800));
 RPC(part_is(7, PA220_PART_LOGICAL, 0x83, 1351680,
             DISK_SECTORS - 1351680ULL));
 RPC(boot_code_intact());
 RPC(!pa220_web_factory_p2_present());
 if (rp_post("GET", "/api/storage", "")) return 1;
 RPC(rp_contains("\"p2_protected\":0"));
 RPC(rp_contains("{\"index\":7,\"kind\":\"LOGICAL\""));

 /* rp-9: a GPT disk: regions 1/2 refuse, region 3 converts. */
 {
  u8 *m = disk_slot(0, 0), *h;
  ent(m + 446, 0xee, 1, (u32)(DISK_SECTORS - 1ULL));
  memset(m + 462, 0, 48);
  h = disk_slot(1, 1);
  memcpy(h, "EFI PART", 8);
  h = disk_slot(DISK_SECTORS - 1ULL, 1);
  memcpy(h, "EFI PART", 8);
  RPC(rescan() != 0 && scanned.format == PA220_PT_GPT);
  if (plan("region=1&sizes=100")) return 1;
  RPC(rp_contains("need a readable MBR"));
  if (plan("region=3&allow_p2=1&sizes=0")) return 1;
  RPC(rp_contains("\"gpt_wipe\":1") && rp_contains("\"format\":\"unreadable\""));
  RPC(grab_token());
  w = disk_writes;
  if (apply(token)) return 1;
  RPC(rp_contains("\"verified\":1"));
  RPC(disk_writes == w + 1 + 33 + 33);
  RPC(!memcmp(disk_slot(1, 0), (u8[8]){0}, 8));
  RPC(!memcmp(disk_slot(DISK_SECTORS - 1ULL, 0), (u8[8]){0}, 8));
  RPC(rescan() == 0 && scanned.format == PA220_PT_DOS_MBR &&
      scanned.count == 1);
  RPC(part_is(1, PA220_PART_PRIMARY, 0x83, 2048, DISK_SECTORS - 2048ULL));
  RPC(boot_code_intact());
 }

 /* rp-10: a failing EBR write leaves the old table in place. */
 disk_factory();
 if (plan("region=1&sizes=100,100,0")) return 1;
 RPC(grab_token());
 disk_fail_lba_set = 1;
 disk_fail_lba = 16004096ULL; /* the first EBR (written last) */
 if (apply(token)) return 1;
 RPC(rp_contains("write_failed") && rp_contains("old table unchanged"));
 disk_fail_lba_set = 0;
 RPC(rescan() == 0 && scanned.count == 7);
 RPC(part_is(5, PA220_PART_LOGICAL, 0x83, 16004112, 24000048));

 printf("repart: %u checks, %u failures\n", rp_checks, rp_failures);
 return rp_failures ? 1 : 0;
}
