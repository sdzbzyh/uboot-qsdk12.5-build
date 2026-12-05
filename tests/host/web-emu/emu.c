/*
 * PA-220 web emulator (host only, development tool).
 *
 * Runs the REAL web backend (u-boot/common/cmd_pa220_web.c + net/tcp.c +
 * net/http_*.c + the generated fsdata) behind a real TCP socket, so the
 * shipped pages can be exercised in a real browser.  Each accepted HTTP
 * connection is replayed into the backend's TCP stack through the
 * http_lifecycle fake-NIC harness (one do_pa220_web foreground pass per
 * connection, exactly how the device serves one request per connection),
 * and the bytes the stack emits are written back to the socket.
 *
 * Fakes: a sparse 27.6 GiB eMMC carrying the REAL factory MBR + EBR
 * chain (p1-p3, p4 extended, p5-p8; parsed by the real
 * pa220_partition_scan, so /repart/apply changes what every page sees),
 * a 16 MiB SPI NOR, a small env, a MAC descriptor.
 * Resets / RAM boots are logged, not executed.
 *
 *   bash tests/host/web-emu/run-emu.sh [port]      (default 8080)
 *
 * SPDX-License-Identifier: GPL-2.0+
 */
#define main foreground_original_main
#define eth_rx emu_fixture_eth_rx
#define http_handler_storage_fill foreground_noop_storage_fill
#define tcp_ipv4_tx_emit fixture_tcp_ipv4_tx_emit
#include "../http_lifecycle/test_foreground.c"
#undef eth_rx
#undef main
#undef http_handler_storage_fill
#undef tcp_ipv4_tx_emit
void eth_rx(void);
int tcp_ipv4_tx_emit(void *arg, const u8 src[4], const u8 dst[4],
		     const u8 *segment, u16 len);
#include "../../../u-boot/common/cmd_pa220_web.c"
#include <stdlib.h>

extern int emu_sock_listen(int port);
extern int emu_sock_accept_request(unsigned char **req, unsigned *len);
extern void emu_sock_reply(int fd, const unsigned char *data, unsigned len);

/* ---- response capture (unbounded, replaces the fixture's fixed one) ---- */
static u8 *emu_out;
static size_t emu_out_len, emu_out_cap;

int tcp_ipv4_tx_emit(void *arg, const u8 src[4], const u8 dst[4],
		     const u8 *segment, u16 len)
{
	struct tcp_ipv4_tx_peer *peer = arg;
	u16 hlen;
	u8 flags;

	if (!peer || !peer->valid || memcmp(src, local_ip, 4) ||
	    memcmp(dst, peer->ip, 4) || len < 20 || len > sizeof(last_output))
		return -1;
	memcpy(last_output, segment, len);
	last_output_len = len;
	output_count++;
	hlen = (u16)((segment[12] >> 4) * 4);
	flags = segment[13];
	if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) ==
	    (TCP_FLAG_SYN | TCP_FLAG_ACK))
		synack_seen = 1;
	if (len > hlen) {
		u16 payload = (u16)(len - hlen);

		if (emu_out_len + payload > emu_out_cap) {
			emu_out_cap = (emu_out_len + payload) * 2 + 65536;
			emu_out = realloc(emu_out, emu_out_cap);
		}
		memcpy(emu_out + emu_out_len, segment + hlen, payload);
		emu_out_len += payload;
	}
	if (flags & TCP_FLAG_FIN)
		fin_seen = 1;
	return 0;
}

/* ---- RAM upload sink ---- */
static u8 *emu_sink;
static u32 emu_sink_cap;
int pa220_host_upload_reserve(u32 bytes, u8 **base)
{
	if (bytes > emu_sink_cap) {
		free(emu_sink);
		emu_sink = malloc(bytes);
		emu_sink_cap = emu_sink ? bytes : 0;
		if (!emu_sink)
			return -1;
	}
	*base = emu_sink;
	return 0;
}

/* ---- eMMC: sparse 1 MiB pages, PA-220 layout ---- */
#define EMU_MMC_SECTORS 57802752ULL
#define EMU_PAGE_SECT 2048ULL
static u8 *emu_pages[EMU_MMC_SECTORS / EMU_PAGE_SECT + 1];
static unsigned long emu_mmc_writes;

static u8 *emu_page(u64 lba, int create)
{
	u64 i = lba / EMU_PAGE_SECT;

	if (!emu_pages[i] && create) {
		emu_pages[i] = malloc(EMU_PAGE_SECT * 512);
		memset(emu_pages[i], 0, EMU_PAGE_SECT * 512);
	}
	return emu_pages[i];
}
static unsigned long emu_mmc_write(int dev, unsigned long start,
				   lbaint_t cnt, const void *buf)
{
	lbaint_t k;

	(void)dev;
	if ((u64)start + cnt > EMU_MMC_SECTORS)
		return 0;
	for (k = 0; k < cnt; k++) {
		u64 lba = (u64)start + k;

		memcpy(emu_page(lba, 1) + (lba % EMU_PAGE_SECT) * 512,
		       (const u8 *)buf + k * 512, 512);
	}
	emu_mmc_writes++;
	printf("[emu] mmc write lba=%lu count=%lu\n", start,
	       (unsigned long)cnt);
	return cnt;
}
static unsigned long emu_mmc_read(int dev, unsigned long start,
				  lbaint_t cnt, void *buf)
{
	lbaint_t k;

	(void)dev;
	if ((u64)start + cnt > EMU_MMC_SECTORS)
		return 0;
	for (k = 0; k < cnt; k++) {
		u64 lba = (u64)start + k;
		u8 *p = emu_page(lba, 0);

		if (p)
			memcpy((u8 *)buf + k * 512,
			       p + (lba % EMU_PAGE_SECT) * 512, 512);
		else
			memset((u8 *)buf + k * 512, 0, 512);
	}
	return cnt;
}
/* Like the real card: erase snaps to whole 1024-sector groups.  Only
 * pages that exist are touched (absent pages already read as zero). */
static unsigned long emu_mmc_erase(int dev, unsigned long start,
				   lbaint_t cnt)
{
	u64 s = (u64)start & ~1023ULL;
	u64 e = ((u64)start + cnt + 1023ULL) & ~1023ULL, lba;

	(void)dev;
	if ((u64)start + cnt > EMU_MMC_SECTORS)
		return 0;
	if (e > EMU_MMC_SECTORS)
		e = EMU_MMC_SECTORS;
	for (lba = s; lba < e; lba++) {
		u8 *p = emu_page(lba, 0);

		if (p)
			memset(p + (lba % EMU_PAGE_SECT) * 512, 0xff, 512);
	}
	printf("[emu] mmc erase lba=%lu count=%lu (card range %llu..%llu)\n",
	       start, (unsigned long)cnt, (unsigned long long)s,
	       (unsigned long long)e - 1ULL);
	return cnt;
}
static block_dev_desc_t emu_mmc = {
	.dev = 0, .type = 0, .blksz = 512, .lba = EMU_MMC_SECTORS,
	.block_read = emu_mmc_read, .block_write = emu_mmc_write,
	.block_erase = emu_mmc_erase,
};
struct block_dev_desc *pa220_host_mmc_dev(void)
{
	return &emu_mmc;
}

/* Factory PA-220 eMMC (origin/main emmc-sfdisk.txt + the device MBR read
 * back on 2026-12-04): p1-p3 primary, p4 extended 16004096/41798656,
 * p5-p8 logical (p7 = swap).  Written as real sectors at start-up. */
static void emu_le32(u8 *p, u32 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}
static void emu_ent(u8 *e, u8 type, u32 start, u32 n)
{
	memset(e, 0, 16);
	e[4] = type;
	emu_le32(e + 8, start);
	emu_le32(e + 12, n);
}
static void emu_sector(u64 lba, const u8 *b)
{
	memcpy(emu_page(lba, 1) + (lba % EMU_PAGE_SECT) * 512, b, 512);
}
static void emu_factory_table(void)
{
	static const struct { u32 ebr; u8 type; u32 n, link_rel, link_n; }
	chain[] = {
		{ 16004096, 0x83, 24000048, 24000064, 8000064 },
		{ 40004160, 0x83, 8000048, 32000128, 3968 },
		{ 48004224, 0x82, 3952, 32004096, 9794560 },
		{ 48008192, 0x83, 9794544, 0, 0 },
	};
	u8 b[512];
	u32 i;

	memset(b, 0, sizeof(b));
	b[440] = 0x22; b[441] = 0x02; b[442] = 0xa1; b[443] = 0x0f; /* disk id */
	emu_ent(b + 446, 0x83, 16, 3952);
	emu_ent(b + 462, 0x83, 3968, 8000064);
	emu_ent(b + 478, 0x83, 8004032, 8000064);
	emu_ent(b + 494, 0x05, 16004096, 41798656);
	b[510] = 0x55;
	b[511] = 0xaa;
	emu_sector(0, b);
	for (i = 0; i < 4; i++) {
		memset(b, 0, sizeof(b));
		emu_ent(b + 446, chain[i].type, 16, chain[i].n);
		if (chain[i].link_n)
			emu_ent(b + 462, 0x05, chain[i].link_rel,
				chain[i].link_n);
		b[510] = 0x55;
		b[511] = 0xaa;
		emu_sector(chain[i].ebr, b);
	}
	/* v31: filesystem labels from the device's "block info"
	 * (2026-12-05): ext superblock magic + s_volume_name; p3 holds a
	 * raw initramfs (no label); p7 is swap without a label. */
	{
		static const struct { u32 start; const char *label; } fs[] = {
			{ 16, "maint" }, { 3968, "sysroot0" },
			{ 16004112, "pancfg" }, { 40004176, "panrepo" },
			{ 48008208, "panlogs" },
		};

		for (i = 0; i < sizeof(fs) / sizeof(fs[0]); i++) {
			memset(b, 0, sizeof(b));
			b[0x38] = 0x53;
			b[0x39] = 0xef;
			memcpy(b + 0x78, fs[i].label, strlen(fs[i].label));
			emu_sector(fs[i].start + 2, b);
		}
		memset(b, 0, sizeof(b));
		memcpy(b + 502, "SWAPSPACE2", 10);
		emu_sector(48004240 + 7, b);
		/* v34: p3 = the OpenWrt ext4 root pa220-install-p3 left on
		 * the device (^64bit, label "openwrt"). */
		memset(b, 0, sizeof(b));
		b[0x38] = 0x53;
		b[0x39] = 0xef;
		b[0x5c] = 0x3c;
		b[0x60] = 0x46;
		b[0x61] = 0x02;
		memcpy(b + 0x78, "openwrt", 7);
		emu_sector(8004032 + 2, b);
	}
}
/* v34: the files /api/systems and pa220boot look for.  Any partition
 * whose superblock carries the label "openwrt" holds
 * /boot/vmlinux.oct3-mp: an ELF head plus the OpenWrt built-in command
 * line at the real kernel's offset.  EMU_KERNEL_ROOT (default 3) is the
 * partition digit baked into root= (2 = the unpatched release kernel). */
static int emu_ext_read(u32 part, const char *path, u8 *buf, u32 cap)
{
	static u8 k[20480];
	struct pa220_partition_table t;
	const char *rd = getenv("EMU_KERNEL_ROOT");
	u8 sb[512];
	u32 i, n = sizeof(k);

	if (strcmp(path, "/boot/vmlinux.oct3-mp") ||
	    pa220_host_storage_scan(&t))
		return -1;
	for (i = 0; i < t.count; i++)
		if (t.parts[i].index == part)
			break;
	if (i == t.count ||
	    emu_mmc_read(0, (unsigned long)t.parts[i].start_lba + 2, 1, sb) != 1 ||
	    sb[0x38] != 0x53 || sb[0x39] != 0xef ||
	    memcmp(sb + 0x78, "openwrt", 8))
		return -1;
	memset(k, 0, sizeof(k));
	memcpy(k, "\177ELF\2\2\1", 7);
	sprintf((char *)k + 0x141b, "CMDLINE:-root=/dev/mmcblk0p%c rootfstype=ext4 "
		"rootwait console=ttyS0,115200 pcie_octeon.pcie_disable=1",
		rd && rd[0] >= '1' && rd[0] <= '9' ? rd[0] : '3');
	if (!cap)
		return (int)n;
	if (n > cap)
		n = cap;
	memcpy(buf, k, n);
	return (int)n;
}
static int emu_scan_read(void *ctx, uint64_t lba, uint8_t sector[512])
{
	(void)ctx;
	return emu_mmc_read(0, (unsigned long)lba, 1, sector) == 1 ? 0 : -1;
}
int pa220_host_storage_scan(struct pa220_partition_table *out)
{
	return pa220_partition_scan(emu_scan_read, NULL, EMU_MMC_SECTORS, out);
}

void http_handler_storage_fill(struct http_handler_storage *st)
{
	static const struct http_handler_partition spi[] = {
		{ "stage1", 0x000000ULL, 0x001d80ULL, 0 },
		{ "stage1.5", 0x001d80ULL, 0x00e280ULL, 0 },
		{ "stage2", 0x010000ULL, 0x05f428ULL, 0 },
		{ "uboot-oem", 0x100000ULL, 0x1400c8ULL, 0 },
		{ "custom", 0x250000ULL, 0x200000ULL, 0 },
		{ "env", 0xe00000ULL, 0x002000ULL, 0 },
	};
	u32 i;

	memset(st, 0, sizeof(*st));
	st->spi_present = 1;
	st->spi_size = 16ULL << 20;
	st->spi_page_size = 256;
	st->spi_sector_size = 4096;
	st->spi_erase_size = 4096;
	st->spi_block_size = 65536;
	st->spi_parts = 6;
	for (i = 0; i < 6; i++)
		st->spi_part[i] = spi[i];
	st->mmc_present = 1;
	st->mmc_block_size = 512;
	st->mmc_size = EMU_MMC_SECTORS * 512ULL;
	memcpy(st->mmc_version, "Octeon MMC/SD0: 0", 18);
	{
		static struct pa220_partition_table t;
		static char names[HTTP_HANDLER_PART_MAX][PA220_PART_LABEL_MAX];
		u32 n = 0;

		/* v31: same naming as the device (label, else partN). */
		if (!pa220_host_storage_scan(&t)) {
			pa220_partition_names(emu_scan_read, NULL, &t, names,
					      HTTP_HANDLER_PART_MAX);
			for (i = 0; i < t.count && n < HTTP_HANDLER_PART_MAX;
			     i++, n++) {
				memcpy(st->mmc_part[n].name, names[i],
				       HTTP_HANDLER_PART_NAME_MAX);
				st->mmc_part[n].index = t.parts[i].index;
				st->mmc_part[n].start =
					t.parts[i].start_lba * 512ULL;
				st->mmc_part[n].size =
					t.parts[i].sectors * 512ULL;
			}
		}
		st->mmc_parts = n;
	}
}

/* ---- SPI NOR ---- */
static u8 emu_flash[16 * 1024 * 1024];
static int emu_fl_read(struct spi_flash *f, u32 off, size_t len, void *buf)
{
	(void)f;
	if (off + len > sizeof(emu_flash))
		return -1;
	memcpy(buf, emu_flash + off, len);
	return 0;
}
static int emu_fl_write(struct spi_flash *f, u32 off, size_t len,
			const void *buf)
{
	(void)f;
	if (off + len > sizeof(emu_flash))
		return -1;
	if (off < 0x250000 || off + len > 0x450000)
		printf("[emu] !!! SPI write OUTSIDE U-Boot window off=0x%x\n",
		       off);
	memcpy(emu_flash + off, buf, len);
	return 0;
}
static int emu_fl_erase(struct spi_flash *f, u32 off, size_t len)
{
	(void)f;
	if (off + len > sizeof(emu_flash))
		return -1;
	memset(emu_flash + off, 0xFF, len);
	return 0;
}
static struct spi_flash emu_sf = {
	.size = sizeof(emu_flash), .page_size = 256, .sector_size = 4096,
	.erase_size = 64 * 1024, .read = emu_fl_read, .write = emu_fl_write,
	.erase = emu_fl_erase,
};
struct spi_flash *pa220_host_flash_probe(void)
{
	return &emu_sf;
}

static u8 emu_out_scratch[512];

/* ---- request replay through the fake NIC ---- */
static u32 emu_seq;
static const u8 *emu_req;
static u32 emu_req_len, emu_req_pos;
#define EMU_MSS 1460u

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
		emu_seq = 5001;
		inject(emu_seq, ack, TCP_FLAG_ACK, NULL, 0);
		rx_events++;
		return;
	}
	if (emu_req_pos < emu_req_len) {
		u32 n = emu_req_len - emu_req_pos;
		u8 f = TCP_FLAG_ACK | TCP_FLAG_PSH;

		if (n > EMU_MSS)
			n = EMU_MSS;
		if (emu_req_pos + n >= emu_req_len)
			f |= TCP_FLAG_FIN;
		inject(emu_seq, ack, f, emu_req + emu_req_pos, (u16)n);
		emu_seq += n;
		if (f & TCP_FLAG_FIN)
			emu_seq++;
		emu_req_pos += n;
		rx_events++;
		return;
	}
	if (flags & TCP_FLAG_FIN) {
		inject(emu_seq, ack, TCP_FLAG_ACK, NULL, 0);
		service_complete = 1;
		rx_events++;
		return;
	}
	inject(emu_seq, ack, TCP_FLAG_ACK, NULL, 0);
	rx_events++;
}

/* Emulator-only debug route (never part of the device build):
 *   GET /__emu/mmc-crc?lba=<n>&count=<n>  -> CRC32 (IEEE) of those sectors
 * lets the browser audits verify what a write flow left on the card,
 * because host-build /backup streams a synthetic pattern. */
static int emu_debug_route(int fd, const unsigned char *req, unsigned len)
{
	static const char pre[] = "GET /__emu/mmc-crc?";
	unsigned long long lba = 0, cnt = 0, k;
	u32 crc = 0xffffffffu;
	char body[160], hdr[160];
	u8 sec[512];
	const char *q;
	int i, bl, hl;

	if (len < sizeof(pre) - 1 || memcmp(req, pre, sizeof(pre) - 1))
		return 0;
	q = strstr((const char *)req, "lba=");
	if (q)
		lba = strtoull(q + 4, NULL, 0);
	q = strstr((const char *)req, "count=");
	if (q)
		cnt = strtoull(q + 6, NULL, 0);
	if (lba + cnt > EMU_MMC_SECTORS)
		cnt = 0;
	for (k = 0; k < cnt; k++) {
		emu_mmc_read(0, (unsigned long)(lba + k), 1, sec);
		for (i = 0; i < 512; i++) {
			int b;

			crc ^= sec[i];
			for (b = 0; b < 8; b++)
				crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
		}
	}
	crc ^= 0xffffffffu;
	bl = snprintf(body, sizeof(body),
		      "{\"lba\":%llu,\"count\":%llu,\"crc32\":\"%08x\"}",
		      lba, cnt, (unsigned)crc);
	hl = snprintf(hdr, sizeof(hdr),
		      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
		      "Content-Length: %d\r\nConnection: close\r\n\r\n", bl);
	memcpy(emu_out_scratch, hdr, (size_t)hl);
	memcpy(emu_out_scratch + hl, body, (size_t)bl);
	emu_sock_reply(fd, emu_out_scratch, (unsigned)(hl + bl));
	printf("[emu] debug mmc-crc lba=%llu count=%llu -> %08x\n", lba, cnt,
	       (unsigned)crc);
	return 1;
}

int main(int argc, char **argv)
{
	int port = argc > 1 ? atoi(argv[1]) : 8080;
	int resets = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	memcpy(&NetOurIP, local_ip, 4);
	memset(&device, 0, sizeof(device));
	strcpy(device.name, "octrgmii0");
	memcpy(device.enetaddr, (u8[]){0x00, 0x1b, 0x17, 0x00, 0x22, 0x01}, 6);
	device.state = ETH_STATE_ACTIVE;
	board_data.bi_memstart = 0;
	board_data.bi_memsize = 8ULL * 1024ULL * 1024ULL * 1024ULL;
	global_data_storage.bd = &board_data;
	global_data_storage.cpu_clk = 1000000000ULL;
	memcpy(global_data_storage.arch.mac_desc.mac_addr_base,
	       (u8[]){0x00, 0x1b, 0x17, 0x00, 0x22, 0x01}, 6);
	global_data_storage.arch.mac_desc.count = 10;
	pa220_host_setenv("bootdelay", "5");
	pa220_host_setenv("ipaddr", "192.168.1.1");
	pa220_host_setenv("netmask", "255.255.255.0");
	pa220_host_setenv("serverip", "192.168.1.2");
	pa220_host_setenv("ethact", "octrgmii0");
	pa220_host_setenv("loadaddr", "0x21000000");
	service_argv[0] = "pa220";
	service_argv[1] = "web";
	service_argv[2] = NULL;
	memset(emu_flash, 0xFF, sizeof(emu_flash));
	emu_factory_table();
	pa220_host_label_read = emu_scan_read; /* v31: real labels */
	pa220_host_ext_read = emu_ext_read;   /* v34: kernel probe */

	if (emu_sock_listen(port)) {
		perror("listen");
		return 1;
	}
	printf("[emu] PA-220 web emulator on http://0.0.0.0:%d/\n", port);
	for (;;) {
		unsigned char *req;
		unsigned len;
		int fd = emu_sock_accept_request(&req, &len), rc;

		if (fd < 0)
			continue;
		if (emu_debug_route(fd, req, len)) {
			free(req);
			continue;
		}
		reset_exchange("");
		emu_req = req;
		emu_req_len = len;
		emu_req_pos = 0;
		emu_out_len = 0;
		rc = do_pa220_web(NULL, 0, 2, service_argv);
		{
			char line[96];
			unsigned i;

			for (i = 0; i < len && i < sizeof(line) - 1 &&
			     req[i] != '\r'; i++)
				line[i] = (char)req[i];
			line[i] = 0;
			printf("[emu] %s -> %u bytes%s\n", line,
			       (unsigned)emu_out_len,
			       rc || !fin_seen ? " (INCOMPLETE)" : "");
		}
		if (do_reset_stub_count != resets) {
			resets = do_reset_stub_count;
			printf("[emu] *** device reset requested (#%d) ***\n",
			       resets);
		}
		emu_sock_reply(fd, emu_out, (unsigned)emu_out_len);
		free(req);
	}
	return 0;
}
