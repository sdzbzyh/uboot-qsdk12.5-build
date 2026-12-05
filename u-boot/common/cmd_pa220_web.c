/*
 * PA-220 foreground HTTP/Web/TCP lifecycle entry.
 * One peer, one bounded HTTP/1.x request, read-only URI handler.
 * SPDX-License-Identifier: GPL-2.0+
 */
#include <common.h>
#include <command.h>
#include <net.h>
#include <net/tcp.h>
#include <net/pa220_dhcpd_core.h>
#include <net/pa220_dhcpd_adapter.h>
#include <net/pa220_maintenance.h>
#include <environment.h>
#include <stdio_dev.h>
#ifdef CONFIG_CONSOLE_MUX
#include <iomux.h>
#endif
#include <net/tcp_ipv4_tx.h>
#include <net/http_request.h>
#include <net/http_handler.h>
#include <net/pa220_fsdata.h>
#include <watchdog.h>
#include <asm/global_data.h>
#include <u-boot/md5.h>
#include <capture.h>

DECLARE_GLOBAL_DATA_PTR;

/* K8 v27: EEPROM TLV MAC writer (arch/mips/cpu/octeon/commands/
 * cmd_octeon_tlveeprom.c).  No header declares it; the symbol is
 * non-static and linked into the Octeon command build. */
extern int write_tlv_tuple(octeon_eeprom_header_t *tlv_hdr_ptr);
/* v31: TLV reader used for the post-write readback (lib_octeon_shared.c,
 * same prototype as asm/arch-octeon/lib_octeon_shared.h; write_tlv_tuple
 * already links it).  Copies the checksum-validated tuple into buf and
 * returns its EEPROM address, or a value with bit 31 set if absent. */
extern int octeon_tlv_get_tuple_addr(uint8_t dev_addr, uint16_t type,
				     uint8_t major_version, uint8_t *eeprom_buf,
				     uint32_t buf_len);

#define PA220_WEB_TCP_PORT             80
#define PA220_WEB_CLOSE_RETRY_MS       1000U
#define PA220_WEB_REBOOT_FORCE_MS      5000U
/* K8: a non-LISTEN slot with no forward progress for this long is dead
 * (silent peer, stalled drain); the listener guard forces it back to
 * LISTEN so new connections are served again. */
#define PA220_WEB_LISTEN_GUARD_MS      4000U
/* Idle keep-alive (no request in flight) is normal browser behaviour;
 * only kill it after a long silence, and always with a RST so the
 * browser opens a fresh socket instead of reusing the dead one. */
#define PA220_WEB_IDLE_GUARD_MS        30000U
/* K8 v19: the single-slot equivalent of uBootKit's "always accept a
 * new connection" is a STATE invariant, not a timer.  Every timer
 * approximation failed on the device: v16 adopted handshakes (Chrome
 * speculative burst preemption, the RST storm), v17/v18 aged the slot
 * but the 1 Hz panel poll re-freshens it forever and Chrome's 1 s SYN
 * retransmits phase-lock inside the gate (the click could never get
 * in).  The invariant: a foreign SYN adopts the slot exactly when
 * nothing live can be preempted --
 *   - the slot holds a terminal/zombie connection (FIN_WAIT_*,
 *     CLOSE_WAIT, CLOSING, LAST_ACK, TIME_WAIT), or
 *   - the slot is ESTABLISHED, has completed at least one full
 *     response (conn_served) and has no request in progress -- i.e.
 *     it is between exchanges (the poll socket between polls); the
 *     preempted poll simply retries a tick later on a new port.
 *     v21: request_started is cleared at every response commit, so
 *     this condition is actually reachable on a keep-alive socket
 *     (in v19/v20 the stale flag made it permanently false and the
 *     poll connection was never adoptable between polls).
 * Otherwise (mid-handshake, mid-request, mid-transfer) the new SYN is
 * left alone to be retried, and stray non-SYN data still draws RST so
 * no connection ever sits in a v15-style silent black hole.
 *
 * v20 completion, from the first HAR+serial capture pair: an
 * ESTABLISHED connection that has served nothing and received no slot
 * traffic for PA220_WEB_EMPTY_ZOMBIE_MS is an EMPTY-ESTABLISHED
 * zombie (handshake completed, peer went away before sending a byte)
 * and adopts; terminal states adopt even while the closing flags are
 * set (nothing of a transfer can live in a terminal state -- only the
 * upload itself, which is always ESTABLISHED, stays protected).  The
 * device log showed both gaps as endless "pending" floods. */
#define PA220_WEB_EMPTY_ZOMBIE_MS      2000U
#define PA220_WEB_WRITE_RETRY_MS       100U
#define PA220_WEB_REQUEST_TIMEOUT_MS  10000U
#define PA220_WEB_RX_CHUNK              TCP_CORE_MAX_MSS
/* One active HTTP peer plus a bounded quarantine for completed four-tuples. */
#define PA220_WEB_TIMEWAIT_SLOTS        64

static struct tcp_core_connection pa220_web_connection;
struct pa220_web_timewait {
	struct tcp_ipv4_tx_peer peer;
	u8 local_ip[4];
	u16 local_port;
	u16 remote_port;
	u32 snd_nxt;
	u32 rcv_nxt;
	u32 deadline;
	int valid;
};
static struct pa220_web_timewait pa220_web_timewait[PA220_WEB_TIMEWAIT_SLOTS];
/* Large TCP buffers stay in static storage, never on the bootloader stack. */
static struct tcp_core_connection pa220_web_timewait_scratch;

#define PA220_WEB_MGT_IFACE "octrgmii0"
#define PA220_WEB_DHCP_DEFAULT_IP "192.168.1.1"
#define PA220_WEB_DHCP_DEFAULT_MASK "255.255.255.0"
#define PA220_WEB_NO_ETH_ROTATION "no"

static struct pa220_dhcpd_state pa220_web_dhcpd_state;
static struct eth_device *pa220_web_owner_dev;
static rxhand_f *pa220_web_previous_udp_handler;
static uchar pa220_web_dhcpd_reply[PA220_DHCPD_REPLY_MAX];
static int pa220_web_dhcpd_enabled;

static int pa220_web_dhcpd_prepare(void)
{
	struct pa220_dhcpd_config config;
	u32 network;

	if (!NetOurIP || !NetOurSubnetMask) {
		puts("[web] dhcpd: ipaddr/netmask unavailable\n");
		return -1;
	}

	config.server_ip = (u32)NetOurIP;
	config.netmask = (u32)NetOurSubnetMask;
	network = config.server_ip & config.netmask;
	config.pool_start = network + 100U;
	config.pool_end = network + 107U;
	config.lease_seconds = 3600U;

	if (pa220_dhcpd_init(&pa220_web_dhcpd_state, &config)) {
		puts("[web] dhcpd: invalid MGT address or /100-/107 pool; "
		     "configure a subnet large enough for offsets .100-.107\n");
		return -1;
	}
	return 0;
}

static void pa220_web_dhcpd_udp_rx(uchar *pkt, unsigned dport,
				   IPaddr_t sip, unsigned sport,
				   unsigned len)
{
	size_t reply_len = 0;
	u32 reply_dst_ip = 0;
	int result;

	result = pa220_dhcpd_udp_process(&pa220_web_dhcpd_state,
					(const u8 *)pkt, len,
					 sport, dport,
					 (u32)get_timer(0),
					 pa220_web_dhcpd_reply,
					 sizeof(pa220_web_dhcpd_reply),
					 &reply_len, &reply_dst_ip);
	if (result == PA220_DHCPD_UDP_REPLY) {
		int eth_header_len;
		int payload_offset;

		/*
		 * NetSendUDPPacket() builds headers in NetTxPacket but expects
		 * the caller to have already placed payload bytes after them.
		 * Copy the generated reply there first; the core reply buffer
		 * is otherwise never transmitted.
		 */
		eth_header_len = NetSetEther(NetTxPacket, NetBcastAddr,
					 PROT_IP);
		if (eth_header_len <= 0)
			return;
		payload_offset = eth_header_len + IP_UDP_HDR_SIZE;
		if (pa220_dhcpd_tx_payload_copy((u8 *)NetTxPacket,
					 PKTSIZE,
					 (size_t)payload_offset,
					 pa220_web_dhcpd_reply,
					 reply_len))
			return;
		(void)NetSendUDPPacket(NetBcastAddr,
				       (IPaddr_t)reply_dst_ip,
				       PA220_DHCPD_CLIENT_PORT,
				       PA220_DHCPD_SERVER_PORT,
				       (int)reply_len);
		return;
	}
	if (result == PA220_DHCPD_UDP_HANDLED)
		return;

	if (pa220_web_previous_udp_handler &&
	    pa220_web_previous_udp_handler != pa220_web_dhcpd_udp_rx)
		pa220_web_previous_udp_handler(pkt, dport, sip, sport, len);
}

static struct tcp_ipv4_tx_peer pa220_web_peer;

/*
 * These objects deliberately have static storage.  In particular the parser
 * embeds its full bounded RX and header storage and must never live on stack.
 */
static struct http_request_parser pa220_web_parser;
static struct http_handler_info pa220_web_info;
static u8 pa220_web_rx[PA220_WEB_RX_CHUNK];
static u8 pa220_web_response[HTTP_HANDLER_TX_CAPACITY];
/* K7.5(B): the extended /sysinfo storage/partition schema exceeds the
 * 1268-byte dispatch body storage, so the body builds into its own buffer
 * and streams through the same asset body path. */
#define PA220_WEB_SYSINFO_BODY_MAX 4096
static u8 pa220_web_sysinfo_body[PA220_WEB_SYSINFO_BODY_MAX];
static u16 pa220_web_response_len;
static u16 pa220_web_response_off;
/* K2: large fsdata bodies stream directly from the generated asset
 * table; body_* are cleared whenever the response source changes. */
static const u8 *pa220_web_body_data;
static u32 pa220_web_body_len;
static u32 pa220_web_body_off;
static u8 pa220_web_request_started;
/* v19: set when a full response has been committed on the current
 * connection; makes an ESTABLISHED slot adoptable between exchanges. */
static u8 pa220_web_conn_served;
static u8 pa220_web_response_ready;
static u8 pa220_web_response_closing;
static u32 pa220_web_request_deadline;

/* K4: RAM upload drain.  The announced body is received whole into the
 * load area, then the multipart framing is parsed and validated before
 * any response is built.  No partial body is ever reported as success. */
#define PA220_WEB_UPLOAD_TOP_MARGIN 0x01000000ULL
#define PA220_WEB_UPLOAD_MIN_ADDR   0x00100000ULL
static u8 pa220_web_drain_active;
static u32 pa220_web_drain_remaining;
/* Body sink mode: 0 = count-only drain, 1 = upload file sink, 2 = small
 * form-field capture for POST /result. */
static u8 pa220_web_upload_active;
static u32 pa220_web_upload_expected;
static u8 pa220_web_upload_boundary[70];
static u16 pa220_web_upload_boundary_len;
static u8 *pa220_web_upload_base;
static u32 pa220_web_upload_received;
static u8 pa220_web_upload_result; /* mirrors http_handler_info.upload_result */
static u8 pa220_web_upload_image;
static u8 pa220_web_upload_fail_type;
static u32 pa220_web_upload_bytes;
static char pa220_web_upload_name[HTTP_HANDLER_TEXT_MAX];
/* K8 v27: /webterm/upload captures a generic file into RAM (same drain
 * as the firmware /upload) but must NOT arm the firmware install plan;
 * this flag routes the drain finish to the webterm file-info parser. */
static u8 pa220_web_webterm_upload;

/* K5: validated upload outcome persists across the per-connection reset so
 * the separate POST /result connection can plan against it.  The payload
 * bytes stay in the RAM receive area until the next upload or a reboot. */
static u8 pa220_web_install_valid;
static u8 *pa220_web_install_base;
static u32 pa220_web_install_bytes;
static u8 pa220_web_install_image;
static char pa220_web_install_name[HTTP_HANDLER_TEXT_MAX];
/* uBootKit upgrade type captured from the multipart part name
 * (firmware/uboot/initramfs/...).  K8 initramfs: the RAM boot flow is
 * selected by this field (or by the detected image format) instead of
 * the firmware eMMC planner. */
static char pa220_web_install_field[16];
static char pa220_web_upload_field[16];

/* K5 install planning (P8 dry-run): parse + read-only inventory +
 * manifest-gated plan.  The planner library (board/octeon/pa220) is
 * stdint-clean and compiles in host harnesses; only the MMC reader is
 * device-only.  No storage-write path exists anywhere in this layer. */
#include <stdarg.h>
#include <pa220_image.h>
#include <pa220_partition.h>
#include <pa220_install_plan.h>
#include <spi_flash.h> /* host: shim in tests/host/http_lifecycle/include */

/* Host fixtures provide the stub (GCC14 rejects implicit declarations);
 * device builds already declare this in command.h -- a duplicate
 * compatible prototype is legal. */
int do_reset(cmd_tbl_t *cmdtp, int flag, int argc, char * const argv[]);

#define PA220_WEB_RESULT_CAPTURE_MAX 4096
static u8 pa220_web_result_capture[PA220_WEB_RESULT_CAPTURE_MAX];

/* v31: 32 KiB refill (was 8 KiB) read with one multi-block MMC read
 * instead of 16 single-sector reads per 8 KiB. */
#define PA220_WEB_BACKUP_CHUNK 32768u
static u8 pa220_web_backup_buf[PA220_WEB_BACKUP_CHUNK]
	__attribute__((aligned(128)));
static u8 pa220_web_backup_streaming;
static u8 pa220_web_backup_source; /* 0 = SPI flash, 1 = MMC block dev */
static u64 pa220_web_backup_base;  /* absolute byte offset of the window */
static u64 pa220_web_backup_total; /* window bytes, capped at 4 GiB - 1 */
static u64 pa220_web_backup_done;  /* bytes already handed to the stream */
/* v31: serial speed report for the backup stream. */
static u32 pa220_web_backup_t0;
static u32 pa220_web_backup_read_ms;
/* K7.5(C): armed U-Boot upgrade window (SPI custom window).  Armed by the
 * POST /result U-Boot plan; consumed by the chunked POST /uboot/apply
 * walk; cleared by a new upload or by successful completion. */
#define PA220_WEB_UBOOT_BASE  0x250000ULL
/* v29b: the custom window grew from 0x180000 to 0x200000 (user, 2026-12-04:
 * erase more instead of trimming the pages).  [0x3D0000, 0xE00000) is erased
 * (0xFF) in both device SPI dumps; the OEM stage2 only bounds the image
 * START (scan < 0x600000), not its length (K7 disassembly).  Every write is
 * bounded by this window. */
#define PA220_WEB_UBOOT_WINDOW 0x200000ULL
#define PA220_WEB_UBOOT_CHUNK 0x10000u
static u8 pa220_web_uboot_armed;
static u32 pa220_web_uboot_ram_crc;    /* CRC over the whole image */
static u64 pa220_web_uboot_total;      /* image bytes to write */
static u64 pa220_web_uboot_off;        /* next chunk offset */
static u8 pa220_web_uboot_done_ok;     /* final readback verified */
static u32 pa220_web_uboot_final_crc;  /* K8 v25: idempotent done replay */
static char pa220_web_uboot_token[24]; /* literal confirm token */
static u32 pa220_web_uboot_payload_offset; /* OCTEON header size */
static u32 pa220_web_uboot_payload_size;   /* dlen from the header */
static u32 pa220_web_uboot_payload_crc;    /* dcrc from the header */
/* v32: per-plan timing, printed once the final readback verifies. */
static u32 pa220_web_uboot_t0;
static u32 pa220_web_mmc_t0; /* v34: first-chunk timestamp (level-0 summary) */
static u32 pa220_web_uboot_erase_ms;
static u32 pa220_web_uboot_write_ms;
static u32 pa220_web_uboot_verify_ms;
/* K8: eMMC install writer state.  Armed silently by the frozen POST
 * /result dry-run (the JSON contract is untouched); the page discovers
 * the armed plan via GET /mmc/plan and drives the per-chunk, token-
 * gated POST /mmc/apply walk (erase-free: eMMC overwrite + readback). */
/* K8 v26: 512 KiB per authorised call.  1 MiB was evaluated and
 * rejected: at the observed worst-case card rate a single chunk would
 * hold the service loop ~22 s, brushing the 30 s idle guard.  512 KiB
 * keeps the worst chunk under ~11 s while cutting the HTTP round
 * trips from 370 to 96. */
#define PA220_WEB_MMC_CHUNK_SECTORS 1024u
/* K8 v26: erase group of the PA-220 eMMC, straight from the v25
 * device session ("Caution! Your device's erase group is 0x400").
 * mmc_berase snaps an unaligned range OUT to whole groups.  v34: the
 * erase therefore covers only the whole groups inside the payload
 * (start rounded up, end rounded down); the partial groups at both
 * ends are simply programmed over.  Nothing outside the target is
 * erased or rewritten (v26-v33 snap-erased 448 sectors of part2's tail
 * and wrote them back from RAM), and mmc_berase prints no "Caution!". */
#define PA220_WEB_MMC_ERASE_GROUP_SECTORS 1024u
/* Factory eMMC part2 (PAN-OS sysroot0, rollback slot): LBA 3968,
 * 8000064 sectors.  /result refuses any target overlapping it. */
#define PA220_WEB_P2_START_LBA 3968ULL
#define PA220_WEB_P2_END_LBA (3968ULL + 8000064ULL)
static u8 pa220_web_mmc_armed;
static u64 pa220_web_mmc_start_lba;
static u64 pa220_web_mmc_sectors;      /* payload sectors (ceil) */
static u64 pa220_web_mmc_off_bytes;    /* next payload byte to write */
static u32 pa220_web_mmc_ram_crc;      /* CRC over the written bytes */
/* K8 v25/v26: bulk-erase the planned span once per armed plan before
 * the first chunk programs it (programming over live NAND cells costs
 * an internal read-erase-program cycle per block). */
static u8 pa220_web_mmc_region_erased;
static u8 pa220_web_mmc_erase_skip;    /* no whole group inside */
/* K8 v26: aligned staging buffer for chunk writes.  The Octeon
 * driver's block writer falls back to ONE full round trip PER SECTOR
 * when the source address is not 8-byte aligned (device evidence: a
 * 128 KiB chunk cost ~2.65 s == ~10 ms/sector, while the same DMA
 * engine reads at ~7 MB/s).  Staging through this union-guaranteed
 * aligned buffer keeps every write on the multi-block DMA path no
 * matter where the RAM image landed. */
static union {
	u8 b[PA220_WEB_MMC_CHUNK_SECTORS * 512u];
	u64 pad[PA220_WEB_MMC_CHUNK_SECTORS * 512u / 8u];
} pa220_web_mmc_stage;
/* Final chunk CRC, kept after the plan disarms so a duplicate or
 * retried last apply can be answered idempotently (v24: the done=1
 * response was lost once and the retry surfaced a bogus failure). */
static u32 pa220_web_mmc_final_crc;
static u32 pa220_web_mmc_payload_off;  /* byte offset of payload in RAM */
static u32 pa220_web_mmc_payload_size; /* bytes to write */
static u32 pa220_web_mmc_target_index; /* plan partition index */
static char pa220_web_mmc_token[24];
static u8 pa220_web_mmc_done_ok;
/* P3-3: /result set_bootcmd=true -> once the region verifies, point
 * bootcmd at it (same form as the user's hand-set command).  Only ELF
 * images: bootoctlinux boots an ELF from RAM. */
static u8 pa220_web_mmc_set_bootcmd;
static u8 pa220_web_mmc_bootable;
static const char *pa220_web_bootcmd_state = "none";
static char pa220_web_bootcmd_value[320]; /* v33: disk + raw chain */
/* K7.5: POST /reboot arms this only after the 200 JSON response has been
 * built; the reset fires once the connection has drained (all response
 * bytes ACKed and the FIN emitted), so the browser always sees the page. */
static u8 pa220_web_reboot_pending;
/* K8 v22 (uBootKit one-click semantics): set by POST /result when the
 * page's update-and-reboot button posted auto_reboot=true; honored the
 * moment the eMMC region is verified -- the reset then follows once
 * the apply response drains (existing reboot_pending path). */
static u8 pa220_web_apply_reboot;
/* K8: the drain path needs the peer to ACK every response byte and the
 * FIN slot to be accepted; a browser that walks away or a device TCP
 * corner that never drains would silently swallow the reset.  The
 * service loop latches a bounded deadline and forces do_reset. */
static u32 pa220_web_reboot_deadline;
/* K8 initramfs (uBootKit upload-page contract): POST /result arms a RAM
 * boot of the uploaded initramfs instead of a storage write.  The boot
 * fires once the 200 JSON response has drained (all bytes ACKed and the
 * FIN emitted), exactly like the reboot path, via bootoctlinux on the
 * image's load address.  A stalled drain is bounded the same way and
 * forces the boot so the browser contract cannot be swallowed. */
static u8 pa220_web_boot_pending;
static u32 pa220_web_boot_deadline;
static char pa220_web_boot_cmd[96];
/* K8: last forward progress instant (bytes moved or a TCP state
 * transition).  The listener guard resets a slot that sits still. */
static u32 pa220_web_progress_ms;
static char pa220_web_json_buf[8192]; /* v34: /api/systems */

/* v34 (C): serial verbosity, environment variable pa220_web_log.
 *   0 (default, also unset/invalid): key events only -- service start,
 *     plan armed, write done with time and CRC, every failure/refusal,
 *     bootcmd, reset/boot.
 *   1: plus one line per operation step (erase, partition table steps,
 *     restore segments, webterm commands, rejected methods/requests).
 *   2: plus per-chunk / per-segment and TCP slot detail (the v33
 *     output). */
static int pa220_web_log_level(void)
{
	const char *v = getenv("pa220_web_log");

	return v && v[0] >= '1' && v[0] <= '2' && !v[1] ? v[0] - '0' : 0;
}

/* printf() gated by pa220_web_log (level 1 or 2 lines). */
static void pa220_web_logf(int lvl, const char *fmt, ...)
{
	va_list ap;

	if (pa220_web_log_level() < lvl)
		return;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

/* v34c: keep the driver chatter of an env save ("SF: Detected ...",
 * "Erasing SPI flash...Writing to SPI flash...done", "Valid environment")
 * off the console: level 2 shows it, a failure always does.  Not for
 * use inside another call_func_capture() (the capture is not nested). */
static int pa220_web_saveenv_run(void *arg)
{
	(void)arg;
	return saveenv();
}

static int pa220_web_saveenv(void)
{
	static char noise[256];
	size_t len = 0;
	int rc;

	noise[0] = 0;
	rc = call_func_capture(pa220_web_saveenv_run, NULL, noise,
			       sizeof(noise), &len);
	/* On failure the driver text goes out as-is; every caller prints
	 * its own "[web] ... saveenv failed" line after it. */
	if (len && (rc || pa220_web_log_level() >= 2))
		printf("%s%s", noise, noise[len - 1] == '\n' ? "" : "\n");
	return rc;
}

/* v33: an armed plan's payload lives in the RAM load area.  The apply
 * handlers no longer re-parse and re-CRC the whole payload per chunk, so
 * every path that is about to overwrite that area must drop the armed
 * plans (and the validated-image flag) first. */
static void pa220_web_install_invalidate(void)
{
	pa220_web_install_valid = 0;
	pa220_web_uboot_armed = 0;
	pa220_web_mmc_armed = 0;
	pa220_web_boot_pending = 0;
}

/* v33: an OpenWrt "*-sysupgrade.tar" (ustar, member sysupgrade-<board>/)
 * is a sysupgrade container for the running OpenWrt, not a raw image. */
static int pa220_web_is_sysupgrade_tar(const u8 *p, u32 len)
{
	if (len < 512 || memcmp(p + 257, "ustar", 5))
		return 0;
	return !memcmp(p, "sysupgrade-", 11);
}

static const char *pa220_web_ci_find(const char *hay, u16 hay_len,
				     const char *needle);

struct pa220_web_form_fields {
	char auto_reboot[16];
	char mode[16];
	char target[16];
	/* K7.5(A): /backup range window fields (decimal or 0x hex). */
	char start[24];
	char size[24];
	/* K7.5(C): /uboot/apply gated write fields. */
	char confirm[40];
	char offset[24];
	/* P3: /repart/plan fields. */
	char region[8];
	char sizes[96];
	char types[64];
	char allow_p2[8];
	char set_bootcmd[8];
	/* v34: /result raw write over a filesystem; /boot/plan root fix. */
	char overwrite_fs[8];
	char fix_root[8];
	/* R stage: /restore/plan write length (bytes from LBA 0). */
	char length[24];
	/* K8.5: /env/set|unset|reset fields. */
	char ename[32];
	char evalue[256];
	char envfile[2048];
	/* K8 v25: /network/set fields (frozen main.js networkManager). */
	char ipaddr[16];
	char netmask[16];
	char serverip[16];
	/* K8 v27: /mac/set field (frozen main.js macManager).  MACs are
	 * ';'-separated "XX:XX:XX:XX:XX:XX" strings. */
	char mac_data[512];
	/* v31: optional MAC count for /mac/set (1..255, decimal). */
	char mac_count[8];
	/* K8 v27: /webterm/exec field (frozen main.js webTerminalManager). */
	char cmd[256];
};

#include <mmc.h> /* host: shim in tests/host/http_lifecycle/include */
#ifndef PA220_WEB_HOST_TEST
#include <part.h>
#include <ext4fs.h> /* v34: read-only kernel probe / pa220boot */
/* Same probe defaults as net/pa220_storage_uboot.c. */
#ifndef CONFIG_SF_DEFAULT_BUS
#define CONFIG_SF_DEFAULT_BUS 0
#endif
#ifndef CONFIG_SF_DEFAULT_CS
#define CONFIG_SF_DEFAULT_CS 0
#endif
#ifndef CONFIG_SF_DEFAULT_SPEED
#define CONFIG_SF_DEFAULT_SPEED 10000000
#endif
#ifndef CONFIG_SF_DEFAULT_MODE
#define CONFIG_SF_DEFAULT_MODE SPI_MODE_0
#endif
struct pa220_web_mmc_reader {
	block_dev_desc_t *desc;
};

static int pa220_web_mmc_read_sector(void *ctx, uint64_t lba,
				     uint8_t sector[512])
{
	struct pa220_web_mmc_reader *reader = ctx;
	block_dev_desc_t *desc = reader->desc;

	if (!desc || desc->blksz != 512 || !desc->block_read ||
	    lba >= (uint64_t)desc->lba)
		return -1;
	return desc->block_read(desc->dev, (lbaint_t)lba, 1, sector) == 1 ?
	       0 : -1;
}

/* v34 fix: the eMMC block device, initialised ONCE.  The Octeon driver's
 * mmc_init() has no has_init shortcut -- every call is a full card
 * re-initialisation (CMD0/CMD1 ... EXT_CSD, partition re-read), and
 * mmc_get_dev() calls it again.  The v34 systems scan called this per
 * sector read / per file probe and ran far past the 4 s listener guard
 * (device: "Failed to fetch").  Same once-per-boot binding as the storage
 * snapshot (net/pa220_storage_uboot.c) and the backup stream.
 * log2blksz is only filled in by get_device_and_partition() (ext4load
 * and friends); the ext4 driver shifts by it, and with 0 it read the
 * superblock from sector 1024 ("Failed to mount ext2 filesystem..."). */
static block_dev_desc_t *pa220_web_mmc_bound;

static block_dev_desc_t *pa220_web_mmc_dev(void)
{
	if (!pa220_web_mmc_bound) {
		block_dev_desc_t *d = mmc_get_dev(0); /* runs mmc_init once */

		if (d && d->type != DEV_TYPE_UNKNOWN && d->blksz == 512)
			pa220_web_mmc_bound = d;
	}
	if (pa220_web_mmc_bound)
		pa220_web_mmc_bound->log2blksz = 9;
	return pa220_web_mmc_bound;
}

static int pa220_web_storage_scan(struct pa220_partition_table *out)
{
	struct pa220_web_mmc_reader reader;
	block_dev_desc_t *desc = pa220_web_mmc_dev();

	if (!desc)
		return -1;
	reader.desc = desc;
	return pa220_partition_scan(pa220_web_mmc_read_sector, &reader,
				    (uint64_t)desc->lba, out);
}

/* v31: filesystem label (or "partN") per row of a table just scanned
 * from the live eMMC. */
static void pa220_web_storage_names(const struct pa220_partition_table *t,
				    char (*names)[PA220_PART_LABEL_MAX])
{
	struct pa220_web_mmc_reader reader;

	reader.desc = pa220_web_mmc_dev();
	pa220_partition_names(pa220_web_mmc_read_sector, &reader, t, names,
			      PA220_PART_MAX);
}
#else
extern int pa220_host_storage_scan(struct pa220_partition_table *out);

static int pa220_web_storage_scan(struct pa220_partition_table *out)
{
	return pa220_host_storage_scan(out);
}

/* Host: a harness with a disk image (the web emulator) points this at
 * its sector reader; otherwise every row falls back to "partN". */
int (*pa220_host_label_read)(void *ctx, uint64_t lba, uint8_t s[512]);

static int pa220_web_host_no_read(void *ctx, uint64_t lba, uint8_t s[512])
{
	(void)ctx;
	(void)lba;
	(void)s;
	return -1;
}

static void pa220_web_storage_names(const struct pa220_partition_table *t,
				    char (*names)[PA220_PART_LABEL_MAX])
{
	pa220_partition_names(pa220_host_label_read ? pa220_host_label_read :
			      pa220_web_host_no_read, NULL, t, names,
			      PA220_PART_MAX);
}
#endif
static char pa220_web_part_names[PA220_PART_MAX][PA220_PART_LABEL_MAX];

/* Reviewed install manifest v1 (see reports/pa220/K5).  APPROVED is only
 * asserted after the canonical policy string matches the digest pinned
 * below; editing any policy field without updating the pin fails closed. */
static const struct pa220_install_manifest pa220_web_manifest = {
	.state = PA220_MANIFEST_PRESENT_UNREVIEWED,
	.board_type = 20021,
	.component_count = 1,
	.manifest_id = "pa220-web-install-v1",
	.components = {
		{
			.name = "firmware",
			.format_mask = PA220_PLAN_FORMAT_OCTEON |
				       PA220_PLAN_FORMAT_UIMAGE |
				       PA220_PLAN_FORMAT_FIT |
				       PA220_PLAN_FORMAT_ELF32 |
				       PA220_PLAN_FORMAT_ELF64,
			.allowed_kind_mask = PA220_PLAN_KIND_PRIMARY |
					     PA220_PLAN_KIND_LOGICAL |
					     PA220_PLAN_KIND_GPT,
			.allowed_mbr_type = 0x83,
			.gpt_type_guid = {0},
			.min_bytes = 65536,
			.max_bytes = 4294967296ULL,
		},
	},
};

static u64 pa220_web_fnv1a(const char *s)
{
	u64 h = 0xcbf29ce484222325ULL;

	while (*s) {
		h ^= (u8)*s++;
		h *= 0x100000001b3ULL;
	}
	return h;
}

static u8 pa220_web_manifest_approved(struct pa220_install_manifest *m)
{
	char canon[160];
	u64 h;

	if (!m || m->component_count != 1 || !m->components[0].name[0])
		return 0;
	snprintf(canon, sizeof(canon), "%s|%u|%u|%s|0x%x|0x%x|0x%02x|%llu|%llu",
		 m->manifest_id, m->board_type, m->component_count,
		 m->components[0].name, m->components[0].format_mask,
		 m->components[0].allowed_kind_mask,
		 m->components[0].allowed_mbr_type,
		 (unsigned long long)m->components[0].min_bytes,
		 (unsigned long long)m->components[0].max_bytes);
	h = pa220_web_fnv1a(canon);
	if (h != 0xe12e3c06dd35161aULL)
		return 0;
	m->state = PA220_MANIFEST_APPROVED;
	return 1;
}

/* Bounded JSON text append; n never exceeds cap. */
static u32 pa220_web_json_append(char *buf, u32 cap, u32 n, const char *fmt,
				 ...)
{
	va_list ap;
	int written;

	if (n >= cap)
		return n;
	va_start(ap, fmt);
	written = vsnprintf(buf + n, cap - n, fmt, ap);
	va_end(ap);
	if (written < 0)
		return n;
	if ((u32)written >= cap - n)
		return cap - 1;
	return n + (u32)written;
}

static u32 pa220_web_json_string(char *buf, u32 cap, u32 n, const char *s)
{
	if (n + 2 >= cap)
		return cap - 1;
	buf[n++] = '"';
	while (*s && n + 6 < cap) {
		u8 c = (u8)*s++;

		if (c == '"' || c == '\\') {
			buf[n++] = '\\';
			buf[n++] = (char)c;
		} else if (c < 0x20) {
			/* v28c: json_append returns the new offset, not
			 * the byte count ("n +=" doubled n and corrupted
			 * every string holding a control character). */
			n = pa220_web_json_append(buf, cap, n, "\\u%04x", c);
		} else {
			buf[n++] = (char)c;
		}
	}
	buf[n++] = '"';
	return n;
}

static u32 pa220_web_format_mask(enum pa220_image_format f)
{
	switch (f) {
	case PA220_IMAGE_OCTEON_BOOTLOADER: return PA220_PLAN_FORMAT_OCTEON;
	case PA220_IMAGE_LEGACY_UIMAGE: return PA220_PLAN_FORMAT_UIMAGE;
	case PA220_IMAGE_FIT_FDT: return PA220_PLAN_FORMAT_FIT;
	case PA220_IMAGE_ELF32: return PA220_PLAN_FORMAT_ELF32;
	case PA220_IMAGE_ELF64: return PA220_PLAN_FORMAT_ELF64;
	default: return 0;
	}
}

/* Iterate name/value pairs of a captured small multipart form body
 * (POST /result).  Values are bounded text; binary parts are not expected
 * and simply yield truncated values. */
static void pa220_web_parse_form_fields(const u8 *body, u32 len,
					struct pa220_web_form_fields *f)
{
	char boundary[70];
	u16 blen = pa220_web_upload_boundary_len;
	u32 pos = 0;

	memset(f, 0, sizeof(*f));
	if (!body || !blen || blen >= sizeof(boundary))
		return;
	memcpy(boundary, pa220_web_upload_boundary, blen);
	boundary[blen] = '\0';
	while (pos + (u32)blen + 2U <= len) {
		u32 limit, hdr_end, part_start, part_end, scan, vstart;
		const char *fn;
		char *dest = NULL;
		u32 dest_cap = 0;

		/* opening delimiter: "--" boundary */
		while (pos + (u32)blen + 2U <= len &&
		       !(body[pos] == '-' && body[pos + 1] == '-' &&
			 !memcmp(body + pos + 2, boundary, blen)))
			pos++;
		if (pos + (u32)blen + 2U > len)
			break;
		pos += (u32)blen + 2U;
		if (pos + 2U <= len && body[pos] == '-' && body[pos + 1] == '-')
			break; /* closing delimiter */
		if (pos + 2U <= len && body[pos] == '\r' &&
		    body[pos + 1] == '\n')
			pos += 2;
		part_start = pos;
		/* part header ends at the first CRLFCRLF (bounded 2KB) */
		limit = part_start + 2048U;
		if (limit > len)
			limit = len;
		for (scan = part_start; scan + 4U <= limit; scan++)
			if (body[scan] == '\r' && body[scan + 1] == '\n' &&
			    body[scan + 2] == '\r' && body[scan + 3] == '\n')
				break;
		if (scan + 4U > limit)
			break;
		hdr_end = scan + 4U;
		fn = pa220_web_ci_find((const char *)body + part_start,
				       (u16)(hdr_end - part_start), "name=\"");
		if (!fn) {
			pos = hdr_end;
			continue;
		}
		fn += 6;
		if (!memcmp(fn, "auto_reboot", 11) && fn[11] == '"') {
			dest = f->auto_reboot;
			dest_cap = sizeof(f->auto_reboot);
		} else if (!memcmp(fn, "mode", 4) && fn[4] == '"') {
			dest = f->mode;
			dest_cap = sizeof(f->mode);
		} else if (!memcmp(fn, "target", 6) && fn[6] == '"') {
			dest = f->target;
			dest_cap = sizeof(f->target);
		} else if (!memcmp(fn, "region", 6) && fn[6] == '"') {
			dest = f->region;
			dest_cap = sizeof(f->region);
		} else if (!memcmp(fn, "sizes", 5) && fn[5] == '"') {
			dest = f->sizes;
			dest_cap = sizeof(f->sizes);
		} else if (!memcmp(fn, "types", 5) && fn[5] == '"') {
			dest = f->types;
			dest_cap = sizeof(f->types);
		} else if (!memcmp(fn, "allow_p2", 8) && fn[8] == '"') {
			dest = f->allow_p2;
			dest_cap = sizeof(f->allow_p2);
		} else if (!memcmp(fn, "set_bootcmd", 11) && fn[11] == '"') {
			dest = f->set_bootcmd;
			dest_cap = sizeof(f->set_bootcmd);
		} else if (!memcmp(fn, "overwrite_fs", 12) &&
			   fn[12] == '"') {
			dest = f->overwrite_fs;
			dest_cap = sizeof(f->overwrite_fs);
		} else if (!memcmp(fn, "fix_root", 8) && fn[8] == '"') {
			dest = f->fix_root;
			dest_cap = sizeof(f->fix_root);
		} else if (!memcmp(fn, "length", 6) && fn[6] == '"') {
			dest = f->length;
			dest_cap = sizeof(f->length);
		} else if (!memcmp(fn, "start", 5) && fn[5] == '"') {
			dest = f->start;
			dest_cap = sizeof(f->start);
		} else if (!memcmp(fn, "size", 4) && fn[4] == '"') {
			dest = f->size;
			dest_cap = sizeof(f->size);
		} else if (!memcmp(fn, "confirm", 7) && fn[7] == '"') {
			dest = f->confirm;
			dest_cap = sizeof(f->confirm);
		} else if (!memcmp(fn, "offset", 6) && fn[6] == '"') {
			dest = f->offset;
			dest_cap = sizeof(f->offset);
		} else if (!memcmp(fn, "name", 4) && fn[4] == '"') {
			dest = f->ename;
			dest_cap = sizeof(f->ename);
		} else if (!memcmp(fn, "value", 5) && fn[5] == '"') {
			dest = f->evalue;
			dest_cap = sizeof(f->evalue);
		} else if (!memcmp(fn, "envfile", 7) && fn[7] == '"') {
			dest = f->envfile;
			dest_cap = sizeof(f->envfile);
		} else if (!memcmp(fn, "ipaddr", 6) && fn[6] == '"') {
			dest = f->ipaddr;
			dest_cap = sizeof(f->ipaddr);
		} else if (!memcmp(fn, "netmask", 7) && fn[7] == '"') {
			dest = f->netmask;
			dest_cap = sizeof(f->netmask);
		} else if (!memcmp(fn, "serverip", 8) && fn[8] == '"') {
			dest = f->serverip;
			dest_cap = sizeof(f->serverip);
		} else if (!memcmp(fn, "mac_data", 8) && fn[8] == '"') {
			dest = f->mac_data;
			dest_cap = sizeof(f->mac_data);
		} else if (!memcmp(fn, "mac_count", 9) && fn[9] == '"') {
			dest = f->mac_count;
			dest_cap = sizeof(f->mac_count);
		} else if (!memcmp(fn, "cmd", 3) && fn[3] == '"') {
			dest = f->cmd;
			dest_cap = sizeof(f->cmd);
		}
		/* value runs to the next CRLF--boundary */
		vstart = hdr_end;
		part_end = len;
		for (scan = vstart; scan + (u32)blen + 4U <= len; scan++)
			if (body[scan] == '\r' && body[scan + 1] == '\n' &&
			    body[scan + 2] == '-' && body[scan + 3] == '-' &&
			    !memcmp(body + scan + 4, boundary, blen)) {
				part_end = scan;
				break;
			}
		if (part_end > vstart && dest) {
			u32 n = 0;

			while (vstart < part_end && n + 1 < dest_cap)
				dest[n++] = (char)body[vstart++];
			dest[n] = '\0';
		}
		pos = part_end;
	}
}

/* Serve a web-layer buffer as a streamed response body (K2 body source). */
static int pa220_web_build_buffered_response(const struct http_request *request,
					     int status, const char *type,
					     const char *body, u32 body_len)
{
	u16 len = 0;

	pa220_web_response_len = 0;
	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	if (http_handler_build_header(request, status, type, NULL, body_len, 0,
				      pa220_web_response,
				      sizeof(pa220_web_response), &len))
		return -1;
	pa220_web_response_len = len;
	pa220_web_body_data = (const u8 *)body;
	pa220_web_body_len = body_len;
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	return 0;
}

static int pa220_web_build_fail_json(const char *type, const char *message)
{
	u32 n = 0;

	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"fail\",\"info\":{\"type\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, type);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"message\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, message);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* K8: every device-side apply failure must leave exactly one serial line;
 * the JSON-only contract otherwise fails invisibly on the console. */
static int pa220_web_apply_fail(const char *kind, const char *code,
				const char *msg)
{
	printf("[web] %s apply failed: %s (%s)\n", kind, code, msg);
	return pa220_web_build_fail_json(code, msg);
}

static int pa220_web_factory_p2_present(void);
static const char *pa220_web_part_fs_name(u64 start, u64 sectors);

/* GET /api/storage: live read-only partition inventory for the install
 * options UI.  P3: plus the part2 guard state and the uploaded image
 * (sectors it needs, whether bootoctlinux can boot it). */
static int pa220_web_build_storage_response(void)
{
	static struct pa220_partition_table table;
	struct pa220_image_info image;
	u32 n = 0, img_sectors = 0, bootable = 0;
	u32 i;

	if (pa220_web_storage_scan(&table) || table.status != PA220_PT_OK) {
		return pa220_web_build_fail_json("storage_unavailable",
						 "partition inventory unreadable");
	}
	pa220_web_storage_names(&table, pa220_web_part_names);
	if (pa220_web_install_valid && pa220_web_install_base &&
	    !pa220_image_parse((const uint8_t *)pa220_web_install_base,
			       (uint64_t)pa220_web_install_bytes, &image)) {
		u64 bytes = image.format == PA220_IMAGE_LEGACY_UIMAGE ?
			    image.payload_size : image.total_size;

		img_sectors = (u32)((bytes + 511ULL) / 512ULL);
		bootable = (u32)(image.format == PA220_IMAGE_ELF32 ||
				 image.format == PA220_IMAGE_ELF64);
	}
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{"
				  "\"capacity_sectors\":%llu,\"format\":\"%s\","
				  "\"p2_protected\":%u,\"image_sectors\":%u,"
				  "\"image_bootable\":%u,\"partitions\":[",
				  (unsigned long long)table.capacity,
				  table.format == PA220_PT_DOS_MBR ?
				  "DOS/MBR" : "GPT",
				  (u32)pa220_web_factory_p2_present(),
				  img_sectors, bootable);
	for (i = 0; i < table.count && i < PA220_PART_MAX; i++) {
		const struct pa220_partition *p = &table.parts[i];

		if (i)
			n = pa220_web_json_append(pa220_web_json_buf,
						  sizeof(pa220_web_json_buf),
						  n, ",");
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  "{\"index\":%u,\"kind\":\"%s\","
					  "\"type\":\"0x%02x\",\"start_lba\":%llu,"
					  "\"sectors\":%llu,\"mb\":%llu,"
					  "\"label\":\"%s\",\"fs\":\"%s\"}",
					  p->index,
					  p->kind == PA220_PART_PRIMARY ?
					  "PRIMARY" :
					  p->kind == PA220_PART_LOGICAL ?
					  "LOGICAL" : "GPT",
					  p->type,
					  (unsigned long long)p->start_lba,
					  (unsigned long long)p->sectors,
					  (unsigned long long)
					  (p->sectors / 2048ULL),
					  pa220_web_part_names[i],
					  pa220_web_part_fs_name(p->start_lba,
								 p->sectors));
	}
	/* v28c: closes partitions[], info{}, root{} -- was "]}]" (invalid
	 * JSON since K5; no page parsed it until the P3 target picker). */
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "]}}");
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

static int pa220_web_build_error_response(void);
static int pa220_web_backup_parse_u64(const char *s, u64 *out);

/* ================= K7.5(C): in-page U-Boot upgrade =================
 * The frozen firmware flow stays untouched: an OCTEON bootloader image
 * routed through POST /result arms a chunked, literal-confirmed apply
 * onto the SPI custom window instead of an eMMC plan.  Every apply call
 * erases exactly one 64 KiB block, writes one chunk straight from the
 * validated RAM image, and reads it back for comparison; the final call
 * CRC-checks the whole window against the RAM image CRC.  Nothing here
 * writes unless the caller echoes the token the plan handed out. */

/* IEEE crc32, identical semantics to pa220_image.c crc32_ieee. */
/* v33: table-driven.  The bitwise loop cost ~8 shift/xor steps per byte
 * and every U-Boot apply request CRCs the whole 1.5 MiB RAM image (plus
 * pa220_image_parse() doing the same), which the v32 device log showed as
 * ~4 s of the 14 s write outside erase/program/verify. */
static u32 pa220_web_crc32(u32 crc, const u8 *p, u32 len)
{
	static u32 table[256];
	static u8 table_ready;
	u32 n, bit, c;

	if (!table_ready) {
		for (n = 0; n < 256; n++) {
			c = n;
			for (bit = 0; bit < 8; bit++)
				c = (c >> 1) ^ ((c & 1U) ? 0xedb88320U : 0U);
			table[n] = c;
		}
		table_ready = 1;
	}
	crc ^= 0xffffffffU;
	while (len--)
		crc = table[(crc ^ *p++) & 0xffU] ^ (crc >> 8);
	return crc ^ 0xffffffffU;
}

#ifdef PA220_WEB_HOST_TEST
extern struct spi_flash *pa220_host_flash_probe(void);
static struct spi_flash *pa220_web_uboot_flash(void)
{
	return pa220_host_flash_probe();
}
#else
/* v32: probe once per boot.  spi_flash_probe() allocates a new slave and
 * flash struct on every call (never freed) and prints "SF: Detected ..."
 * each time -- the v31 U-Boot write leaked and printed once per 64 KiB
 * chunk.  The handle stays valid for the life of U-Boot. */
static struct spi_flash *pa220_web_spi_handle;

/* v34c: the probe's "SF: Detected ..." line is captured (level 2). */
static int pa220_web_spi_probe_run(void *arg)
{
	(void)arg;
	pa220_web_spi_handle = spi_flash_probe(CONFIG_SF_DEFAULT_BUS,
					       CONFIG_SF_DEFAULT_CS,
					       CONFIG_SF_DEFAULT_SPEED,
					       CONFIG_SF_DEFAULT_MODE);
	return pa220_web_spi_handle ? 0 : -1;
}

static struct spi_flash *pa220_web_uboot_flash(void)
{
	static char noise[160];
	size_t len = 0;
	int rc;

	if (pa220_web_spi_handle)
		return pa220_web_spi_handle;
	noise[0] = 0;
	rc = call_func_capture(pa220_web_spi_probe_run, NULL, noise,
			       sizeof(noise), &len);
	if (len && (rc || pa220_web_log_level() >= 2))
		printf("%s%s", noise, noise[len - 1] == '\n' ? "" : "\n");
	return pa220_web_spi_handle;
}
#endif

/*
 * v32: erase one 64 KiB block with a single block-erase command (0xD8).
 * The board driver lists the W25Q128BV as SECT_4K, so sf->erase() would
 * issue sixteen 4 KiB sector erases (0x20) per chunk: datasheet typical
 * ~16 x 30-45 ms versus ~150 ms for one block erase.  Only taken when the
 * driver reports the standard 4 KiB command on a 64 KiB-sector part and the
 * offset is block aligned; the driver fields are restored afterwards, and
 * the erase timeout (SPI_FLASH_PAGE_ERASE_TIMEOUT, 5 s) covers the block
 * erase maximum.  Otherwise the driver's own erase runs unchanged.
 */
#define PA220_WEB_SF_CMD_ERASE_4K  0x20
#define PA220_WEB_SF_CMD_ERASE_64K 0xd8
static int pa220_web_spi_erase_block(struct spi_flash *sf, u32 off)
{
	u8 cmd = sf->erase_cmd;
	u32 size = sf->erase_size;
	int rc;

	if (sf->sector_size == PA220_WEB_UBOOT_CHUNK &&
	    cmd == PA220_WEB_SF_CMD_ERASE_4K && size == 4096 &&
	    !(off % PA220_WEB_UBOOT_CHUNK)) {
		sf->erase_cmd = PA220_WEB_SF_CMD_ERASE_64K;
		sf->erase_size = PA220_WEB_UBOOT_CHUNK;
	}
	rc = sf->erase(sf, off, PA220_WEB_UBOOT_CHUNK);
	sf->erase_cmd = cmd;
	sf->erase_size = size;
	return rc;
}

static void pa220_web_uboot_arm(const struct pa220_image_info *image)
{
	pa220_web_uboot_armed = 1;
	pa220_web_uboot_total = image->total_size;
	pa220_web_uboot_off = 0;
	pa220_web_uboot_done_ok = 0;
	pa220_web_uboot_t0 = 0;
	pa220_web_uboot_erase_ms = 0;
	pa220_web_uboot_write_ms = 0;
	pa220_web_uboot_verify_ms = 0;
	pa220_web_uboot_ram_crc =
		pa220_web_crc32(0, (const u8 *)pa220_web_install_base,
				(u32)pa220_web_uboot_total);
	sprintf(pa220_web_uboot_token, "APPLY-%08x", pa220_web_uboot_ram_crc);
	printf("[web] uboot plan armed total=%u confirm=%s\n",
	       (u32)pa220_web_uboot_total, pa220_web_uboot_token);
}

/* Shared install-object emitter for POST /result and GET /uboot/plan. */
static u32 pa220_web_uboot_json(char *buf, u32 cap, u32 n)
{
	u64 erase = ((pa220_web_uboot_total + PA220_WEB_UBOOT_CHUNK - 1) /
		     PA220_WEB_UBOOT_CHUNK) * PA220_WEB_UBOOT_CHUNK;

	n = pa220_web_json_append(buf, cap, n,
				  ",\"install\":{\"manifest\":\"%s\","
				  "\"mode\":\"uboot\",\"target_flash\":\"spi\","
				  "\"window_base\":%u,\"window_size\":%u,"
				  "\"erase_blocks\":%u,\"chunk\":%u,"
				  "\"payload_offset\":%u,\"payload_size\":%u,"
				  "\"payload_crc\":\"%08x\",\"ram_crc\":\"%08x\","
				  "\"applied\":%u,\"confirm\":\"%s\"}",
				  pa220_web_manifest.manifest_id,
				  (unsigned)PA220_WEB_UBOOT_BASE,
				  (unsigned)erase,
				  (unsigned)(erase / PA220_WEB_UBOOT_CHUNK),
				  (unsigned)PA220_WEB_UBOOT_CHUNK,
				  (unsigned)pa220_web_uboot_payload_offset,
				  (unsigned)pa220_web_uboot_payload_size,
				  pa220_web_uboot_payload_crc,
				  pa220_web_uboot_ram_crc,
				  (unsigned)pa220_web_uboot_off,
				  pa220_web_uboot_token);
	return n;
}

/* v29b: whole 64 KiB erase blocks of the image must stay inside the window. */
static int pa220_web_uboot_fits(u64 total)
{
	return total && ((total + PA220_WEB_UBOOT_CHUNK - 1) /
			 PA220_WEB_UBOOT_CHUNK) * PA220_WEB_UBOOT_CHUNK <=
		PA220_WEB_UBOOT_WINDOW;
}

static int pa220_web_build_uboot_result(const struct pa220_image_info *image)
{
	struct pa220_install_manifest manifest = pa220_web_manifest;
	u32 n = 0;

	if (!pa220_web_uboot_fits(image->total_size)) {
		printf("[web] uboot image %u bytes exceeds the 0x%x window\n",
		       (u32)image->total_size, (u32)PA220_WEB_UBOOT_WINDOW);
		return pa220_web_build_fail_json("too_large",
			"U-Boot image does not fit the SPI window");
	}
	if (!pa220_web_manifest_approved(&manifest))
		return pa220_web_build_fail_json(
			"unknown", "no approved install manifest");
	pa220_web_uboot_payload_offset = (u32)image->header_size;
	pa220_web_uboot_payload_size = (u32)image->payload_size;
	pa220_web_uboot_payload_crc = image->data_crc;
	pa220_web_uboot_arm(image);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{\"name\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  pa220_web_install_name[0] ?
				  pa220_web_install_name : "u-boot.bin");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"size\":%u,\"type\":\"%s\",\"reboot\":false",
				  (unsigned)pa220_web_install_bytes,
				  pa220_image_format_name(image->format));
	n = pa220_web_uboot_json(pa220_web_json_buf,
				 sizeof(pa220_web_json_buf), n);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* GET /uboot/plan: the armed plan (or an honest not_armed failure) so the
 * page can drive the confirm/apply loop without touching the manager. */
static int pa220_web_build_uboot_plan_response(void)
{
	u32 n = 0;

	if (!pa220_web_uboot_armed || !pa220_web_install_valid ||
	    !pa220_web_install_base)
		return pa220_web_build_fail_json(
			"not_armed", "no armed U-Boot upgrade plan");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{\"name\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  pa220_web_install_name[0] ?
				  pa220_web_install_name : "u-boot.bin");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"size\":%u,\"type\":\"%s\",\"reboot\":false",
				  (unsigned)pa220_web_install_bytes,
				  pa220_image_format_name(
					  PA220_IMAGE_OCTEON_BOOTLOADER));
	n = pa220_web_uboot_json(pa220_web_json_buf,
				 sizeof(pa220_web_json_buf), n);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* POST /uboot/apply: erase one block, write one chunk from RAM, read it
 * back; the last call verifies the whole window by CRC. */
static u8 pa220_web_uboot_verify[4096];
static int pa220_web_build_uboot_apply(void)
{
	struct pa220_web_form_fields fields;
	struct spi_flash *sf;
	u64 off, voff;
	u32 chunk, n, crc, got, t, t2;
	const u8 *base;
	int final;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	pa220_web_logf(2, "[web] uboot apply: recv confirm=%s offset=%s\n",
	       fields.confirm[0] ? fields.confirm : "<empty>",
	       fields.offset[0] ? fields.offset : "<empty>");
	if (!pa220_web_install_valid || !pa220_web_install_base ||
	    !pa220_web_install_bytes)
		return pa220_web_apply_fail("uboot",
			"not_armed", "no validated image in RAM");
	if (!pa220_web_uboot_armed) {
		if (pa220_web_uboot_done_ok && fields.confirm[0] &&
		    !strcmp(fields.confirm, pa220_web_uboot_token)) {
			u32 rn = pa220_web_json_append(
				pa220_web_json_buf,
				sizeof(pa220_web_json_buf), 0,
				"{\"status\":\"success\",\"info\":{"
			 "\"mode\":\"uboot_apply\",\"written\":0,"
			 "\"offset\":%u,\"next_offset\":%u,"
			 "\"done\":1,\"chunk_crc\":\"%08x\","
			 "\"ram_crc\":\"%08x\",\"verified\":1}}",
				(unsigned)pa220_web_uboot_total,
				(unsigned)pa220_web_uboot_total,
				pa220_web_uboot_final_crc,
				pa220_web_uboot_ram_crc);
			pa220_web_logf(2, "[web] uboot apply: replay done -- plan "
			       "already complete\n");
			if (!rn)
				return pa220_web_build_error_response();
			return pa220_web_build_buffered_response(
				&pa220_web_parser.request,
				200, "application/json",
				pa220_web_json_buf, rn);
		}
		return pa220_web_apply_fail("uboot",
			"not_armed", "no armed U-Boot upgrade plan");
	}
	if (strcmp(fields.confirm, pa220_web_uboot_token))
		return pa220_web_apply_fail("uboot",
			"confirm_mismatch",
			"type the confirm token exactly as shown");
	/* v33: no per-request parse + whole-image CRC any more (25 x 1.5 MiB
	 * per write).  Any upload that reserves the RAM load area disarms
	 * the plan first (pa220_web_install_invalidate), every chunk is
	 * byte-compared against RAM after writing, and the final window
	 * readback must match the CRC taken at arm time. */
	base = (const u8 *)pa220_web_install_base;
	if (!pa220_web_uboot_fits(pa220_web_uboot_total))
		return pa220_web_apply_fail("uboot", "too_large",
			"U-Boot image does not fit the SPI window");
	if (pa220_web_backup_parse_u64(fields.offset, &off) ||
	    off % PA220_WEB_UBOOT_CHUNK || off >= pa220_web_uboot_total)
		return pa220_web_apply_fail("uboot",
			"bad_offset",
			"offset must be 64KiB-aligned inside the window");
	chunk = (u32)(pa220_web_uboot_total - off);
	if (chunk > PA220_WEB_UBOOT_CHUNK)
		chunk = PA220_WEB_UBOOT_CHUNK;
	final = (off + chunk >= pa220_web_uboot_total);
	sf = pa220_web_uboot_flash();
	if (!sf || !sf->erase || !sf->write || !sf->read)
		return pa220_web_apply_fail("uboot",
			"flash_unavailable", "SPI flash probe failed");
	pa220_web_logf(2, "[web] uboot apply off=%u chunk=%u%s\n", (unsigned)off,
	       chunk, final ? " final" : "");
	t = (u32)get_timer(0);
	if (!off)
		pa220_web_uboot_t0 = t;
	if (pa220_web_spi_erase_block(sf, (u32)(PA220_WEB_UBOOT_BASE + off)))
		return pa220_web_apply_fail("uboot",
			"erase_failed", "block erase failed");
	t2 = (u32)get_timer(0);
	pa220_web_uboot_erase_ms += t2 - t;
	if (sf->write(sf, (u32)(PA220_WEB_UBOOT_BASE + off), chunk,
		      base + off))
		return pa220_web_apply_fail("uboot",
			"write_failed", "chunk write failed");
	t = (u32)get_timer(0);
	pa220_web_uboot_write_ms += t - t2;
	/* Chunk readback: byte-compare against the RAM source. */
	for (voff = 0; voff < chunk; voff += sizeof(pa220_web_uboot_verify)) {
		got = chunk - (u32)voff > sizeof(pa220_web_uboot_verify) ?
		      (u32)sizeof(pa220_web_uboot_verify) :
		      chunk - (u32)voff;
		if (sf->read(sf, (u32)(PA220_WEB_UBOOT_BASE + off + voff),
			     got, pa220_web_uboot_verify) ||
		    memcmp(pa220_web_uboot_verify, base + off + voff, got))
			return pa220_web_apply_fail("uboot",
				"verify_failed",
				"chunk readback differs from RAM image");
	}
	crc = pa220_web_crc32(0, base + off, chunk);
	if (final) {
		u32 total_crc = 0;

		for (voff = 0; voff < pa220_web_uboot_total;
		     voff += sizeof(pa220_web_uboot_verify)) {
			got = pa220_web_uboot_total - voff >
			      sizeof(pa220_web_uboot_verify) ?
			      (u32)sizeof(pa220_web_uboot_verify) :
			      (u32)(pa220_web_uboot_total - voff);
			if (sf->read(sf, (u32)(PA220_WEB_UBOOT_BASE + voff),
				     got, pa220_web_uboot_verify))
				return pa220_web_apply_fail("uboot",
					"verify_failed",
					"final readback failed");
			total_crc = pa220_web_crc32(total_crc,
						    pa220_web_uboot_verify,
						    got);
		}
		if (total_crc != pa220_web_uboot_ram_crc)
			return pa220_web_apply_fail("uboot",
				"verify_failed",
				"window CRC differs from RAM image");
		pa220_web_uboot_done_ok = 1;
		pa220_web_uboot_final_crc = crc;
		pa220_web_uboot_armed = 0; /* one armed plan, one window */
		t2 = (u32)get_timer(0);
		pa220_web_uboot_verify_ms += t2 - t;
		printf("[web] uboot written: %u bytes in %u ms "
		       "(erase %u ms, write %u ms, verify %u ms), "
		       "verified crc=%08x\n",
		       (u32)pa220_web_uboot_total, t2 - pa220_web_uboot_t0,
		       pa220_web_uboot_erase_ms, pa220_web_uboot_write_ms,
		       pa220_web_uboot_verify_ms, total_crc);
		if (pa220_web_apply_reboot) {
			pa220_web_apply_reboot = 0;
			pa220_web_reboot_pending = 1;
			pa220_web_reboot_deadline = 0;
			puts("[web] auto_reboot: reset follows once the "
			     "apply response drains\n");
		}
	} else {
		pa220_web_uboot_verify_ms += (u32)get_timer(0) - t;
	}
	pa220_web_uboot_off = off + chunk;
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), 0,
				  "{\"status\":\"success\",\"info\":{"
				  "\"mode\":\"uboot_apply\",\"written\":%u,"
				  "\"offset\":%u,\"next_offset\":%u,"
				  "\"done\":%u,\"chunk_crc\":\"%08x\","
				  "\"ram_crc\":\"%08x\",\"verified\":%u}}",
				  chunk, (unsigned)off,
				  (unsigned)pa220_web_uboot_off, final ? 1 : 0,
				  crc, pa220_web_uboot_ram_crc,
				  final ? 1 : 0);
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* ================= K8: eMMC install writer =================
 * The /result dry-run plan stays read-only by contract; arming only
 * records state.  Writing happens exclusively through POST /mmc/apply,
 * one 512 KiB chunk per call (v26), each call re-checking the literal token
 * the plan handed out and verifying the chunk by readback; the final
 * call CRC-checks the whole written region.  The first device-side run
 * stays under the DECISIONS.md:274 per-item authorisation protocol. */
#ifndef PA220_WEB_HOST_TEST
/* pa220_web_mmc_dev() (device) is defined with the storage scan above. */
#else
extern struct block_dev_desc *pa220_host_mmc_dev(void);
static struct block_dev_desc *pa220_web_mmc_dev(void)
{
	return pa220_host_mmc_dev();
}
#endif

/* ================= v34: installed systems and boot selection ============
 * A1: read-only scan of every partition for something bootoctlinux can
 * start: an ext2/3/4 filesystem carrying the OpenWrt kernel
 * (/boot/vmlinux.oct3-mp for a p3 install, /vmlinux.oct3-mp for the
 * original p1 layout, each optionally with a .bak copy), or a raw ELF
 * written at the partition start by the firmware page.
 * A3: the kernel's built-in "CMDLINE:" root=.  OpenWrt's leading '-'
 * makes that command line REPLACE the bootargs U-Boot passes, so a kernel
 * built for p2 mounts p2 wherever it was loaded from.
 * A2: POST /boot/plan -> token -> POST /boot/apply saves the chosen
 * system's bootcmd and reads it back.  A4: "pa220boot" loads an ext
 * kernel and fixes root= in RAM.  Nothing in the scan writes. */
#define PA220_WEB_BOOT_ADDR 0x21000000UL
#define PA220_WEB_BOOT_TAIL "bootoctlinux 0x21000000 numcores=4 endbootargs"
/* pa220boot loads at most this much (the kernel is ~20 MiB). */
#define PA220_WEB_BOOT_MAX (128u * 1024u * 1024u)
enum {
	PA220_WEB_FS_NONE = 0,
	PA220_WEB_FS_EXT2,
	PA220_WEB_FS_EXT3,
	PA220_WEB_FS_EXT4,
	PA220_WEB_FS_SWAP,
	PA220_WEB_FS_ELF
};
static const char *const pa220_web_fs_names[] = {
	"", "ext2", "ext3", "ext4", "swap", "elf"
};
static const char *const pa220_web_kernel_paths[] = {
	"/boot/vmlinux.oct3-mp", "/vmlinux.oct3-mp"
};
#define PA220_WEB_KERNEL_PATHS 2u
/* ext incompat features the U-Boot 2013 ext4 reader copes with:
 * filetype 0x2, recover 0x4 (read without journal replay), extents
 * 0x40, mmp 0x100, flex_bg 0x200.  64bit (0x80) changes the group
 * descriptor size the reader hard-codes, so such a filesystem is listed
 * but never opened. */
#define PA220_WEB_EXT_INCOMPAT_OK 0x346u
/* CMDLINE window read from a kernel (the marker sits in head.S, a few
 * KiB into the ELF). */
#define PA220_WEB_SYS_PROBE 16384u

struct pa220_web_sysent {
	u32 index;
	u64 start_lba;
	u64 sectors;
	u8 fs;
	u8 readable;   /* ext: U-Boot's reader can open it */
	u8 kernel;     /* 0: none, else 1 + pa220_web_kernel_paths[] index */
	u8 bak;        /* <kernel>.bak exists too */
	u8 patchable;  /* exactly one "CMDLINE:-root=/dev/mmcblk0p<d>" */
	u32 elf_sectors;
	u32 root_part; /* N of root=/dev/mmcblk0pN, 0: other / none */
	char label[PA220_PART_LABEL_MAX];
	char root[40];
};
static struct pa220_web_sysent pa220_web_sys[PA220_PART_MAX];
static u32 pa220_web_sys_count;
static union {
	u8 b[PA220_WEB_SYS_PROBE];
	u64 pad[PA220_WEB_SYS_PROBE / 8u];
} pa220_web_sys_buf;
/* A2: the armed /boot/plan (one at a time). */
static char pa220_web_bootsel_cmd[320];
static char pa220_web_bootsel_token[24];
static u8 pa220_web_bootsel_armed;

static int pa220_web_read_sectors(u64 lba, u32 count, u8 *buf)
{
	block_dev_desc_t *d = pa220_web_mmc_dev();

	if (!d || !d->block_read || d->blksz != 512 ||
	    lba + count > (u64)d->lba)
		return -1;
	return d->block_read(d->dev, (lbaint_t)lba, (lbaint_t)count, buf) ==
	       (unsigned long)count ? 0 : -1;
}

static u32 pa220_web_le32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
	       ((u32)p[3] << 24);
}

static u64 pa220_web_rd(const u8 *p, u32 n, int be)
{
	u64 v = 0;
	u32 i;

	for (i = 0; i < n; i++)
		v |= (u64)p[be ? i : n - 1u - i] << (8u * (n - 1u - i));
	return v;
}

/* What sits at the start of a partition.  Reads at most three sectors;
 * `sector` is scratch and holds the ext superblock (first half) when an
 * ext filesystem is reported. */
static u8 pa220_web_part_fs(u64 start, u64 sectors, u8 *readable,
			    u8 *sector)
{
	u32 compat, incompat, ro;

	*readable = 0;
	if (sectors < 8 || pa220_web_read_sectors(start + 2ULL, 1, sector))
		return PA220_WEB_FS_NONE;
	if (sector[0x38] == 0x53 && sector[0x39] == 0xef) {
		compat = pa220_web_le32(sector + 0x5c);
		incompat = pa220_web_le32(sector + 0x60);
		ro = pa220_web_le32(sector + 0x64);
		*readable = (u8)!(incompat & ~PA220_WEB_EXT_INCOMPAT_OK);
		/* extents / 64bit / flex_bg, or huge_file / gdt_csum /
		 * dir_nlink / extra_isize / metadata_csum: ext4 */
		if ((incompat & 0x2c0u) || (ro & 0x478u))
			return PA220_WEB_FS_EXT4;
		return (compat & 0x4u) ? PA220_WEB_FS_EXT3 : PA220_WEB_FS_EXT2;
	}
	if (pa220_web_read_sectors(start, 1, sector))
		return PA220_WEB_FS_NONE;
	if (sector[0] == 0x7f && sector[1] == 'E' && sector[2] == 'L' &&
	    sector[3] == 'F')
		return PA220_WEB_FS_ELF;
	if (!pa220_web_read_sectors(start + 7ULL, 1, sector) &&
	    !memcmp(sector + 502, "SWAPSPACE2", 10))
		return PA220_WEB_FS_SWAP;
	return PA220_WEB_FS_NONE;
}

/* /api/storage "fs" column. */
static const char *pa220_web_part_fs_name(u64 start, u64 sectors)
{
	u8 readable;

	return pa220_web_fs_names[pa220_web_part_fs(start, sectors, &readable,
						    pa220_web_sys_buf.b)];
}

/* A6: refuse a raw firmware write over an ext filesystem unless the form
 * ticked overwrite_fs.  Returns 0 when the write may proceed. */
static int pa220_web_target_fs_guard(u32 index, u64 start, u64 sectors,
				     const char *overwrite)
{
	static char msg[128];
	char label[17];
	u8 readable, fs;
	u32 i;

	if (!strcmp(overwrite, "true") || !strcmp(overwrite, "1"))
		return 0;
	fs = pa220_web_part_fs(start, sectors, &readable, pa220_web_sys_buf.b);
	if (fs < PA220_WEB_FS_EXT2 || fs > PA220_WEB_FS_EXT4)
		return 0;
	for (i = 0; i < 16u && pa220_web_sys_buf.b[0x78 + i]; i++) {
		u8 c = pa220_web_sys_buf.b[0x78 + i];

		label[i] = (char)((c >= 0x20 && c < 0x7f && c != '"' &&
				   c != '\\') ? c : '_');
	}
	label[i] = 0;
	printf("[web] result refused: p%u holds an %s filesystem\n", index,
	       pa220_web_fs_names[fs]);
	snprintf(msg, sizeof(msg), "p%u holds an %s filesystem%s%s%s: tick "
		 "the overwrite box to replace it", index,
		 pa220_web_fs_names[fs], label[0] ? " (label " : "", label,
		 label[0] ? ")" : "");
	pa220_web_build_fail_json("fs_present", msg);
	return -1;
}

/* Bytes an ELF occupies, from the header tables inside `len` (program
 * segments and the section header table); 0 when they do not fit. */
static u64 pa220_web_elf_bytes(const u8 *b, u32 len)
{
	int c64, be;
	u64 phoff, shoff, end, off, fsz;
	u32 phent, phnum, shent, shnum, i;

	if (len < 64 || memcmp(b, "\177ELF", 4) || b[4] < 1 || b[4] > 2)
		return 0;
	c64 = b[4] == 2;
	be = b[5] == 2;
	if (c64) {
		phoff = pa220_web_rd(b + 32, 8, be);
		shoff = pa220_web_rd(b + 40, 8, be);
		phent = (u32)pa220_web_rd(b + 54, 2, be);
		phnum = (u32)pa220_web_rd(b + 56, 2, be);
		shent = (u32)pa220_web_rd(b + 58, 2, be);
		shnum = (u32)pa220_web_rd(b + 60, 2, be);
	} else {
		phoff = pa220_web_rd(b + 28, 4, be);
		shoff = pa220_web_rd(b + 32, 4, be);
		phent = (u32)pa220_web_rd(b + 42, 2, be);
		phnum = (u32)pa220_web_rd(b + 44, 2, be);
		shent = (u32)pa220_web_rd(b + 46, 2, be);
		shnum = (u32)pa220_web_rd(b + 48, 2, be);
	}
	end = shnum ? shoff + (u64)shent * shnum : 0;
	if (phent < (c64 ? 56u : 32u) || !phnum)
		return 0;
	for (i = 0; i < phnum; i++) {
		u64 o = phoff + (u64)i * phent;

		if (o + phent > len)
			return 0;
		off = c64 ? pa220_web_rd(b + o + 8, 8, be) :
			    pa220_web_rd(b + o + 4, 4, be);
		fsz = c64 ? pa220_web_rd(b + o + 32, 8, be) :
			    pa220_web_rd(b + o + 16, 4, be);
		if (off + fsz > end)
			end = off + fsz;
	}
	return end;
}

static const u8 *pa220_web_find(const u8 *b, u32 len, const char *pat)
{
	u32 pl = (u32)strlen(pat), i;

	for (i = 0; i + pl <= len; i++)
		if (b[i] == (u8)pat[0] && !memcmp(b + i, pat, pl))
			return b + i;
	return NULL;
}

/* A4: offset of the partition digit when
 * "CMDLINE:-root=/dev/mmcblk0p<d>" occurs exactly once in the image, d is
 * one digit 1-9 and a space or NUL follows; -1 otherwise (absent,
 * ambiguous or an unexpected form -- then nothing is patched). */
static long pa220_web_root_digit(const u8 *b, u32 len)
{
	static const char pat[] = "CMDLINE:-root=/dev/mmcblk0p";
	const u32 pl = sizeof(pat) - 1u;
	long at = -1;
	u32 i;

	for (i = 0; i + pl + 2u <= len; i++) {
		if (b[i] != 'C' || memcmp(b + i, pat, pl))
			continue;
		if (at >= 0 || b[i + pl] < '1' || b[i + pl] > '9' ||
		    (b[i + pl + 1u] != ' ' && b[i + pl + 1u]))
			return -1;
		at = (long)(i + pl);
	}
	return at;
}

/* A3: root= from the first "CMDLINE:" block of a kernel window. */
static void pa220_web_cmdline_root(const u8 *b, u32 len,
				   struct pa220_web_sysent *e)
{
	const u8 *c = pa220_web_find(b, len, "CMDLINE:");
	u32 at, end, n = 0, k;

	e->root[0] = 0;
	e->root_part = 0;
	e->patchable = (u8)(pa220_web_root_digit(b, len) >= 0);
	if (!c)
		return;
	at = (u32)(c - b) + 8u;
	end = at + 512u < len ? at + 512u : len;
	if (at < end && b[at] == '-')
		at++;
	while (at < end && b[at]) {
		if ((at == 0 || b[at - 1] == ' ' || b[at - 1] == '-' ||
		     b[at - 1] == ':') && at + 5u <= end &&
		    !memcmp(b + at, "root=", 5)) {
			at += 5u;
			while (at < end && b[at] && b[at] != ' ' &&
			       n + 1u < sizeof(e->root))
				e->root[n++] = (char)b[at++];
			e->root[n] = 0;
			break;
		}
		at++;
	}
	if (n > 13u && !memcmp(e->root, "/dev/mmcblk0p", 13)) {
		for (k = 13; k < n; k++) {
			if (e->root[k] < '0' || e->root[k] > '9') {
				e->root_part = 0;
				break;
			}
			e->root_part = e->root_part * 10u +
				       (u32)(e->root[k] - '0');
		}
	}
}

/* Read up to `cap` bytes of an ext file into buf (cap 0: size only).
 * Returns the bytes read (or the size), -1 when absent / unreadable. */
#ifndef PA220_WEB_HOST_TEST
static int pa220_web_ext_read(u32 part, const char *path, u8 *buf, u32 cap)
{
	block_dev_desc_t *d = pa220_web_mmc_dev();
	disk_partition_t info;
	int len;

	if (!d || get_partition_info(d, (int)part, &info))
		return -1;
	ext4fs_set_blk_dev(d, &info);
	if (!ext4fs_mount(info.size)) {
		ext4fs_close();
		return -2; /* not mountable: the scan stops probing it */
	}
	len = ext4fs_open(path);
	if (len >= 0 && cap)
		len = ext4fs_read((char *)buf,
				  (u32)len < cap ? (unsigned)len : cap);
	ext4fs_close();
	return len;
}
#else
/* Host: the harness may provide a fake filesystem. */
int (*pa220_host_ext_read)(u32 part, const char *path, u8 *buf, u32 cap);

static int pa220_web_ext_read(u32 part, const char *path, u8 *buf, u32 cap)
{
	return pa220_host_ext_read ? pa220_host_ext_read(part, path, buf, cap) :
	       -1;
}
#endif

/* A1: scan every partition (see the block comment above). */
static int pa220_web_sys_scan_run(void *arg)
{
	static struct pa220_partition_table t;
	u8 *buf = pa220_web_sys_buf.b;
	char bak[40];
	u32 i, k;
	int n;

	pa220_web_sys_count = 0;
	if (pa220_web_storage_scan(&t) || t.status != PA220_PT_OK)
		return -1;
	pa220_web_storage_names(&t, pa220_web_part_names);
	for (i = 0; i < t.count && i < PA220_PART_MAX; i++) {
		const struct pa220_partition *p = &t.parts[i];
		struct pa220_web_sysent *e = &pa220_web_sys[i];

		memset(e, 0, sizeof(*e));
		e->index = p->index;
		e->start_lba = p->start_lba;
		e->sectors = p->sectors;
		memcpy(e->label, pa220_web_part_names[i], sizeof(e->label));
		e->label[sizeof(e->label) - 1] = 0;
		e->fs = pa220_web_part_fs(p->start_lba, p->sectors,
					  &e->readable, buf);
		if (e->fs == PA220_WEB_FS_ELF && p->sectors >=
		    PA220_WEB_SYS_PROBE / 512u &&
		    !pa220_web_read_sectors(p->start_lba,
					    PA220_WEB_SYS_PROBE / 512u, buf)) {
			u64 bytes = pa220_web_elf_bytes(buf,
							PA220_WEB_SYS_PROBE);

			if (bytes && bytes <= p->sectors * 512ULL)
				e->elf_sectors = (u32)((bytes + 511ULL) /
						       512ULL);
			pa220_web_cmdline_root(buf, PA220_WEB_SYS_PROBE, e);
		} else if (e->fs >= PA220_WEB_FS_EXT2 &&
			   e->fs <= PA220_WEB_FS_EXT4 && e->readable) {
			for (k = 0; k < PA220_WEB_KERNEL_PATHS && !e->kernel;
			     k++) {
				n = pa220_web_ext_read(p->index,
						       pa220_web_kernel_paths[k],
						       buf, PA220_WEB_SYS_PROBE);
				if (n == -2) {
					e->readable = 0;
					break;
				}
				if (n <= 0)
					continue;
				e->kernel = (u8)(k + 1u);
				pa220_web_cmdline_root(buf, (u32)n, e);
				sprintf(bak, "%s.bak", pa220_web_kernel_paths[k]);
				e->bak = (u8)(pa220_web_ext_read(p->index, bak,
								 NULL, 0) > 0);
			}
		}
		pa220_web_sys_count = i + 1u;
	}
	(void)arg;
	return 0;
}

/* The ext driver prints on every partition it cannot mount; keep that
 * off the console (level 2 shows it) and time the scan (level 1). */
static int pa220_web_sys_scan(void)
{
	static char noise[512];
	size_t len = 0;
	u32 t0 = (u32)get_timer(0);
	int rc;

	rc = call_func_capture(pa220_web_sys_scan_run, NULL, noise,
			       sizeof(noise), &len);
	pa220_web_logf(1, "[web] systems scan: %u partitions in %u ms\n",
		       pa220_web_sys_count, (u32)get_timer(0) - t0);
	if (len)
		pa220_web_logf(2, "[web] systems scan driver output:\n%s%s",
			       noise, noise[len - 1] == '\n' ? "" : "\n");
	return rc;
}

static const struct pa220_web_sysent *pa220_web_sys_find(u32 index)
{
	u32 i;

	for (i = 0; i < pa220_web_sys_count; i++)
		if (pa220_web_sys[i].index == index)
			return &pa220_web_sys[i];
	return NULL;
}

/* A2: the bootcmd for one scanned system; fix selects pa220boot (A4).
 * Same "a || b; c" hush form as CONFIG_BOOTCOMMAND (a short-circuit
 * skips to the next ';').  Returns -1 when nothing there is bootable. */
static int pa220_web_sys_bootcmd(const struct pa220_web_sysent *e, int fix,
				 char *out, u32 cap)
{
	const char *k;

	out[0] = 0;
	if (e->fs == PA220_WEB_FS_ELF && e->elf_sectors) {
		snprintf(out, cap, "mmc read 0x21000000 0x%llx 0x%x && "
			 PA220_WEB_BOOT_TAIL " mem=0",
			 (unsigned long long)e->start_lba, e->elf_sectors);
		return 0;
	}
	if (!e->kernel)
		return -1;
	k = pa220_web_kernel_paths[e->kernel - 1u];
	if (fix)
		snprintf(out, cap, "pa220boot mmc 0:%u %s", e->index, k);
	else if (e->bak)
		snprintf(out, cap, "ext4load mmc 0:%u 0x21000000 %s || "
			 "ext4load mmc 0:%u 0x21000000 %s.bak; "
			 PA220_WEB_BOOT_TAIL, e->index, k, e->index, k);
	else
		snprintf(out, cap, "ext4load mmc 0:%u 0x21000000 %s && "
			 PA220_WEB_BOOT_TAIL, e->index, k);
	return 0;
}

/* GET /api/systems: the A1 scan + A3 root= + ready-made bootcmds. */
static int pa220_web_build_systems_response(void)
{
	static char cmd[320];
	const char *cur = getenv("bootcmd");
	u32 i, n = 0, first = 1;

	if (pa220_web_sys_scan())
		return pa220_web_build_fail_json("storage_unavailable",
						 "partition inventory unreadable");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{\"current\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  cur ? cur : "");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"systems\":[");
	for (i = 0; i < pa220_web_sys_count; i++) {
		const struct pa220_web_sysent *e = &pa220_web_sys[i];

		if (e->fs == PA220_WEB_FS_NONE || e->fs == PA220_WEB_FS_SWAP)
			continue;
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  "%s{\"index\":%u,\"label\":",
					  first ? "" : ",", e->index);
		first = 0;
		n = pa220_web_json_string(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  e->label);
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  ",\"start_lba\":%llu,\"sectors\":%llu,"
					  "\"fs\":\"%s\",\"readable\":%u,"
					  "\"kernel\":\"%s\",\"bak\":%u,"
					  "\"elf_sectors\":%u,\"root\":",
					  (unsigned long long)e->start_lba,
					  (unsigned long long)e->sectors,
					  pa220_web_fs_names[e->fs],
					  (u32)e->readable,
					  e->kernel ? pa220_web_kernel_paths
					  [e->kernel - 1u] : "",
					  (u32)e->bak, e->elf_sectors);
		n = pa220_web_json_string(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  e->root);
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  ",\"root_part\":%u,\"patchable\":%u,"
					  "\"bootcmd\":", e->root_part,
					  (u32)e->patchable);
		if (pa220_web_sys_bootcmd(e, 0, cmd, sizeof(cmd)))
			cmd[0] = 0;
		n = pa220_web_json_string(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n, cmd);
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  ",\"bootcmd_fix\":");
		if (e->fs == PA220_WEB_FS_ELF ||
		    pa220_web_sys_bootcmd(e, 1, cmd, sizeof(cmd)))
			cmd[0] = 0;
		n = pa220_web_json_string(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n, cmd);
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n, "}");
	}
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "]}}");
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* POST /boot/plan (target=N, fix_root=1|0): re-scan, build the bootcmd
 * and hand out its token.  Nothing is written here. */
static int pa220_web_build_boot_plan(void)
{
	struct pa220_web_form_fields fields;
	const struct pa220_web_sysent *e;
	const char *cur;
	u32 target = 0, i, n;
	int fix;

	pa220_web_bootsel_armed = 0;
	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	for (i = 0; fields.target[i]; i++) {
		if (fields.target[i] < '0' || fields.target[i] > '9')
			return pa220_web_apply_fail("boot", "bad_target",
						    "invalid partition");
		target = target * 10u + (u32)(fields.target[i] - '0');
	}
	if (pa220_web_sys_scan())
		return pa220_web_apply_fail("boot", "storage_unavailable",
					    "partition inventory unreadable");
	e = target ? pa220_web_sys_find(target) : NULL;
	fix = !strcmp(fields.fix_root, "1") || !strcmp(fields.fix_root, "true");
	if (!e || pa220_web_sys_bootcmd(e, fix && e->fs != PA220_WEB_FS_ELF,
					pa220_web_bootsel_cmd,
					sizeof(pa220_web_bootsel_cmd)))
		return pa220_web_apply_fail("boot", "no_system",
					    "no bootable system on that partition");
	sprintf(pa220_web_bootsel_token, "BOOT-%08x",
		pa220_web_crc32(0, (const u8 *)pa220_web_bootsel_cmd,
				(u32)strlen(pa220_web_bootsel_cmd)));
	pa220_web_bootsel_armed = 1;
	cur = getenv("bootcmd");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), 0,
				  "{\"status\":\"success\",\"info\":{"
				  "\"index\":%u,\"bootcmd\":", e->index);
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  pa220_web_bootsel_cmd);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, ",\"current\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, cur ? cur : "");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"confirm\":\"%s\"}}", pa220_web_bootsel_token);
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* POST /boot/apply (confirm=<token>): setenv + saveenv + read-back. */
static int pa220_web_build_boot_apply(void)
{
	struct pa220_web_form_fields fields;
	const char *now;
	u32 n;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	if (!pa220_web_bootsel_armed)
		return pa220_web_apply_fail("boot", "not_planned",
					    "no boot selection planned");
	if (strcmp(fields.confirm, pa220_web_bootsel_token))
		return pa220_web_apply_fail("boot", "confirm_mismatch",
					    "boot token mismatch");
	pa220_web_bootsel_armed = 0;
	if (setenv("bootcmd", pa220_web_bootsel_cmd) || pa220_web_saveenv())
		return pa220_web_apply_fail("boot", "save_failed",
					    "setenv/saveenv failed");
	now = getenv("bootcmd");
	if (!now || strcmp(now, pa220_web_bootsel_cmd))
		return pa220_web_apply_fail("boot", "readback_failed",
					    "bootcmd read-back differs");
	printf("[web] bootcmd -> %s\n", pa220_web_bootsel_cmd);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), 0,
				  "{\"status\":\"success\",\"info\":{"
				  "\"verified\":1,\"bootcmd\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, now);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* A4 core: load <file> (then <file>.bak; no file: the standard kernel
 * paths) from ext partition `part` into buf, then point the kernel's own
 * root= at `part` when "CMDLINE:-root=/dev/mmcblk0p<d>" occurs exactly
 * once.  Returns the loaded size, -1 when no kernel was found.  The file
 * on disk is never modified. */
static int pa220_web_boot_load(u32 part, const char *file, u8 *buf, u32 cap)
{
	char name[96];
	const char *got = NULL;
	long at;
	int len = -1;
	u32 k;

	if (file && strlen(file) + 5u > sizeof(name))
		return -1;
	for (k = 0; k < 4u && len <= 0; k++) {
		if (file)
			sprintf(name, k ? "%s.bak" : "%s", file);
		else
			sprintf(name, (k & 1u) ? "%s.bak" : "%s",
				pa220_web_kernel_paths[k >> 1]);
		if (file && k > 1u)
			break;
		len = pa220_web_ext_read(part, name, buf, cap);
		if (len > 0)
			got = name;
	}
	if (len <= 0 || !got)
		return -1;
	printf("[boot] loaded mmc 0:%u %s (%d bytes)\n", part, got,
	       len);
	at = pa220_web_root_digit(buf, (u32)len);
	if (at < 0) {
		printf("[boot] root= left as built (no single "
		       "CMDLINE:-root=/dev/mmcblk0pN)\n");
	} else if (part >= 1u && part <= 9u &&
		   buf[at] != (u8)('0' + part)) {
		printf("[boot] root=/dev/mmcblk0p%c -> "
		       "/dev/mmcblk0p%u (RAM only)\n", buf[at], part);
		buf[at] = (u8)('0' + part);
	}
	return len;
}

#ifndef PA220_WEB_HOST_TEST
/* pa220boot mmc 0:N [file]: see pa220_web_boot_load.  Runs at boot, not
 * inside the web service, so its serial lines carry "[boot]". */
static int do_pa220boot(cmd_tbl_t *cmdtp, int flag, int argc,
			char * const argv[])
{
	const char *dp;
	u32 part = 0;

	(void)cmdtp;
	(void)flag;
	if (argc < 3 || argc > 4 || strcmp(argv[1], "mmc") ||
	    strncmp(argv[2], "0:", 2))
		return CMD_RET_USAGE;
	for (dp = argv[2] + 2; *dp; dp++) {
		if (*dp < '0' || *dp > '9' || part > 99u)
			return CMD_RET_USAGE;
		part = part * 10u + (u32)(*dp - '0');
	}
	if (!part)
		return CMD_RET_USAGE;
	if (pa220_web_boot_load(part, argc > 3 ? argv[3] : NULL,
				(u8 *)PA220_WEB_BOOT_ADDR,
				PA220_WEB_BOOT_MAX) < 0) {
		printf("[boot] no kernel on mmc 0:%u\n", part);
		return CMD_RET_FAILURE;
	}
	return run_command(PA220_WEB_BOOT_TAIL, 0) ? CMD_RET_FAILURE :
	       CMD_RET_SUCCESS;
}

U_BOOT_CMD(pa220boot, 4, 0, do_pa220boot,
	   "boot an OpenWrt kernel from an ext partition",
	   "mmc 0:N [file]\n"
	   "    - ext4load <file> (then <file>.bak; default "
	   "/boot/vmlinux.oct3-mp,\n"
	   "      /vmlinux.oct3-mp) from partition N to 0x21000000, point a\n"
	   "      single built-in CMDLINE:-root=/dev/mmcblk0p<d> at N (RAM\n"
	   "      only), then bootoctlinux");
#else
/* Host: the A4 core for the harness (the command itself is device-only). */
int pa220_host_boot_load(u32 part, const char *file, u8 *buf, u32 cap)
{
	return pa220_web_boot_load(part, file, buf, cap);
}
#endif

/* Arm the writer from a successful eMMC plan (state only). */
static void pa220_web_mmc_arm(const struct pa220_image_info *image,
			      const struct pa220_install_plan *plan,
			      u32 payload_off, u32 payload_size)
{
	/* the RAM bytes are re-validated at every apply call */
	pa220_web_mmc_region_erased = 0;
	pa220_web_mmc_erase_skip = 0;
	pa220_web_mmc_final_crc = 0;
	pa220_web_mmc_set_bootcmd = 0;
	pa220_web_mmc_bootable = (u8)(image->format == PA220_IMAGE_ELF32 ||
				       image->format == PA220_IMAGE_ELF64);
	pa220_web_bootcmd_state = "none";
	pa220_web_bootcmd_value[0] = 0;
	pa220_web_mmc_armed = 1;
	pa220_web_mmc_payload_off = payload_off;
	pa220_web_mmc_payload_size = payload_size;
	pa220_web_mmc_start_lba = plan->items[0].target_start_lba;
	pa220_web_mmc_target_index = plan->items[0].partition_index;
	pa220_web_mmc_sectors = ((u64)payload_size + 511ULL) / 512ULL;
	pa220_web_mmc_off_bytes = 0;
	pa220_web_mmc_done_ok = 0;
	pa220_web_mmc_ram_crc =
		pa220_web_crc32(0,
				(const u8 *)pa220_web_install_base +
				payload_off, payload_size);
	sprintf(pa220_web_mmc_token, "APPLY-%08x", pa220_web_mmc_ram_crc);
	printf("[web] mmc plan armed lba=%llu sectors=%u confirm=%s\n",
	       (unsigned long long)pa220_web_mmc_start_lba,
	       (u32)pa220_web_mmc_sectors, pa220_web_mmc_token);
}

/* Shared armed-plan emitter for GET /mmc/plan. */
static int pa220_web_build_mmc_plan_response(void)
{
	u32 n = 0;

	if (!pa220_web_mmc_armed || !pa220_web_install_valid ||
	    !pa220_web_install_base)
		return pa220_web_build_fail_json(
			"not_armed", "no armed eMMC install plan");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{\"name\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  pa220_web_install_name[0] ?
				  pa220_web_install_name : "firmware.bin");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"size\":%u,\"reboot\":false,"
				  "\"install\":{\"manifest\":\"%s\","
				  "\"mode\":\"mmc\",\"target_flash\":\"mmc\","
				  "\"target_partition\":%u,\"start_lba\":%llu,"
				  "\"payload_offset\":%u,\"payload_size\":%u,"
				  "\"chunk_bytes\":%u,\"ram_crc\":\"%08x\","
				  "\"applied\":%llu,\"confirm\":\"%s\"}}}",
				  pa220_web_install_bytes,
				  pa220_web_manifest.manifest_id,
				  pa220_web_mmc_target_index,
				  (unsigned long long)pa220_web_mmc_start_lba,
				  pa220_web_mmc_payload_off,
				  pa220_web_mmc_payload_size,
				  PA220_WEB_MMC_CHUNK_SECTORS * 512u,
				  pa220_web_mmc_ram_crc,
				  (unsigned long long)pa220_web_mmc_off_bytes,
				  pa220_web_mmc_token);
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* P3-3: after the region verified, point bootcmd at it.  A failure is
 * only reported (the image is written); the page shows the command. */
/*
 * v33: disk-first boot command.  The installed OpenWrt (pa220-install /
 * sysupgrade: p1 ext3 with /vmlinux.oct3-mp, p2 ext4 root) is what the
 * board finally runs; the original U-Boot's CONFIG_BOOTCOMMAND loads it.
 * v32 only ever wrote "mmc read <slot> && bootoctlinux", so a disk system
 * was never booted, and a non-ELF write left bootcmd unset.  Same
 * "a || b; c" form as
 * CONFIG_BOOTCOMMAND -- this hush skips every pipe up to the next ';'
 * after a short-circuit, so "a || b && c" would not work; bootoctlinux
 * refuses a non-ELF load address and returns, so the chain falls through.
 */
#define PA220_WEB_DISK_BOOTCMD \
	"ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp || " \
	"ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp.bak; " \
	"bootoctlinux 0x21000000 numcores=4 endbootargs"

static void pa220_web_mmc_point_bootcmd(void)
{
	const char *now;

	/* ELF: disk system first, then the ELF just written (the RAM image /
	 * installer).  Anything else: the disk system only. */
	if (pa220_web_mmc_bootable)
		sprintf(pa220_web_bootcmd_value,
			PA220_WEB_DISK_BOOTCMD "; mmc read 0x21000000 0x%llx "
			"0x%llx && bootoctlinux 0x21000000 numcores=4 "
			"endbootargs mem=0",
			(unsigned long long)pa220_web_mmc_start_lba,
			(unsigned long long)pa220_web_mmc_sectors);
	else
		strcpy(pa220_web_bootcmd_value, PA220_WEB_DISK_BOOTCMD);
	if (setenv("bootcmd", pa220_web_bootcmd_value) || pa220_web_saveenv()) {
		pa220_web_bootcmd_state = "failed";
		printf("[web] bootcmd -> save FAILED\n");
		return;
	}
	now = getenv("bootcmd");
	if (!now || strcmp(now, pa220_web_bootcmd_value)) {
		pa220_web_bootcmd_state = "failed";
		printf("[web] bootcmd -> read-back differs\n");
		return;
	}
	pa220_web_bootcmd_state = "saved";
	printf("[web] bootcmd -> %s\n", pa220_web_bootcmd_value);
}

/* ,"bootcmd_state":"..","bootcmd":".." for the final apply replies. */
static u32 pa220_web_mmc_bootcmd_json(u32 n)
{
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"bootcmd_state\":\"%s\",\"bootcmd\":",
				  pa220_web_bootcmd_state);
	return pa220_web_json_string(pa220_web_json_buf,
				     sizeof(pa220_web_json_buf), n,
				     pa220_web_bootcmd_value);
}

/* K8 v25: the completed plan answers an apply that carries its own
 * token with the stored done payload.  The v24 device walk lost the
 * final done=1 response once (guard-vs-drain race, since fixed); the
 * page's automatic retry then hit the disarmed plan and surfaced a
 * bogus failure over an install that had actually verified.  This
 * replay makes any such straggler benign. */
static int pa220_web_build_mmc_done_replay(void)
{
	u32 n = pa220_web_json_append(pa220_web_json_buf,
				      sizeof(pa220_web_json_buf), 0,
				      "{\"status\":\"success\",\"info\":{"
				      "\"mode\":\"mmc_apply\",\"written\":0,"
				      "\"offset\":%llu,\"next_offset\":%llu,"
				      "\"done\":1,\"chunk_crc\":\"%08x\","
				      "\"ram_crc\":\"%08x\",\"verified\":1",
				      (unsigned long long)pa220_web_mmc_off_bytes,
				      (unsigned long long)pa220_web_mmc_off_bytes,
				      pa220_web_mmc_final_crc,
				      pa220_web_mmc_ram_crc);
	n = pa220_web_mmc_bootcmd_json(n);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* POST /mmc/apply: write one chunk from the validated RAM image to the
 * planned eMMC range, read it back, and report. */
static u8 pa220_web_mmc_verify[65536]; /* K8 v25: 16x fewer read calls */
static int pa220_web_build_mmc_apply(void)
{
	struct pa220_web_form_fields fields;
	struct block_dev_desc *d;
	u64 off, lba, voff;
	u32 chunk, n, crc, got, take, write_ms, verify_ms, t0;
	const u8 *base;
	int final;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	pa220_web_logf(2, "[web] mmc apply: recv confirm=%s offset=%s\n",
	       fields.confirm[0] ? fields.confirm : "<empty>",
	       fields.offset[0] ? fields.offset : "<empty>");
	if (!pa220_web_install_valid || !pa220_web_install_base ||
	    !pa220_web_install_bytes)
		return pa220_web_apply_fail("mmc",
			"not_armed", "no validated image in RAM");
	if (!pa220_web_mmc_armed) {
		if (pa220_web_mmc_done_ok && fields.confirm[0] &&
		    !strcmp(fields.confirm, pa220_web_mmc_token)) {
			pa220_web_logf(2, "[web] mmc apply: replay done -- plan "
			       "already complete\n");
			return pa220_web_build_mmc_done_replay();
		}
		return pa220_web_apply_fail("mmc",
			"not_armed", "no armed eMMC install plan");
	}
	if (strcmp(fields.confirm, pa220_web_mmc_token))
		return pa220_web_apply_fail("mmc",
			"confirm_mismatch",
			"type the confirm token exactly as shown");
	/* v33: the per-request parse + whole-payload CRC is gone -- the v32
	 * device log wrote a 48 MiB image as 94 requests, each re-reading
	 * all 48 MiB.  Uploads disarm the plan when they reserve RAM
	 * (pa220_web_install_invalidate); chunk readback compares against
	 * RAM and the final region CRC must equal the CRC taken at arm. */
	base = (const u8 *)pa220_web_install_base +
	       pa220_web_mmc_payload_off;
	if (pa220_web_backup_parse_u64(fields.offset, &off) ||
	    off % 512ULL || off >= pa220_web_mmc_payload_size)
		return pa220_web_apply_fail("mmc",
			"bad_offset",
			"offset must be 512-aligned inside the payload");
	if (!off)
		pa220_web_mmc_t0 = (u32)get_timer(0);
	chunk = pa220_web_mmc_payload_size - (u32)off;
	if (chunk > PA220_WEB_MMC_CHUNK_SECTORS * 512u)
		chunk = PA220_WEB_MMC_CHUNK_SECTORS * 512u;
	write_ms = 0;
	verify_ms = 0;
	d = pa220_web_mmc_dev();
	http_handler_storage_invalidate(); /* v31: labels/table may change */
	if (!d || !d->block_write || !d->block_read || d->blksz != 512)
		return pa220_web_apply_fail("mmc",
			"flash_unavailable", "eMMC device not available");
	/* K8 v25/v26: erase the planned span once, on the first authorised
	 * chunk, before anything programs it.  Drivers without an erase
	 * op keep the old overwrite behaviour (the write loop itself is
	 * unaffected; the card just pays the read-erase-program cost). */
	/* v34: erase only the whole erase groups inside the payload --
	 * start rounded UP, end rounded DOWN to the group size.  The card
	 * snaps an unaligned range outwards (into the neighbouring
	 * partitions); an aligned one it erases exactly.  The partial
	 * groups at both ends are programmed over.  No whole group
	 * inside: no erase. */
	if (!pa220_web_mmc_region_erased && !pa220_web_mmc_erase_skip &&
	    d->block_erase) {
		u64 g = PA220_WEB_MMC_ERASE_GROUP_SECTORS;
		u64 es = (pa220_web_mmc_start_lba + g - 1ULL) / g * g;
		u64 ee = (pa220_web_mmc_start_lba +
			  (pa220_web_mmc_payload_size + 511ULL) / 512ULL) /
			 g * g;
		u32 t0 = (u32)get_timer(0);

		if (ee <= es) {
			pa220_web_mmc_erase_skip = 1;
			pa220_web_logf(1, "[web] mmc erase skipped: no whole erase group "
			       "inside the payload\n");
		} else {
			pa220_web_logf(1, "[web] mmc region erase lba=%llu sectors=%llu\n",
			       (unsigned long long)es,
			       (unsigned long long)(ee - es));
			if (d->block_erase(d->dev, (lbaint_t)es,
					   (lbaint_t)(ee - es)) !=
			    (unsigned long)(ee - es))
				return pa220_web_apply_fail("mmc",
					"erase_failed", "region erase failed");
			pa220_web_mmc_region_erased = 1;
			pa220_web_logf(1, "[web] mmc region erased (%ums)\n",
			       (u32)get_timer(0) - t0);
		}
	}
	/* Whole sectors except a short tail: pad the tail sector with
	 * zeros in a bounce buffer, then compare only the payload bytes.
	 * lba already includes the payload offset (off/512); the readback
	 * below must add only the intra-chunk sector index. */
	lba = pa220_web_mmc_start_lba + off / 512ULL;
	final = (off + chunk >= pa220_web_mmc_payload_size);
	{
		u64 chunk_sectors = ((u64)chunk + 511ULL) / 512ULL;

		/* K8 v26: stage the whole chunk (tail zero-padded) through
		 * the aligned buffer -- see pa220_web_mmc_stage. */
		memcpy(pa220_web_mmc_stage.b, base + off, chunk);
		if (chunk % 512u)
			memset(pa220_web_mmc_stage.b + chunk, 0,
			       (u32)(chunk_sectors * 512u) - chunk);
		t0 = (u32)get_timer(0);
		if (d->block_write(d->dev, (lbaint_t)lba,
				   (lbaint_t)chunk_sectors,
				   pa220_web_mmc_stage.b) !=
		    (unsigned long)chunk_sectors)
			return pa220_web_apply_fail("mmc",
				"write_failed", "chunk write failed");
		write_ms = (u32)get_timer(0) - t0;
	}
	/* Chunk readback: byte-compare against the RAM source. */
	t0 = (u32)get_timer(0);
	for (voff = 0; voff < chunk; voff += sizeof(pa220_web_mmc_verify)) {
		got = chunk - (u32)voff > sizeof(pa220_web_mmc_verify) ?
		      (u32)sizeof(pa220_web_mmc_verify) :
		      chunk - (u32)voff;
		take = ((voff + got + 511ULL) / 512ULL) * 512ULL -
		       (u32)voff;
		if (take > sizeof(pa220_web_mmc_verify))
			take = sizeof(pa220_web_mmc_verify);
		if (d->block_read(d->dev,
				  (lbaint_t)(lba + voff / 512ULL),
				  (lbaint_t)((take + 511ULL) / 512ULL),
				  pa220_web_mmc_verify) !=
		    (lbaint_t)((take + 511ULL) / 512ULL))
			return pa220_web_apply_fail("mmc",
				"verify_failed", "chunk readback failed");
		if (memcmp(pa220_web_mmc_verify, base + off + voff, got))
			return pa220_web_apply_fail("mmc",
				"verify_failed",
				"chunk readback differs from RAM image");
	}
	verify_ms = (u32)get_timer(0) - t0;
	/* One serial line per chunk with the split the next device
	 * session needs: if write stays ~seconds at 512 KiB the card's
	 * program path itself is the cost; if it drops to tens of ms
	 * the v25 slowness was the unaligned per-sector write path. */
	pa220_web_logf(2, "[web] mmc apply off=%llu chunk=%u lba=%llu "
	       "write=%ums verify=%ums%s\n",
	       (unsigned long long)off, chunk, (unsigned long long)lba,
	       write_ms, verify_ms, final ? " final" : "");
	crc = pa220_web_crc32(0, base + off, chunk);
	if (final) {
		u32 total_crc = 0;

		for (voff = 0; voff < pa220_web_mmc_payload_size;
		     voff += sizeof(pa220_web_mmc_verify)) {
			got = pa220_web_mmc_payload_size - (u32)voff >
			      sizeof(pa220_web_mmc_verify) ?
			      (u32)sizeof(pa220_web_mmc_verify) :
			      pa220_web_mmc_payload_size - (u32)voff;
			take = ((voff + got + 511ULL) / 512ULL) * 512ULL -
			       (u32)voff;
			if (take > sizeof(pa220_web_mmc_verify))
				take = sizeof(pa220_web_mmc_verify);
			if (d->block_read(d->dev,
					  (lbaint_t)(pa220_web_mmc_start_lba +
						     voff / 512ULL),
					  (lbaint_t)((take + 511ULL) / 512ULL),
					  pa220_web_mmc_verify) !=
			    (lbaint_t)((take + 511ULL) / 512ULL))
				return pa220_web_apply_fail("mmc",
					"verify_failed",
					"final readback failed");
			total_crc = pa220_web_crc32(total_crc,
						    pa220_web_mmc_verify, got);
		}
		if (total_crc != pa220_web_mmc_ram_crc)
			return pa220_web_apply_fail("mmc",
				"verify_failed",
				"region CRC differs from RAM image");
		pa220_web_mmc_done_ok = 1;
		pa220_web_mmc_final_crc = crc;
		pa220_web_mmc_armed = 0; /* one armed plan, one region */
		printf("[web] mmc written: %u bytes at lba %llu in %u ms, "
		       "verified crc=%08x\n", pa220_web_mmc_payload_size,
		       (unsigned long long)pa220_web_mmc_start_lba,
		       (u32)get_timer(0) - pa220_web_mmc_t0, total_crc);
		if (pa220_web_mmc_set_bootcmd)
			pa220_web_mmc_point_bootcmd();
		if (pa220_web_apply_reboot) {
			pa220_web_apply_reboot = 0;
			pa220_web_reboot_pending = 1;
			pa220_web_reboot_deadline = 0;
			puts("[web] auto_reboot: reset follows once the "
			     "apply response drains\n");
		}
	}
	pa220_web_mmc_off_bytes = off + chunk;
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), 0,
				  "{\"status\":\"success\",\"info\":{"
				  "\"mode\":\"mmc_apply\",\"written\":%u,"
				  "\"offset\":%llu,\"next_offset\":%llu,"
				  "\"done\":%u,\"chunk_crc\":\"%08x\","
				  "\"ram_crc\":\"%08x\",\"verified\":%u",
				  chunk, (unsigned long long)off,
				  (unsigned long long)pa220_web_mmc_off_bytes,
				  final ? 1 : 0, crc,
				  pa220_web_mmc_ram_crc, final ? 1 : 0);
	if (final)
		n = pa220_web_mmc_bootcmd_json(n);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* POST /reboot: answer first, reset when the connection has drained. */
static int pa220_web_build_reboot_response(void)
{
	u32 n = 0;

	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), 0,
				  "{\"status\":\"success\",\"info\":{"
				  "\"mode\":\"reboot\"}}");
	if (!n)
		return pa220_web_build_error_response();
	if (pa220_web_build_buffered_response(&pa220_web_parser.request,
					      200, "application/json",
					      pa220_web_json_buf, n))
		return -1;
	pa220_web_reboot_pending = 1;
	pa220_web_reboot_deadline = 0; /* latched on the first service tick */
	puts("[web] reboot armed; reset follows once the response drains\n");
	return 0;
}

/* K8 initramfs: fire the armed RAM boot once the response has drained
 * (all bytes ACKed, FIN emitted).  The bootoctlinux command runs on the
 * image's load address; a failed boot leaves the serial console at the
 * U-Boot prompt (no reset -- the web service is gone with the boot). */
static void pa220_web_fire_boot(void)
{
	if (!pa220_web_boot_pending)
		return;
	pa220_web_boot_pending = 0;
	pa220_web_boot_deadline = 0;
	printf("[web] response drained, booting initramfs: %s\n",
	       pa220_web_boot_cmd);
	(void)run_command(pa220_web_boot_cmd, 0);
}

/* Format a RAM address as the hex literal the bootoctlinux command
 * takes (the same address the upload reserve placed the image at). */
static void pa220_web_addr_hex(unsigned long v, char *out, size_t cap)
{
	if (cap < 12) {
		if (cap)
			out[0] = '\0';
		return;
	}
	snprintf(out, cap, "0x%08lx", v);
}

/* K8 initramfs (uBootKit LOAD INITRAMFS page): POST /result arms a RAM
 * boot of the uploaded initramfs instead of a storage write.  The image
 * must be a validated upload in RAM; the boot fires once the 200 JSON
 * response drains (see pa220_web_boot_pending).  The response keeps the
 * frozen uBootKit contract -- booting initramfs is equivalent to an
 * automatic reboot, so info.reboot is always true. */
static int pa220_web_build_initramfs_result(void)
{
	struct pa220_image_info image;
	u32 n = 0;

	if (!pa220_web_install_valid || !pa220_web_install_base ||
	    !pa220_web_install_bytes)
		return pa220_web_build_fail_json("unknown",
						 "no validated upload in RAM");
	/* v28c: bootoctlinux is the OCTEON ELF loader, so the OpenWrt
	 * initramfs-kernel (ELF64, big-endian MIPS -- the image this
	 * project ships in artifacts/pa220/os-images/) is the primary
	 * payload; gzip/cpio stay accepted for the existing contract. */
	if (pa220_image_parse((const uint8_t *)pa220_web_install_base,
			      (uint64_t)pa220_web_install_bytes, &image) ||
	    !(image.format == PA220_IMAGE_INITRAMFS ||
	      ((image.format == PA220_IMAGE_ELF64 ||
		image.format == PA220_IMAGE_ELF32) &&
	       image.architecture_compatible)))
		return pa220_web_build_fail_json("unknown",
						 "uploaded image is not an initramfs");
	/* Arm the RAM boot with the device-verified command shape
	 * "bootoctlinux <addr> numcores=4 endbootargs mem=0" (K8 RAM boot
	 * milestone).  v28c: the command name comes first -- the old
	 * "<addr> bootoctlinux ..." string was not a runnable command. */
	strcpy(pa220_web_boot_cmd, "bootoctlinux ");
	pa220_web_addr_hex((unsigned long)pa220_web_install_base,
			   pa220_web_boot_cmd + strlen(pa220_web_boot_cmd),
			   sizeof(pa220_web_boot_cmd) -
			   strlen(pa220_web_boot_cmd));
	strncat(pa220_web_boot_cmd, " numcores=4 endbootargs mem=0",
		sizeof(pa220_web_boot_cmd) - strlen(pa220_web_boot_cmd) - 1);
	pa220_web_boot_pending = 1;
	pa220_web_boot_deadline = 0;
	pa220_web_uboot_armed = 0;
	pa220_web_mmc_armed = 0;
	pa220_web_apply_reboot = 0;
	printf("[web] initramfs armed: %s (%u bytes @ %s)\n",
	       pa220_web_install_name[0] ? pa220_web_install_name :
	       "initramfs.bin", pa220_web_install_bytes, pa220_web_boot_cmd);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{"
				  "\"name\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  pa220_web_install_name[0] ?
				  pa220_web_install_name : "initramfs.bin");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"size\":%u,\"type\":\"initramfs\""
				  ",\"reboot\":true}}",
				  pa220_web_install_bytes);
	if (!n)
		return pa220_web_build_error_response();
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

/* ==================================================================
 * P3: repartition (reports/pa220/K9/REPARTITION-DESIGN.md).
 *
 * POST /repart/plan builds the new MBR (+ EBR chain for logical
 * partitions) in RAM and validates it by parsing the planned sectors
 * overlaid on the live disk with the same pa220_partition_scan() the
 * inventory uses -- the parsed result is the "proposed" table shown to
 * the user.  Nothing is written.
 *
 * POST /repart/apply (confirm token) re-checks that the live table is
 * unchanged, writes the EBR chain last-to-first, then LBA 0 (the commit
 * point: before it the old table is still the valid one), then wipes a
 * converted GPT, reading every sector back.  Finally the disk is
 * rescanned and must equal the proposed table exactly.
 *
 * Regions (what is kept, where the new partitions start):
 *   1  p1-p3 kept; new partitions start where p3 ends.
 *   2  p1-p2 kept; the first new partition starts where p2 ends (the
 *      factory p3 start, so an LBA-based bootcmd stays valid).
 *   3  whole disk from LBA 2048 (part2 and p1 released; needs
 *      allow_p2=1).  A GPT (or stale GPT headers) is wiped.
 * LBA 0 bytes 0..445 (boot code, disk signature) are always preserved.
 * ================================================================== */
#define PA220_WEB_REPART_MAX_NEW 8u
#define PA220_WEB_REPART_ALIGN 2048ULL
#define PA220_WEB_GPT_SECTORS 33ULL

struct pa220_web_repart_plan {
	u8 valid;
	u8 applied;
	u8 region;
	u8 gpt_wipe;
	u32 ebr_count;
	u64 capacity;
	u64 ebr_lba[PA220_WEB_REPART_MAX_NEW];
	char token[24];
	struct pa220_partition_table before;
	struct pa220_partition_table proposed;
};
static struct pa220_web_repart_plan pa220_web_repart;
static union {
	u8 b[512];
	u64 align;
} pa220_web_repart_mbr;
static union {
	u8 b[PA220_WEB_REPART_MAX_NEW][512];
	u64 align;
} pa220_web_repart_ebr;
static union {
	u8 b[512];
	u64 align;
} pa220_web_repart_io;

static u64 pa220_web_repart_align(u64 v)
{
	return (v + PA220_WEB_REPART_ALIGN - 1ULL) / PA220_WEB_REPART_ALIGN *
	       PA220_WEB_REPART_ALIGN;
}

static void pa220_web_put_le32(u8 *p, u32 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}

/* One MBR/EBR entry; CHS fields carry the "use LBA" marker. */
static void pa220_web_repart_entry(u8 *e, u8 type, u64 start, u64 sectors)
{
	memset(e, 0, 16);
	e[1] = 0xfe;
	e[2] = 0xff;
	e[3] = 0xff;
	e[4] = type;
	e[5] = 0xfe;
	e[6] = 0xff;
	e[7] = 0xff;
	pa220_web_put_le32(e + 8, (u32)start);
	pa220_web_put_le32(e + 12, (u32)sectors);
}

struct pa220_web_repart_reader {
	block_dev_desc_t *d;
	int overlay;
};

/* Sector reader for pa220_partition_scan(); with overlay set, the
 * planned sectors shadow the disk (the plan is parsed before writing). */
static int pa220_web_repart_read(void *ctx, uint64_t lba,
				 uint8_t sector[512])
{
	struct pa220_web_repart_reader *r = ctx;
	u32 i;

	if (r->overlay) {
		if (lba == 0) {
			memcpy(sector, pa220_web_repart_mbr.b, 512);
			return 0;
		}
		for (i = 0; i < pa220_web_repart.ebr_count; i++) {
			if (lba == pa220_web_repart.ebr_lba[i]) {
				memcpy(sector, pa220_web_repart_ebr.b[i], 512);
				return 0;
			}
		}
		if (pa220_web_repart.gpt_wipe &&
		    (lba <= PA220_WEB_GPT_SECTORS ||
		     lba >= pa220_web_repart.capacity -
			    PA220_WEB_GPT_SECTORS)) {
			memset(sector, 0, 512);
			return 0;
		}
	}
	if (!r->d || lba >= (uint64_t)r->d->lba ||
	    r->d->block_read(r->d->dev, (lbaint_t)lba, 1,
			     pa220_web_repart_io.b) != 1)
		return -1;
	memcpy(sector, pa220_web_repart_io.b, 512);
	return 0;
}

static int pa220_web_repart_scan(int overlay,
				 struct pa220_partition_table *out)
{
	struct pa220_web_repart_reader r;

	r.d = pa220_web_mmc_dev();
	r.overlay = overlay;
	if (!r.d || r.d->blksz != 512 || !r.d->block_read || !r.d->lba) {
		memset(out, 0, sizeof(*out));
		out->status = PA220_PT_IO;
		return -1;
	}
	return pa220_partition_scan(pa220_web_repart_read, &r,
				    (uint64_t)r.d->lba, out);
}

/* Same status, format and partition list (order included). */
static int pa220_web_repart_same(const struct pa220_partition_table *a,
				 const struct pa220_partition_table *b)
{
	u32 i;

	if (a->status != b->status || a->format != b->format ||
	    a->count != b->count || a->capacity != b->capacity)
		return 0;
	for (i = 0; i < a->count && i < PA220_PART_MAX; i++) {
		const struct pa220_partition *x = &a->parts[i];
		const struct pa220_partition *y = &b->parts[i];

		if (x->index != y->index || x->kind != y->kind ||
		    x->type != y->type || x->start_lba != y->start_lba ||
		    x->sectors != y->sectors)
			return 0;
	}
	return 1;
}

static const struct pa220_partition *pa220_web_repart_find(
	const struct pa220_partition_table *t, u32 index, u8 kind)
{
	u32 i;

	for (i = 0; i < t->count && i < PA220_PART_MAX; i++)
		if (t->parts[i].index == index && t->parts[i].kind == kind)
			return &t->parts[i];
	return NULL;
}

/* Comma separated list: decimal (sizes, MiB) or hex (types). */
static int pa220_web_repart_list(const char *s, u64 *vals, u32 max,
				 u32 *count, int hex)
{
	u32 n = 0;

	*count = 0;
	if (!*s)
		return 0;
	for (;;) {
		u64 v = 0;
		u32 digits = 0;

		for (;;) {
			int d;

			if (*s >= '0' && *s <= '9')
				d = *s - '0';
			else if (hex && *s >= 'a' && *s <= 'f')
				d = *s - 'a' + 10;
			else if (hex && *s >= 'A' && *s <= 'F')
				d = *s - 'A' + 10;
			else
				break;
			v = v * (hex ? 16ULL : 10ULL) + (u64)d;
			if (++digits > 9)
				return -1;
			s++;
		}
		if (!digits || n >= max)
			return -1;
		vals[n++] = v;
		if (!*s)
			break;
		if (*s != ',')
			return -1;
		s++;
	}
	*count = n;
	return 0;
}

static int pa220_web_repart_is_gpt_header(block_dev_desc_t *d, u64 lba)
{
	if (lba >= (u64)d->lba ||
	    d->block_read(d->dev, (lbaint_t)lba, 1,
			  pa220_web_repart_io.b) != 1)
		return 0;
	return !memcmp(pa220_web_repart_io.b, "EFI PART", 8);
}

/* Build the plan into pa220_web_repart*; NULL on success, else the
 * user-facing reason.  live = the current table (any status). */
static const char *pa220_web_repart_build(
	const struct pa220_web_form_fields *f,
	const struct pa220_partition_table *live, block_dev_desc_t *d)
{
	u64 mib[PA220_WEB_REPART_MAX_NEW], type[PA220_WEB_REPART_MAX_NEW];
	u64 dstart[PA220_WEB_REPART_MAX_NEW], dsec[PA220_WEB_REPART_MAX_NEW];
	u64 cap, cursor, keep_end = 0, ext_start = 0, start, sectors;
	u32 n, nt, keep, slots, prim, logical, i, crc;
	u8 *m = pa220_web_repart_mbr.b;
	int region;

	memset(&pa220_web_repart, 0, sizeof(pa220_web_repart));
	if (!f->region[0] || f->region[1] || f->region[0] < '1' ||
	    f->region[0] > '3')
		return "region must be 1, 2 or 3";
	region = f->region[0] - '0';
	if (region == 3 && strcmp(f->allow_p2, "1"))
		return "region 3 overwrites part2: allow_p2=1 is required";
	if (pa220_web_repart_list(f->sizes, mib, PA220_WEB_REPART_MAX_NEW,
				  &n, 0) || !n)
		return "sizes: 1 to 8 comma separated MiB values";
	if (pa220_web_repart_list(f->types, type, PA220_WEB_REPART_MAX_NEW,
				  &nt, 1))
		return "types: comma separated hex partition types";
	if (nt && nt != n)
		return "types must list one type per partition";
	for (i = 0; i < n; i++) {
		if (!nt)
			type[i] = 0x83;
		if (type[i] != 0x83 && type[i] != 0x82)
			return "only types 83 (Linux) and 82 (swap)";
		if (!mib[i] && i + 1 != n)
			return "0 (rest of the disk) is only valid last";
	}
	cap = (u64)d->lba;
	if (cap > 0xffffffffULL)
		return "disk too large for an MBR table";
	if (d->block_read(d->dev, 0, 1, pa220_web_repart_io.b) != 1)
		return "cannot read LBA 0";
	memcpy(m, pa220_web_repart_io.b, 512);
	if (m[510] != 0x55 || m[511] != 0xaa)
		memset(m, 0, 446); /* no valid sector 0: no boot code */
	memset(m + 446, 0, 64);
	m[510] = 0x55;
	m[511] = 0xaa;

	keep = region == 1 ? 3u : (region == 2 ? 2u : 0u);
	if (keep) {
		if (live->status != PA220_PT_OK ||
		    live->format != PA220_PT_DOS_MBR)
			return "regions 1 and 2 need a readable MBR table";
		for (i = 1; i <= keep; i++) {
			const struct pa220_partition *p =
				pa220_web_repart_find(live, i,
						      PA220_PART_PRIMARY);
			if (!p)
				return "a partition to keep is missing";
			if (p->start_lba + p->sectors > keep_end)
				keep_end = p->start_lba + p->sectors;
			/* kept entries are copied byte for byte */
			memcpy(m + 446 + 16 * (i - 1),
			       pa220_web_repart_io.b + 446 + 16 * (i - 1), 16);
		}
		cursor = keep_end;
	} else {
		cursor = PA220_WEB_REPART_ALIGN;
		pa220_web_repart.gpt_wipe = (u8)(
			pa220_web_repart_io.b[450] == 0xee ||
			pa220_web_repart_is_gpt_header(d, 1) ||
			pa220_web_repart_is_gpt_header(d, cap - 1ULL));
	}
	slots = 4u - keep;
	prim = n <= slots ? n : slots - 1u;
	logical = n - prim;

	for (i = 0; i < prim; i++) {
		start = (i == 0 && keep) ? cursor :
			pa220_web_repart_align(cursor);
		if (start >= cap)
			return "the layout does not fit on the disk";
		sectors = mib[i] ? mib[i] * 2048ULL : cap - start;
		if (sectors < PA220_WEB_REPART_ALIGN || start + sectors > cap)
			return "the layout does not fit on the disk";
		pa220_web_repart_entry(m + 446 + 16 * (keep + i),
				       (u8)type[i], start, sectors);
		cursor = start + sectors;
	}
	for (i = 0; i < logical; i++) {
		u64 ebr;

		if (i == 0)
			ext_start = (prim == 0 && keep) ? cursor :
				    pa220_web_repart_align(cursor);
		ebr = i == 0 ? ext_start : pa220_web_repart_align(cursor);
		start = pa220_web_repart_align(ebr + 1ULL);
		if (start >= cap)
			return "the layout does not fit on the disk";
		sectors = mib[prim + i] ? mib[prim + i] * 2048ULL :
			  cap - start;
		if (sectors < PA220_WEB_REPART_ALIGN || start + sectors > cap)
			return "the layout does not fit on the disk";
		if (pa220_web_repart.gpt_wipe &&
		    ebr >= cap - PA220_WEB_GPT_SECTORS)
			return "the layout does not fit on the disk";
		pa220_web_repart.ebr_lba[i] = ebr;
		dstart[i] = start;
		dsec[i] = sectors;
		cursor = start + sectors;
	}
	if (logical) {
		pa220_web_repart_entry(m + 446 + 16 * 3, 0x05, ext_start,
				       cursor - ext_start);
		for (i = 0; i < logical; i++) {
			u8 *e = pa220_web_repart_ebr.b[i];
			u64 ebr = pa220_web_repart.ebr_lba[i];

			memset(e, 0, 512);
			pa220_web_repart_entry(e + 446, (u8)type[prim + i],
					       dstart[i] - ebr, dsec[i]);
			if (i + 1 < logical) {
				u64 next = pa220_web_repart.ebr_lba[i + 1];

				pa220_web_repart_entry(e + 462, 0x05,
					next - ext_start,
					dstart[i + 1] + dsec[i + 1] - next);
			}
			e[510] = 0x55;
			e[511] = 0xaa;
		}
	}
	pa220_web_repart.ebr_count = logical;
	pa220_web_repart.capacity = cap;
	pa220_web_repart.region = (u8)region;

	/* The planned sectors must parse back into exactly this layout. */
	if (pa220_web_repart_scan(1, &pa220_web_repart.proposed) ||
	    pa220_web_repart.proposed.status != PA220_PT_OK ||
	    pa220_web_repart.proposed.count != keep + n)
		return "the planned table failed validation";

	crc = pa220_web_crc32(0, m, 512);
	for (i = 0; i < logical; i++) {
		crc = pa220_web_crc32(crc, pa220_web_repart_ebr.b[i], 512);
		crc = pa220_web_crc32(crc,
			(const u8 *)&pa220_web_repart.ebr_lba[i], 8);
	}
	crc = pa220_web_crc32(crc, &pa220_web_repart.gpt_wipe, 1);
	crc = pa220_web_crc32(crc, &pa220_web_repart.region, 1);
	sprintf(pa220_web_repart.token, "REPART-%08x", crc);
	pa220_web_repart.before = *live;
	pa220_web_repart.valid = 1;
	return NULL;
}

static u32 pa220_web_repart_json_table(u32 n, const char *key,
				       const struct pa220_partition_table *t)
{
	u32 i;
	/* v31: tables read from the disk carry each row's filesystem
	 * label; a proposed (not yet written) table has none. */
	int labels = strcmp(key, "proposed") && t != &pa220_web_repart.proposed;

	if (labels)
		pa220_web_storage_names(t, pa220_web_part_names);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"%s\":[", key);
	for (i = 0; t->status == PA220_PT_OK && i < t->count &&
		    i < PA220_PART_MAX; i++) {
		const struct pa220_partition *p = &t->parts[i];

		n = pa220_web_json_append(pa220_web_json_buf,
			sizeof(pa220_web_json_buf), n,
			"%s{\"index\":%u,\"kind\":\"%s\",\"type\":\"0x%02x\","
			"\"start_lba\":%llu,\"sectors\":%llu%s%s%s}",
			i ? "," : "", p->index,
			p->kind == PA220_PART_PRIMARY ? "PRIMARY" :
			p->kind == PA220_PART_LOGICAL ? "LOGICAL" : "GPT",
			p->type, (unsigned long long)p->start_lba,
			(unsigned long long)p->sectors,
			labels ? ",\"label\":\"" : "",
			labels ? pa220_web_part_names[i] : "",
			labels ? "\"" : "");
	}
	return pa220_web_json_append(pa220_web_json_buf,
				     sizeof(pa220_web_json_buf), n, "]");
}

static int pa220_web_repart_respond(u32 n)
{
	if (n >= sizeof(pa220_web_json_buf) - 1)
		return pa220_web_build_fail_json("unknown",
						 "response too large");
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

static const char *pa220_web_repart_format_name(
	const struct pa220_partition_table *t)
{
	if (t->status != PA220_PT_OK)
		return t->status == PA220_PT_UNKNOWN ? "none" : "unreadable";
	return t->format == PA220_PT_GPT ? "GPT" : "DOS/MBR";
}

/* POST /repart/plan: build + validate the new table; nothing written. */
static int pa220_web_build_repart_plan(void)
{
	struct pa220_web_form_fields fields;
	static struct pa220_partition_table live;
	block_dev_desc_t *d;
	const char *err;
	u32 n = 0, i, first;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	d = pa220_web_mmc_dev();
	if (!d || d->blksz != 512 || !d->block_read || !d->block_write ||
	    !d->lba)
		return pa220_web_build_fail_json("storage_unavailable",
						 "eMMC not available");
	if (pa220_web_repart_scan(0, &live) && live.status == PA220_PT_IO)
		return pa220_web_build_fail_json("storage_unavailable",
						 "partition table unreadable");
	err = pa220_web_repart_build(&fields, &live, d);
	if (err) {
		memset(&pa220_web_repart, 0, sizeof(pa220_web_repart));
		printf("[web] repart plan refused: %s\n", err);
		return pa220_web_build_fail_json("invalid_layout", err);
	}
	printf("[web] repart plan: region %u, %u partitions, %u ebr, "
	       "gpt_wipe=%u confirm=%s\n", pa220_web_repart.region,
	       pa220_web_repart.proposed.count, pa220_web_repart.ebr_count,
	       pa220_web_repart.gpt_wipe, pa220_web_repart.token);
	n = pa220_web_json_append(pa220_web_json_buf,
		sizeof(pa220_web_json_buf), n,
		"{\"status\":\"success\",\"info\":{\"region\":%u,"
		"\"capacity_sectors\":%llu,\"format\":\"%s\"",
		pa220_web_repart.region,
		(unsigned long long)pa220_web_repart.capacity,
		pa220_web_repart_format_name(&live));
	n = pa220_web_repart_json_table(n, "current", &live);
	n = pa220_web_repart_json_table(n, "proposed",
					&pa220_web_repart.proposed);
	/* Current partitions that do not survive unchanged. */
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"affected\":[");
	first = 1;
	for (i = 0; live.status == PA220_PT_OK && i < live.count &&
		    i < PA220_PART_MAX; i++) {
		const struct pa220_partition *p = &live.parts[i];
		const struct pa220_partition *q =
			pa220_web_repart_find(&pa220_web_repart.proposed,
					      p->index, p->kind);

		if (q && q->start_lba == p->start_lba &&
		    q->sectors == p->sectors && q->type == p->type)
			continue;
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  "%s%u", first ? "" : ",", p->index);
		first = 0;
	}
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "],\"writes\":[{\"lba\":0,\"what\":\"mbr\"}");
	for (i = 0; i < pa220_web_repart.ebr_count; i++)
		n = pa220_web_json_append(pa220_web_json_buf,
			sizeof(pa220_web_json_buf), n,
			",{\"lba\":%llu,\"what\":\"ebr\"}",
			(unsigned long long)pa220_web_repart.ebr_lba[i]);
	n = pa220_web_json_append(pa220_web_json_buf,
		sizeof(pa220_web_json_buf), n,
		"],\"gpt_wipe\":%u,\"min_target_sectors\":%u,"
		"\"confirm\":\"%s\"}}",
		pa220_web_repart.gpt_wipe,
		pa220_web_install_valid ?
		(pa220_web_install_bytes + 511u) / 512u : 0u,
		pa220_web_repart.token);
	return pa220_web_repart_respond(n);
}

/* Write one sector and read it back byte for byte. */
static int pa220_web_repart_write_verify(block_dev_desc_t *d, u64 lba,
					 const u8 *data)
{
	memcpy(pa220_web_repart_io.b, data, 512);
	if (d->block_write(d->dev, (lbaint_t)lba, 1,
			   pa220_web_repart_io.b) != 1)
		return -1;
	memset(pa220_web_repart_io.b, 0xa5, 512);
	if (d->block_read(d->dev, (lbaint_t)lba, 1,
			  pa220_web_repart_io.b) != 1 ||
	    memcmp(pa220_web_repart_io.b, data, 512))
		return -2;
	return 0;
}

/* The factory PAN-OS rollback slot (part2 at its factory LBA range) is
 * still in the live table.  Once a confirmed region-3 repartition has
 * replaced it, its sectors belong to the new layout. */
static int pa220_web_factory_p2_present(void)
{
	static struct pa220_partition_table t;
	u32 i;

	if (pa220_web_repart_scan(0, &t) || t.status != PA220_PT_OK)
		return 1; /* unknown: stay protective */
	for (i = 0; i < t.count && i < PA220_PART_MAX; i++)
		if (t.parts[i].start_lba == PA220_WEB_P2_START_LBA)
			return 1;
	return 0;
}

static int pa220_web_repart_applied_response(int replay)
{
	u32 n = 0;

	n = pa220_web_json_append(pa220_web_json_buf,
		sizeof(pa220_web_json_buf), n,
		"{\"status\":\"success\",\"info\":{\"verified\":1,"
		"\"replay\":%u,\"region\":%u,\"p2_released\":%u",
		(u32)replay, pa220_web_repart.region,
		(u32)!pa220_web_factory_p2_present());
	n = pa220_web_repart_json_table(n, "table",
					&pa220_web_repart.proposed);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	return pa220_web_repart_respond(n);
}

/* POST /repart/apply: write the planned table (token-gated). */
static int pa220_web_build_repart_apply(void)
{
	static const u8 zero[512];
	struct pa220_web_form_fields fields;
	static struct pa220_partition_table now;
	block_dev_desc_t *d;
	char msg[96];
	u64 lba;
	u32 i;
	int rc;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	pa220_web_logf(2, "[web] repart apply: recv confirm=%s\n",
	       fields.confirm[0] ? fields.confirm : "<empty>");
	d = pa220_web_mmc_dev();
	http_handler_storage_invalidate(); /* v31: the table changes */
	if (!d || d->blksz != 512 || !d->block_read || !d->block_write)
		return pa220_web_apply_fail("repart", "storage_unavailable",
					    "eMMC not available");
	if (pa220_web_repart.applied && fields.confirm[0] &&
	    !strcmp(fields.confirm, pa220_web_repart.token)) {
		/* the done response was lost: confirm, never rewrite */
		if (!pa220_web_repart_scan(0, &now) &&
		    pa220_web_repart_same(&now, &pa220_web_repart.proposed))
			return pa220_web_repart_applied_response(1);
		return pa220_web_apply_fail("repart", "table_changed",
			"the table changed after it was written");
	}
	if (!pa220_web_repart.valid)
		return pa220_web_apply_fail("repart", "not_planned",
					    "no repartition plan");
	if (strcmp(fields.confirm, pa220_web_repart.token))
		return pa220_web_apply_fail("repart", "confirm_mismatch",
			"type the confirm token exactly as shown");
	pa220_web_repart_scan(0, &now);
	if (!pa220_web_repart_same(&now, &pa220_web_repart.before) ||
	    (u64)d->lba != pa220_web_repart.capacity) {
		pa220_web_repart.valid = 0;
		return pa220_web_apply_fail("repart", "table_changed",
			"the partition table changed since planning");
	}
	pa220_web_repart.valid = 0; /* one shot, whatever happens next */
	/* EBR chain first (unreferenced until LBA 0 points at it). */
	for (i = pa220_web_repart.ebr_count; i-- > 0;) {
		lba = pa220_web_repart.ebr_lba[i];
		rc = pa220_web_repart_write_verify(d, lba,
						   pa220_web_repart_ebr.b[i]);
		if (rc) {
			sprintf(msg, "ebr lba %llu %s; old table unchanged",
				(unsigned long long)lba,
				rc == -1 ? "write failed" : "read-back differs");
			return pa220_web_apply_fail("repart",
				rc == -1 ? "write_failed" : "verify_failed", msg);
		}
		pa220_web_logf(1, "[web] repart: ebr lba=%llu ok\n",
		       (unsigned long long)lba);
	}
	/* Commit point. */
	rc = pa220_web_repart_write_verify(d, 0, pa220_web_repart_mbr.b);
	if (rc)
		return pa220_web_apply_fail("repart",
			rc == -1 ? "write_failed" : "verify_failed",
			"LBA 0 write failed: the partition table is in an "
			"unknown state, plan again");
	pa220_web_logf(1, "[web] repart: mbr committed\n");
	if (pa220_web_repart.gpt_wipe) {
		for (lba = 1; lba <= PA220_WEB_GPT_SECTORS; lba++)
			if (pa220_web_repart_write_verify(d, lba, zero))
				return pa220_web_apply_fail("repart",
					"write_failed",
					"MBR written; GPT wipe failed");
		for (lba = pa220_web_repart.capacity - PA220_WEB_GPT_SECTORS;
		     lba < pa220_web_repart.capacity; lba++)
			if (pa220_web_repart_write_verify(d, lba, zero))
				return pa220_web_apply_fail("repart",
					"write_failed",
					"MBR written; GPT wipe failed");
		pa220_web_logf(1, "[web] repart: gpt headers wiped\n");
	}
	if (pa220_web_repart_scan(0, &now) ||
	    !pa220_web_repart_same(&now, &pa220_web_repart.proposed))
		return pa220_web_apply_fail("repart", "verify_failed",
			"the rescanned table differs from the plan");
	/* Any armed image plan used the old table's LBAs. */
	pa220_web_mmc_armed = 0;
	pa220_web_mmc_done_ok = 0;
	pa220_web_repart.applied = 1;
	printf("[web] repart: table verified (%u partitions)\n",
	       pa220_web_repart.proposed.count);
	return pa220_web_repart_applied_response(0);
}

/* ================= R stage: full-image restore =================
 * Writes a whole-disk image (a dd backup of the eMMC) from the backup page.
 * One upload cannot hold 29.6 GB (64 MiB body cap, RAM), so the page slices
 * the file into 16 MiB segments and posts each as a raw body:
 *   POST /restore/plan              size, length, allow_p2=1, name
 *        -> token RESTORE-%08x, segment size/count, verified-segment map
 *   POST /restore/segment?i=&c=&t=  raw bytes of segment i, CRC32 c
 *   POST /restore/zero?i=&t=        segment i is all zeros (not uploaded)
 * Every segment is erased (whole groups), written in 512 KiB chunks through
 * the aligned stage buffer and read back.  Segment 0 is accepted only after
 * every other segment verified, and inside it LBA 0 is written last: until
 * that single sector lands the disk keeps its old partition table.  The plan
 * survives in RAM, so a re-plan of the same file resumes where it stopped.
 * Overwrites part2 by definition: allow_p2=1 is mandatory. */
#define PA220_WEB_RESTORE_SEG		(16u * 1024u * 1024u)
#define PA220_WEB_RESTORE_SEG_SECTORS	(PA220_WEB_RESTORE_SEG / 512u)
#define PA220_WEB_RESTORE_MAX_SEGS	4096u /* 64 GiB */

static struct {
	u8 armed;
	u8 complete;
	u8 was_gpt;
	u64 size;     /* image bytes (informational) */
	u64 length;   /* bytes written from LBA 0 (512-multiple) */
	u64 capacity; /* card sectors at plan time */
	u32 segments;
	u32 done;
	char token[24];
	char name[32];
	u8 map[PA220_WEB_RESTORE_MAX_SEGS / 8];
} pa220_web_restore;
static u8 pa220_web_restore_upload; /* current drain: raw segment body */

static u32 pa220_web_restore_seg_bytes(u32 i)
{
	u64 off = (u64)i * PA220_WEB_RESTORE_SEG;
	u64 left = pa220_web_restore.length - off;

	return left > PA220_WEB_RESTORE_SEG ? PA220_WEB_RESTORE_SEG : (u32)left;
}

/* Value of "?k=" / "&k=" in the request target (bounded copy). */
static int pa220_web_restore_query(const char *uri, const char *key,
				   char *out, u32 cap)
{
	const char *q = strchr(uri, '?');
	u32 klen = (u32)strlen(key), n = 0;

	while (q) {
		q++;
		if (!strncmp(q, key, klen) && q[klen] == '=') {
			q += klen + 1;
			while (q[n] && q[n] != '&' && n + 1 < cap) {
				out[n] = q[n];
				n++;
			}
			out[n] = '\0';
			return 0;
		}
		q = strchr(q, '&');
	}
	if (cap)
		out[0] = '\0';
	return -1;
}

static u32 pa220_web_restore_json_head(u32 n)
{
	return pa220_web_json_append(pa220_web_json_buf,
		sizeof(pa220_web_json_buf), n,
		"{\"status\":\"success\",\"info\":{\"segment\":%u,"
		"\"segments\":%u,\"done\":%u,\"length\":%llu,"
		"\"capacity_sectors\":%llu,\"complete\":%u",
		PA220_WEB_RESTORE_SEG, pa220_web_restore.segments,
		pa220_web_restore.done,
		(unsigned long long)pa220_web_restore.length,
		(unsigned long long)pa220_web_restore.capacity,
		(u32)pa220_web_restore.complete);
}

/* POST /restore/plan: validate and arm (no write). */
static int pa220_web_build_restore_plan(void)
{
	struct pa220_web_form_fields fields;
	static struct pa220_partition_table live;
	block_dev_desc_t *d;
	u64 size = 0, length = 0;
	u32 segs, i, n = 0, crc;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	pa220_web_logf(2, "[web] restore plan: size=%s length=%s allow_p2=%s\n",
	       fields.size[0] ? fields.size : "<empty>",
	       fields.length[0] ? fields.length : "<all>",
	       fields.allow_p2[0] ? fields.allow_p2 : "0");
	d = pa220_web_mmc_dev();
	if (!d || d->blksz != 512 || !d->block_read || !d->block_write)
		return pa220_web_apply_fail("restore", "storage_unavailable",
					    "eMMC not available");
	if (pa220_web_backup_parse_u64(fields.size, &size) || !size ||
	    size % 512ULL)
		return pa220_web_apply_fail("restore", "bad_size",
			"image size must be a non-zero multiple of 512");
	length = size;
	if (fields.length[0] &&
	    pa220_web_backup_parse_u64(fields.length, &length))
		return pa220_web_apply_fail("restore", "bad_size",
					    "bad write length");
	if (!length || length % 512ULL || length > size)
		return pa220_web_apply_fail("restore", "bad_size",
			"write length must be a multiple of 512 inside the "
			"image");
	if (length / 512ULL > (u64)d->lba)
		return pa220_web_apply_fail("restore", "too_large",
			"the image is larger than the eMMC");
	segs = (u32)((length + PA220_WEB_RESTORE_SEG - 1) /
		     PA220_WEB_RESTORE_SEG);
	if (segs > PA220_WEB_RESTORE_MAX_SEGS)
		return pa220_web_apply_fail("restore", "too_large",
					    "image too large");
	if (strcmp(fields.allow_p2, "1"))
		return pa220_web_apply_fail("restore", "p2_protected",
			"a full-disk restore overwrites part2: tick the "
			"confirmation");
	/* Same file, same length, not finished: resume. */
	if (!(pa220_web_restore.armed && !pa220_web_restore.complete &&
	      pa220_web_restore.size == size &&
	      pa220_web_restore.length == length &&
	      pa220_web_restore.capacity == (u64)d->lba &&
	      !strncmp(pa220_web_restore.name, fields.ename,
		       sizeof(pa220_web_restore.name) - 1))) {
		memset(&pa220_web_restore, 0, sizeof(pa220_web_restore));
		pa220_web_restore.size = size;
		pa220_web_restore.length = length;
		pa220_web_restore.capacity = (u64)d->lba;
		pa220_web_restore.segments = segs;
		i = (u32)strlen(fields.ename);
		if (i > sizeof(pa220_web_restore.name) - 1)
			i = sizeof(pa220_web_restore.name) - 1;
		memcpy(pa220_web_restore.name, fields.ename, i);
		crc = pa220_web_crc32(0, (const u8 *)&size, sizeof(size));
		crc = pa220_web_crc32(crc, (const u8 *)&length,
				      sizeof(length));
		crc = pa220_web_crc32(crc, (const u8 *)fields.ename,
				      (u32)strlen(fields.ename));
		i = (u32)get_timer(0);
		crc = pa220_web_crc32(crc, (const u8 *)&i, sizeof(i));
		sprintf(pa220_web_restore.token, "RESTORE-%08x", crc);
		pa220_web_restore.armed = 1;
	}
	pa220_web_repart_scan(0, &live);
	pa220_web_restore.was_gpt = (u8)(live.format == PA220_PT_GPT);
	/* Any other armed write used the old disk contents. */
	pa220_web_mmc_armed = 0;
	pa220_web_repart.valid = 0;
	printf("[web] restore plan armed: %u segments, %u verified, "
	       "confirm=%s\n", segs, pa220_web_restore.done,
	       pa220_web_restore.token);
	n = pa220_web_restore_json_head(n);
	n = pa220_web_json_append(pa220_web_json_buf,
		sizeof(pa220_web_json_buf), n,
		",\"confirm\":\"%s\",\"format\":\"%s\",\"map\":\"",
		pa220_web_restore.token, pa220_web_repart_format_name(&live));
	for (i = 0; i < (segs + 7) / 8; i++)
		n = pa220_web_json_append(pa220_web_json_buf,
			sizeof(pa220_web_json_buf), n, "%02x",
			pa220_web_restore.map[i]);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "\"");
	n = pa220_web_repart_json_table(n, "current", &live);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	return pa220_web_repart_respond(n);
}

/* Write (or zero) sectors [lba, lba+count) from src (NULL = zeros) in
 * stage-buffer chunks with readback.  Zero chunks that already read back
 * as zero after the erase are not programmed. */
static int pa220_web_restore_write(block_dev_desc_t *d, u64 lba, u32 count,
				   const u8 *src, u32 *skipped)
{
	u32 done = 0, chunk, k, v;

	while (done < count) {
		chunk = count - done;
		if (chunk > PA220_WEB_MMC_CHUNK_SECTORS)
			chunk = PA220_WEB_MMC_CHUNK_SECTORS;
		if (!src) {
			int clean = 1;

			for (k = 0; k < chunk && clean; k += v) {
				v = chunk - k;
				if (v > sizeof(pa220_web_mmc_verify) / 512u)
					v = sizeof(pa220_web_mmc_verify) / 512u;
				if (d->block_read(d->dev,
						  (lbaint_t)(lba + done + k),
						  (lbaint_t)v,
						  pa220_web_mmc_verify) !=
				    (unsigned long)v)
					return -2;
				{
					u32 b;

					for (b = 0; b < v * 512u; b++)
						if (pa220_web_mmc_verify[b]) {
							clean = 0;
							break;
						}
				}
			}
			if (clean) {
				(*skipped)++;
				done += chunk;
				continue;
			}
			memset(pa220_web_mmc_stage.b, 0, chunk * 512u);
		} else {
			memcpy(pa220_web_mmc_stage.b, src + (u64)done * 512u,
			       chunk * 512u);
		}
		if (d->block_write(d->dev, (lbaint_t)(lba + done),
				   (lbaint_t)chunk, pa220_web_mmc_stage.b) !=
		    (unsigned long)chunk)
			return -1;
		for (k = 0; k < chunk; k += v) {
			v = chunk - k;
			if (v > sizeof(pa220_web_mmc_verify) / 512u)
				v = sizeof(pa220_web_mmc_verify) / 512u;
			if (d->block_read(d->dev, (lbaint_t)(lba + done + k),
					  (lbaint_t)v, pa220_web_mmc_verify) !=
			    (unsigned long)v ||
			    memcmp(pa220_web_mmc_verify,
				   pa220_web_mmc_stage.b + k * 512u,
				   v * 512u))
				return -2;
		}
		done += chunk;
	}
	return 0;
}

/* POST /restore/segment and /restore/zero (token-gated). */
static int pa220_web_build_restore_segment(const char *uri, int zero)
{
	static struct pa220_partition_table now;
	block_dev_desc_t *d;
	char qi[12], qc[12], qt[32];
	u64 idx = 0, lba, crc = 0, estart, eend;
	u32 i, bytes, sectors, skipped = 0, t0, erase_ms = 0, write_ms;
	const u8 *src = NULL;
	int rc;
	u32 n = 0;

	pa220_web_restore_query(uri, "i", qi, sizeof(qi));
	pa220_web_restore_query(uri, "t", qt, sizeof(qt));
	pa220_web_restore_query(uri, "c", qc, sizeof(qc));
	if (!pa220_web_restore.armed && !pa220_web_restore.complete)
		return pa220_web_apply_fail("restore", "not_planned",
					    "no restore plan");
	if (strcmp(qt, pa220_web_restore.token))
		return pa220_web_apply_fail("restore", "confirm_mismatch",
					    "restore token mismatch");
	if (pa220_web_backup_parse_u64(qi, &idx) ||
	    idx >= pa220_web_restore.segments)
		return pa220_web_apply_fail("restore", "bad_offset",
					    "segment index out of range");
	i = (u32)idx;
	bytes = pa220_web_restore_seg_bytes(i);
	if (pa220_web_restore.map[i / 8] & (1u << (i % 8))) {
		/* Lost response: confirm, never rewrite. */
		n = pa220_web_restore_json_head(n);
		n = pa220_web_json_append(pa220_web_json_buf,
			sizeof(pa220_web_json_buf), n,
			",\"index\":%u,\"verified\":1,\"replay\":1}}", i);
		return pa220_web_repart_respond(n);
	}
	if (!pa220_web_restore.armed)
		return pa220_web_apply_fail("restore", "not_planned",
					    "restore already complete");
	if (!i && pa220_web_restore.done + 1 != pa220_web_restore.segments)
		return pa220_web_apply_fail("restore", "order",
			"segment 0 (partition table) is written last");
	if (!zero) {
		if (!pa220_web_upload_base ||
		    pa220_web_upload_received != bytes)
			return pa220_web_apply_fail("restore", "bad_size",
						    "segment length mismatch");
		sprintf(qi, "0x%.8s", qc); /* c is 8 hex digits */
		if (!qc[0] || pa220_web_backup_parse_u64(qi, &crc) ||
		    (u32)crc != pa220_web_crc32(0, pa220_web_upload_base,
						bytes))
			return pa220_web_apply_fail("restore", "crc_mismatch",
				"segment CRC differs: upload corrupted");
		src = pa220_web_upload_base;
	}
	d = pa220_web_mmc_dev();
	http_handler_storage_invalidate(); /* v31: the whole disk changes */
	if (!d || d->blksz != 512 || !d->block_read || !d->block_write ||
	    (u64)d->lba != pa220_web_restore.capacity)
		return pa220_web_apply_fail("restore", "storage_unavailable",
					    "eMMC not available");
	lba = (u64)i * PA220_WEB_RESTORE_SEG_SECTORS;
	sectors = bytes / 512u;
	/* Whole groups only; never the group holding LBA 0 (the old table
	 * stays valid until the final sector). */
	estart = i ? lba : PA220_WEB_MMC_ERASE_GROUP_SECTORS;
	eend = (lba + sectors) / PA220_WEB_MMC_ERASE_GROUP_SECTORS *
	       PA220_WEB_MMC_ERASE_GROUP_SECTORS;
	if (d->block_erase && eend > estart) {
		t0 = (u32)get_timer(0);
		if (d->block_erase(d->dev, (lbaint_t)estart,
				   (lbaint_t)(eend - estart)) !=
		    (unsigned long)(eend - estart))
			return pa220_web_apply_fail("restore",
				"erase_failed", "segment erase failed");
		erase_ms = (u32)get_timer(0) - t0;
	}
	t0 = (u32)get_timer(0);
	if (i)
		rc = pa220_web_restore_write(d, lba, sectors, src, &skipped);
	else
		rc = pa220_web_restore_write(d, 1, sectors - 1,
					     src ? src + 512 : NULL, &skipped);
	if (!rc && !i) {
		/* Commit point: LBA 0 alone. */
		static const u8 zsec[512];

		rc = pa220_web_repart_write_verify(d, 0, src ? src : zsec);
	}
	write_ms = (u32)get_timer(0) - t0;
	if (rc)
		return pa220_web_apply_fail("restore",
			rc == -1 ? "write_failed" : "verify_failed",
			rc == -1 ? "segment write failed" :
			"segment read-back differs");
	pa220_web_restore.map[i / 8] |= (u8)(1u << (i % 8));
	pa220_web_restore.done++;
	pa220_web_logf(2, "[web] restore seg %u/%u lba=%llu sectors=%u%s erase=%ums "
	       "write+verify=%ums zero_skipped=%u\n", i,
	       pa220_web_restore.segments, (unsigned long long)lba, sectors,
	       zero ? " zero" : "", erase_ms, write_ms, skipped);
	if (!i) {
		pa220_web_restore.complete = 1;
		pa220_web_restore.armed = 0;
		/* An MBR image over a former GPT disk: a stale backup GPT
		 * header past the image would still be found by GPT tools. */
		if (pa220_web_restore.was_gpt && src && src[450] != 0xee &&
		    pa220_web_restore.length / 512ULL +
		    PA220_WEB_GPT_SECTORS <= pa220_web_restore.capacity) {
			static const u8 zsec2[512];

			for (lba = pa220_web_restore.capacity -
				   PA220_WEB_GPT_SECTORS;
			     lba < pa220_web_restore.capacity; lba++)
				if (pa220_web_repart_write_verify(d, lba,
								  zsec2))
					return pa220_web_apply_fail("restore",
						"write_failed",
						"image written; backup GPT "
						"wipe failed");
			pa220_web_logf(1, "[web] restore: stale backup GPT wiped\n");
		}
		pa220_web_mmc_armed = 0;
		pa220_web_mmc_done_ok = 0;
		pa220_web_repart.valid = 0;
		pa220_web_repart_scan(0, &now);
		printf("[web] restore complete: %s, %u partitions\n",
		       pa220_web_repart_format_name(&now), now.count);
	}
	n = pa220_web_restore_json_head(n);
	n = pa220_web_json_append(pa220_web_json_buf,
		sizeof(pa220_web_json_buf), n,
		",\"index\":%u,\"verified\":1,\"replay\":0,"
		"\"zero_skipped\":%u,\"erase_ms\":%u,\"write_ms\":%u",
		i, skipped, erase_ms, write_ms);
	if (!i) {
		n = pa220_web_json_append(pa220_web_json_buf,
			sizeof(pa220_web_json_buf), n, ",\"format\":\"%s\"",
			pa220_web_repart_format_name(&now));
		n = pa220_web_repart_json_table(n, "table", &now);
	}
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}");
	return pa220_web_repart_respond(n);
}

/* POST /result: uBootKit continue-step contract carrying the PA-220 dry-run
 * install plan.  Parses the captured form fields, re-validates the uploaded
 * image, scans the live inventory and runs the manifest-gated planner.
 * Nothing is written here; eMMC writes happen only in POST /mmc/apply. */
static int pa220_web_build_result_response(void)
{
	struct pa220_web_form_fields fields;
	struct pa220_install_manifest manifest = pa220_web_manifest;
	struct pa220_partition_table live;
	struct pa220_image_info image;
	struct pa220_plan_component comp;
	struct pa220_target_selection selection;
	struct pa220_install_plan plan;
	enum pa220_plan_status status;
	u32 target = 0, i, n = 0;
	u64 capacity;

	if (!pa220_web_install_valid || !pa220_web_install_base ||
	    !pa220_web_install_bytes)
		return pa220_web_build_fail_json("unknown",
						 "no validated upload in RAM");
	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	/* v28c: the v24 plan-only repartition mode is removed.  It armed a
	 * write against a proposed table that was never written (sizes
	 * 100,100 + target 2 -> LBA 204824, inside the factory part2).
	 * Repartitioning is P3 (reports/pa220/K9/REPARTITION-DESIGN.md). */
	if (fields.mode[0] && strcmp(fields.mode, "existing")) {
		printf("[web] result refused: install mode %s unsupported\n",
		       fields.mode);
		return pa220_web_build_fail_json("unknown",
						 "install mode not supported");
	}
	for (i = 0; fields.target[i]; i++) {
		if (fields.target[i] < '0' || fields.target[i] > '9')
			return pa220_web_build_fail_json("unknown",
							 "invalid target partition");
		target = target * 10U + (u32)(fields.target[i] - '0');
	}
	/* The frozen uBootKit main.js posts only auto_reboot; an absent
	 * target selects the default firmware partition.  K8 device
	 * session: part3 (factory sysroot slot 2) per the user's
	 * directive -- part2 stays factory for rollback.  The dry-run
	 * plan names it explicitly before any write is authorised. */
	if (!target)
		target = 3;
	/* v28b: the raw ptable write (whole upload -> eMMC LBA 0 at
	 * /result, able to clobber the part2 rollback slot) and the cdt
	 * SPI write (0x400000, read by nothing on PA-220) are removed.
	 * Both upload types are refused outright -- before the image
	 * parse, so a parseable payload posted under these field names
	 * can never fall through to another planner.  Repartitioning is
	 * planned inside the install flow (plan -> token -> apply ->
	 * read-back verify), never written here. */
	if (!strcmp(pa220_web_install_field, "ptable") ||
	    !strcmp(pa220_web_install_field, "cdt")) {
		printf("[web] result refused: upload type %s unsupported\n",
		       pa220_web_install_field);
		return pa220_web_build_fail_json("unknown",
						 "upload type not supported");
	}
	/* v33: the OpenWrt disk system ships as *-sysupgrade.tar (kernel
	 * ELF + root tar.gz); it is installed from the running initramfs
	 * (pa220-install / sysupgrade), never written raw. */
	if (pa220_web_is_sysupgrade_tar(
		    (const u8 *)pa220_web_install_base,
		    pa220_web_install_bytes)) {
		printf("[web] result refused: OpenWrt sysupgrade tar\n");
		return pa220_web_build_fail_json("unknown",
			"OpenWrt sysupgrade .tar: boot the initramfs, then run "
			"pa220-install or sysupgrade inside it");
	}
	if (pa220_image_parse((const uint8_t *)pa220_web_install_base,
			      (uint64_t)pa220_web_install_bytes, &image))
		return pa220_web_build_fail_json("unknown",
						 "uploaded image failed validation");
	/* K8 initramfs: the uBootKit LOAD INITRAMFS page posts the RAM boot
	 * request; the upload type field or the detected format selects the
	 * boot flow instead of the eMMC/U-Boot planners. */
	if (!strcmp(pa220_web_install_field, "initramfs") ||
	    image.format == PA220_IMAGE_INITRAMFS)
		return pa220_web_build_initramfs_result();
	/* K7.5(C): a bootloader image upgrades the SPI custom window, not
	 * the eMMC firmware partitions.  Build the U-Boot plan and arm the
	 * chunked apply instead of the eMMC planner. */
	if (image.format == PA220_IMAGE_OCTEON_BOOTLOADER) {
		/* v28c: "Update & Reboot" on the U-Boot page -- the reset
		 * fires once the final /uboot/apply chunk verifies (same
		 * contract as the eMMC writer), never at /result. */
		pa220_web_apply_reboot =
		    (u8)(!strcmp(fields.auto_reboot, "true"));
		return pa220_web_build_uboot_result(&image);
	}
	if (!pa220_web_manifest_approved(&manifest))
		return pa220_web_build_fail_json("unknown",
						 "no approved install manifest");
	if (pa220_web_storage_scan(&live) || live.status != PA220_PT_OK)
		return pa220_web_build_fail_json("storage_unavailable",
						 "partition inventory unreadable");
	capacity = live.capacity;

	memset(&comp, 0, sizeof(comp));
	memcpy(comp.name, "firmware", sizeof("firmware"));
	comp.format_mask = pa220_web_format_mask(image.format);
	comp.source_offset = (image.format == PA220_IMAGE_LEGACY_UIMAGE ||
			      image.format == PA220_IMAGE_OCTEON_BOOTLOADER) ?
			     image.header_size : 0;
	comp.size_bytes = (image.format == PA220_IMAGE_LEGACY_UIMAGE ||
			   image.format == PA220_IMAGE_OCTEON_BOOTLOADER) ?
			  image.payload_size : image.total_size;
	comp.integrity_verified = 1;
	/* v22: the update-and-reboot button drives the whole flow; the
	 * reset fires automatically once the write verifies. */
	pa220_web_apply_reboot =
	    (u8)(!strcmp(fields.auto_reboot, "true"));

	memset(&selection, 0, sizeof(selection));
	memcpy(selection.component_name, "firmware", sizeof("firmware"));
	selection.partition_index = target;

	status = pa220_install_plan_build(&manifest, &live,
					  comp.size_bytes, &comp, 1,
					  &selection, 1, &plan);
	if (status != PA220_PLAN_OK)
		return pa220_web_build_fail_json("unknown",
						 pa220_plan_status_name(status));
	/* v28c (AGENTS.md): the factory part2 sectors [3968, 8004032) are
	 * the PAN-OS rollback slot -- never a write target outside the P3
	 * repartition flow, whatever partition number the form names. */
	if (plan.items[0].target_start_lba < PA220_WEB_P2_END_LBA &&
	    plan.items[0].target_start_lba + plan.items[0].target_sectors >
	    PA220_WEB_P2_START_LBA && pa220_web_factory_p2_present()) {
		printf("[web] result refused: target p%u overlaps factory part2\n",
		       plan.items[0].partition_index);
		return pa220_web_build_fail_json("unknown",
						 "target overlaps protected part2");
	}
	/* v34 (A6): the target -- named or the default p3 -- may hold an
	 * installed system (p3 is the OpenWrt root after pa220-install-p3);
	 * a raw write would destroy it unless the user ticked overwrite. */
	if (pa220_web_target_fs_guard(plan.items[0].partition_index,
				      plan.items[0].target_start_lba,
				      plan.items[0].target_sectors,
				      fields.overwrite_fs))
		return 0;
	/* K8: arm the chunked eMMC writer (state only -- the /result JSON
	 * below stays byte-identical to the frozen contract). */
	pa220_web_mmc_arm(&image, &plan, (u32)comp.source_offset,
			  (u32)comp.size_bytes);
	pa220_web_mmc_set_bootcmd = (u8)(!strcmp(fields.set_bootcmd, "true") ||
					 !strcmp(fields.set_bootcmd, "1"));

	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"status\":\"success\",\"info\":{\"name\":");
	n = pa220_web_json_string(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  pa220_web_install_name[0] ?
				  pa220_web_install_name : "firmware.bin");
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"size\":%u,\"type\":\"%s\",\"reboot\":false,"
				  "\"install\":{\"manifest\":\"%s\",\"mode\":\"%s\","
				  "\"board_compatible\":%u,\"crc_valid\":%u,"
				  "\"capacity_sectors\":%llu,"
				  "\"target_partition\":%u,"
				  "\"target_start_lba\":%llu,"
				  "\"target_sectors\":%llu,"
				  "\"required_sectors\":%llu,"
				  "\"source_offset\":%llu,\"source_size\":%llu",
				  pa220_web_install_bytes,
				  pa220_image_format_name(image.format),
				  manifest.manifest_id,
				  "existing",
				  image.board_compatible,
				  image.crc_valid,
				  (unsigned long long)capacity,
				  plan.items[0].partition_index,
				  (unsigned long long)
				  plan.items[0].target_start_lba,
				  (unsigned long long)
				  plan.items[0].target_sectors,
				  (unsigned long long)
				  plan.items[0].required_sectors,
				  (unsigned long long)
				  plan.items[0].source_offset,
				  (unsigned long long)
				  plan.items[0].source_size);
	/* "repartition":null stays: part of the frozen v24 /result contract. */
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  ",\"repartition\":null,\"set_bootcmd\":%u,"
				  "\"bootable\":%u",
				  (u32)pa220_web_mmc_set_bootcmd,
				  (u32)pa220_web_mmc_bootable);
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "}}}");
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 pa220_web_json_buf, n);
}

#ifdef PA220_WEB_HOST_TEST
/* Host fixtures reserve a plain buffer; see tests/host/http_lifecycle. */
extern int pa220_host_upload_reserve(u32 bytes, u8 **base);
#else
/* Self-contained load-address resolution: no simple_strtoul/config.h
 * dependency, so host harnesses compile this branch without defining it. */
#ifndef PA220_WEB_FALLBACK_LOAD_ADDR
#ifdef CONFIG_SYS_LOAD_ADDR
#define PA220_WEB_FALLBACK_LOAD_ADDR CONFIG_SYS_LOAD_ADDR
#else
#define PA220_WEB_FALLBACK_LOAD_ADDR 0x20000000UL
#endif
#endif
static unsigned long pa220_web_hex_addr(const char *s)
{
	unsigned long v = 0;

	if (!s)
		return 0;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	while (*s) {
		int d;

		if (*s >= '0' && *s <= '9')
			d = *s - '0';
		else if (*s >= 'a' && *s <= 'f')
			d = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'F')
			d = *s - 'A' + 10;
		else
			break;
		v = (v << 4) | (unsigned long)d;
		s++;
	}
	return v;
}

static int pa220_web_upload_reserve_ram(u32 bytes, u8 **base)
{
	unsigned long load;
	u64 mem_top;
	char *s;

	if (!gd || !gd->bd)
		return -1;
	if (bytes > HTTP_REQ_BODY_MAX)
		return -1;
	s = getenv("loadaddr");
	load = s ? pa220_web_hex_addr(s) : PA220_WEB_FALLBACK_LOAD_ADDR;
	if (load < (unsigned long)PA220_WEB_UPLOAD_MIN_ADDR)
		return -1;
	mem_top = (u64)gd->bd->bi_memstart + gd->bd->bi_memsize;
	if (!mem_top ||
	    (u64)load + bytes + PA220_WEB_UPLOAD_TOP_MARGIN > mem_top)
		return -1;
	*base = (u8 *)load;
	return 0;
}
#endif

static void pa220_web_upload_state_clear(void)
{
	pa220_web_backup_streaming = 0;
	pa220_web_drain_active = 0;
	pa220_web_drain_remaining = 0;
	pa220_web_upload_active = 0;
	pa220_web_upload_expected = 0;
	pa220_web_upload_boundary_len = 0;
	pa220_web_upload_base = NULL;
	pa220_web_upload_received = 0;
	pa220_web_upload_result = 0;
	pa220_web_upload_image = 0;
	pa220_web_upload_fail_type = 0;
	pa220_web_upload_bytes = 0;
	memset(pa220_web_upload_name, 0, sizeof(pa220_web_upload_name));
	memset(pa220_web_upload_field, 0, sizeof(pa220_web_upload_field));
	pa220_web_webterm_upload = 0;
	pa220_web_restore_upload = 0;
}
static u32 pa220_web_write_retry_deadline;
static u32 pa220_web_close_retry_deadline;

static void pa220_web_http_reset(void)
{
	http_request_parser_reset(&pa220_web_parser);
	memset(&pa220_web_info, 0, sizeof(pa220_web_info));
	memset(pa220_web_rx, 0, sizeof(pa220_web_rx));
	memset(pa220_web_response, 0, sizeof(pa220_web_response));
	pa220_web_response_len = 0;
	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	pa220_web_backup_streaming = 0;
	pa220_web_reboot_pending = 0;
	pa220_web_reboot_deadline = 0;
	pa220_web_boot_pending = 0;
	pa220_web_boot_deadline = 0;
	memset(pa220_web_boot_cmd, 0, sizeof(pa220_web_boot_cmd));
	pa220_web_request_started = 0;
	pa220_web_conn_served = 0;
	pa220_web_response_ready = 0;
	pa220_web_response_closing = 0;
	pa220_web_request_deadline = 0;
	pa220_web_write_retry_deadline = 0;
	pa220_web_close_retry_deadline = 0;
	pa220_web_upload_state_clear();
}

static void pa220_web_reset_listener(void)
{
	u8 local_ip[4];
	u32 next_iss = pa220_web_connection.iss + 0x10001U;

	memcpy(local_ip, pa220_web_connection.local_ip, sizeof(local_ip));
	tcp_ipv4_tx_clear(&pa220_web_peer);
	pa220_web_http_reset();
	tcp_core_init(&pa220_web_connection);
	(void)tcp_core_listen(&pa220_web_connection, local_ip,
			      PA220_WEB_TCP_PORT, next_iss);
}

static u16 pa220_web_request_uri_len(const struct http_request *q);

/* K3: bounded request log line for the /syslog/poll event ring.  Poll
 * requests themselves are never logged -- each poll would otherwise log
 * itself and the next poll would echo that line back, forever. */
static void pa220_web_log_request(const struct http_request *q, int status)
{
	char line[HTTP_HANDLER_SYSLOG_LINE_MAX];
	u16 method_len, uri_len, n = 0, i;
	static const char poll_uri[] = "/syslog/poll";

	if (!q) {
		http_handler_syslog_event("pa220 web: request error -> 400\n",
					  sizeof("pa220 web: request error -> 400\n") - 1);
		return;
	}
	method_len = (u16)strlen(q->method);
	uri_len = pa220_web_request_uri_len(q);
	if (method_len > 8)
		method_len = 8;
	if (uri_len > 64)
		uri_len = 64;
	if (uri_len == sizeof(poll_uri) - 1 &&
	    !memcmp(q->uri, poll_uri, sizeof(poll_uri) - 1))
		return;
	for (i = 0; i < method_len && n < sizeof(line) - 16; i++)
		line[n++] = q->method[i];
	if (n < sizeof(line) - 16)
		line[n++] = ' ';
	for (i = 0; i < uri_len && n < sizeof(line) - 16; i++)
		line[n++] = q->uri[i];
	if (n < sizeof(line) - 12)
		n += (u16)sprintf(line + n, " -> %d\n", status);
	http_handler_syslog_event(line, n);
}

static int pa220_web_build_error_response(void)
{
	/* NULL request is intentionally mapped by the existing handler to 400. */
	if (http_handler_build(NULL, NULL, pa220_web_response,
			       sizeof(pa220_web_response),
			       &pa220_web_response_len))
		return -1;
	pa220_web_logf(1, "[web] request rejected: %s, rx=%u head=\"%.*s\"\n",
	       http_request_error_string(pa220_web_parser.error),
	       (unsigned)pa220_web_parser.rx_len,
	       (int)(pa220_web_parser.rx_len < 32 ? pa220_web_parser.rx_len :
						     32),
	       (const char *)pa220_web_parser.rx);
	pa220_web_log_request(NULL, 400);
	pa220_web_response_off = 0;
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	return 0;
}

/*
 * K7.5(A): uBootKit POST /backup export contract.  The frozen main.js
 * posts multipart form fields (mode=full|range, target, start, size) and
 * consumes the reply as an octet-stream download with a Content-
 * Disposition filename.  Targets mirror the /sysinfo schema the page
 * loaded: raw:spi / raw:mmc / raw:nand for whole devices, smem:<name> for
 * the documented OEM SPI layout rows, mmc:<name> for live MBR partitions.
 * The payload never rests in RAM: the body phase refills an 8 KiB window
 * straight from flash between ACKs (a new segment is only written once
 * the previous one drained, so the bounce buffer is never aliased).
 */
#ifndef PA220_WEB_HOST_TEST
static struct spi_flash *pa220_web_backup_flash;
static block_dev_desc_t *pa220_web_backup_desc;
#endif

/* Pull the next chunk at the absolute stream offset into dst.  Host
 * builds substitute a deterministic pattern so tests can assert window
 * arithmetic without flash hardware. */
static int pa220_web_backup_fill(u8 *dst, u32 len)
{
	u64 off = pa220_web_backup_base + pa220_web_backup_done;

#ifndef PA220_WEB_HOST_TEST
	if (pa220_web_backup_source == 0) {
		if (!pa220_web_backup_flash ||
		    pa220_web_backup_flash->read(pa220_web_backup_flash,
						 (u32)off, len, dst))
			return -1;
		return 0;
	}
	/* MMC: byte-granular export.  v31: whole sectors in the window go
	 * straight into dst with one multi-block read; only an unaligned
	 * head or tail uses the 512-byte bounce sector. */
	{
		static u8 sector[512] __attribute__((aligned(128)));
		u32 got = 0;

		while (got < len) {
			u64 lba = off / 512ULL;
			u32 into = (u32)(off % 512ULL);
			u32 take = 512u - into;
			block_dev_desc_t *d = pa220_web_backup_desc;

			if (!d || !d->block_read || d->blksz != 512 ||
			    lba >= (u64)d->lba)
				return -1;
			if (!into && len - got >= 512u &&
			    !(((unsigned long)(dst + got)) & 127UL)) {
				u32 n = (len - got) / 512u;

				if ((u64)n > (u64)d->lba - lba)
					n = (u32)((u64)d->lba - lba);
				if (d->block_read(d->dev, (lbaint_t)lba, n,
						  dst + got) != n)
					return -1;
				off += (u64)n * 512ULL;
				got += n * 512u;
				continue;
			}
			if (take > len - got)
				take = len - got;
			if (d->block_read(d->dev, (lbaint_t)lba, 1, sector) != 1)
				return -1;
			memcpy(dst + got, sector + into, take);
			off += take;
			got += take;
		}
		return 0;
	}
#else
	{
		u32 i;

		for (i = 0; i < len; i++)
			dst[i] = (u8)((off + (u64)i) * 31u + 7u);
	}
	return 0;
#endif
}

/* Accept both "0x" hex and plain decimal byte counts (the page sends
 * decimal strings; the hex form keeps curl diagnostics ergonomic). */
static int pa220_web_backup_parse_u64(const char *s, u64 *out)
{
	u64 value = 0;
	int digits = 0, base = 10;

	if (!s || !*s)
		return -1;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		s += 2;
		if (!*s)
			return -1;
	}
	for (; *s; s++) {
		u8 d;

		if (*s >= '0' && *s <= '9')
			d = (u8)(*s - '0');
		else if (base == 16 && *s >= 'a' && *s <= 'f')
			d = (u8)(*s - 'a' + 10);
		else if (base == 16 && *s >= 'A' && *s <= 'F')
			d = (u8)(*s - 'A' + 10);
		else
			return -1;
		if (value > (0xFFFFFFFFFFFFFFFFULL - (u64)d) / (u64)base)
			return -1; /* overflow */
		value = value * (u64)base + (u64)d;
		digits++;
	}
	if (!digits || !out)
		return -1;
	*out = value;
	return 0;
}

/* Resolve a main.js backup target against the storage snapshot served by
 * /sysinfo.  Returns 0 and fills base/total/source, -1 on unknown or
 * absent targets.  Window totals are bounded by the target itself; the
 * 32-bit Content-Length cap is enforced by the caller. */
static int pa220_web_backup_resolve(struct http_handler_storage *st,
				    const char *target, u8 *source,
				    u64 *base, u64 *total)
{
	if (!strncmp(target, "raw:", 4)) {
		const char *dev = target + 4;

		if (!strcmp(dev, "spi")) {
			if (!st->spi_present)
				return -1;
			*source = 0;
			*base = 0;
			*total = st->spi_size;
			return 0;
		}
		if (!strcmp(dev, "mmc")) {
			if (!st->mmc_present)
				return -1;
			*source = 1;
			*base = 0;
			*total = st->mmc_size;
			return 0;
		}
		return -1; /* raw:nand and friends are absent on this board */
	}
	if (!strncmp(target, "smem:", 5)) {
		const char *name = target + 5;
		u8 i;

		for (i = 0; i < st->spi_parts; i++) {
			if (!strncmp(st->spi_part[i].name, name,
				     HTTP_HANDLER_PART_NAME_MAX)) {
				*source = 0;
				*base = st->spi_part[i].start;
				*total = st->spi_part[i].size;
				return 0;
			}
		}
		return -1;
	}
	if (!strncmp(target, "mmc:", 4)) {
		const char *name = target + 4;
		u8 i;

		for (i = 0; i < st->mmc_parts; i++) {
			char alias[16];

			/* v31: the row name is the filesystem label when
			 * there is one; "partN" keeps working as an alias. */
			snprintf(alias, sizeof(alias), "part%u",
				 (unsigned)st->mmc_part[i].index);
			if (!strncmp(st->mmc_part[i].name, name,
				     HTTP_HANDLER_PART_NAME_MAX) ||
			    (st->mmc_part[i].index && !strcmp(alias, name))) {
				*source = 1;
				*base = st->mmc_part[i].start;
				*total = st->mmc_part[i].size;
				return 0;
			}
		}
		return -1;
	}
	return -1;
}

/* Filename must survive the main.js regex: only safe ASCII inside the
 * quoted token; anything else becomes '_'. */
static void pa220_web_backup_filename(const char *target, u64 base, u64 total,
				      char *out, u16 cap)
{
	static const char hex[] = "0123456789abcdef";
	const char *p;
	u16 n = 0;
	int i;

	for (p = target; *p && n + 1 < cap; p++) {
		char c = *p;

		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		      (c >= '0' && c <= '9') || c == '.' || c == '-' ||
		      c == '_'))
			c = '_';
		out[n++] = c;
	}
	/* Range windows carry their span in the name for forensics. */
	if (base || 1) {
		if (n + 1 < cap)
			out[n++] = '_';
		for (i = 7; i >= 0 && n + 1 < cap; i--)
			out[n++] = hex[(base >> (i * 4)) & 0xf];
		if (n + 1 < cap)
			out[n++] = '_';
		for (i = 7; i >= 0 && n + 1 < cap; i--)
			out[n++] = hex[(total >> (i * 4)) & 0xf];
	}
	if (n + 5 <= cap) {
		out[n++] = '.';
		out[n++] = 'b';
		out[n++] = 'i';
		out[n++] = 'n';
	}
	out[n] = '\0';
}

/* Range windows are relative to the resolved target window (the page
 * asks for byte offsets inside the selected item, mirroring the uBootKit
 * range hint). */

/* POST /backup: resolve the requested export window, arm the flash-fed
 * stream, and advertise the full length in a 200 octet-stream header.
 * Everything that can fail is validated BEFORE the header is sent, so
 * error paths stay ordinary 400 pages. */
static int pa220_web_build_backup_response(void)
{
	struct pa220_web_form_fields fields;
	struct http_request *q = &pa220_web_parser.request;
	char disposition[96];
	u64 base = 0, total = 0, start = 0, size = 0;
	u8 source = 0;

	pa220_web_backup_streaming = 0;
	if (http_handler_get_device_info(&pa220_web_info))
		return pa220_web_build_error_response();
	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	if (strcmp(fields.mode, "full") && strcmp(fields.mode, "range"))
		return pa220_web_build_error_response();
	if (pa220_web_backup_resolve(&pa220_web_info.storage, fields.target,
				     &source, &base, &total))
		return pa220_web_build_error_response();
	if (!strcmp(fields.mode, "full")) {
		start = base;
		size = total;
	} else {
		u64 rel;

		if (pa220_web_backup_parse_u64(fields.start, &rel) ||
		    pa220_web_backup_parse_u64(fields.size, &size) ||
		    !size)
			return pa220_web_build_error_response();
		if (rel > total || size > total - rel)
			return pa220_web_build_error_response();
		start = base + rel;
	}
	if (size > 0xFFFFFFFFULL)
		return pa220_web_build_error_response(); /* u32 Content-Length */

	pa220_web_backup_filename(fields.target, start, size, disposition,
				  (u16)(sizeof(disposition) - 40));
	/* "attachment; filename=" is 21 chars; the memcpy includes the
	 * opening quote, so the name lands at offset 22. */
	memmove(disposition + 22, disposition, strlen(disposition) + 1);
	memcpy(disposition, "attachment; filename=\"", 22);
	strcat(disposition + strlen(disposition), "\"");

#ifndef PA220_WEB_HOST_TEST
	/* Bind the export source handles now (device only): the probe is
	 * cheap and the fill path must not lazily touch hardware between
	 * service-loop segments. */
	if (source == 0 && !pa220_web_backup_flash)
		pa220_web_backup_flash = pa220_web_uboot_flash(); /* v32 */
	if (source == 1 && !pa220_web_backup_desc)
		pa220_web_backup_desc = pa220_web_mmc_dev();
	if (source == 0 && !pa220_web_backup_flash)
		return pa220_web_build_error_response();
	if (source == 1 && !pa220_web_backup_desc)
		return pa220_web_build_error_response();
#endif
	pa220_web_backup_source = source;
	pa220_web_backup_base = start;
	pa220_web_backup_total = size;
	pa220_web_backup_done = 0;
	pa220_web_backup_streaming = 1;
	pa220_web_backup_t0 = (u32)get_timer(0);
	pa220_web_backup_read_ms = 0;
	pa220_web_response_len = 0;
	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	if (http_handler_build_header_ex(q, 200, "application/octet-stream",
					 NULL, (u32)size, 0, disposition,
					 pa220_web_response,
					 sizeof(pa220_web_response),
					 &pa220_web_response_len)) {
		pa220_web_backup_streaming = 0;
		return pa220_web_build_error_response();
	}
	pa220_web_log_request(q, 200);
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	return 0;
}


/* K4: drain/upload machinery sits before the response builders; the drain
 * completion path builds the final response. */
static int pa220_web_build_request_response(void);

/* K4: true 413 for announced bodies we refuse (over cap / over RAM headroom).
 * The body is not drained; the connection is closed immediately. */
static int pa220_web_build_413_response(void)
{
	struct http_request *q = &pa220_web_parser.request;
	static const char body[] = "payload too large\n";
	u16 len = 0;

	pa220_web_response_len = 0;
	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	if (http_handler_build_header(q, 413, "text/plain; charset=utf-8",
				      NULL, sizeof(body) - 1, 0,
				      pa220_web_response,
				      sizeof(pa220_web_response), &len))
		return -1;
	memcpy(pa220_web_response + len, body, sizeof(body) - 1);
	pa220_web_response_len = (u16)(len + (u16)(sizeof(body) - 1));
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	pa220_web_response_off = 0;
	return 0;
}

/* K5: 405 for web-owned resources; the Allow list comes from the shared
 * header builder, which knows the per-URI method surface. */
static int pa220_web_build_method_error(const struct http_request *request,
					int status)
{
	static const char body[] = "method not allowed\n";
	int head_only = request && !memcmp(request->method, "HEAD", 4) &&
			request->method[4] == '\0';
	u16 len = 0;

	pa220_web_response_len = 0;
	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	if (http_handler_build_header(request, status,
				      "text/plain; charset=utf-8",
				      NULL, sizeof(body) - 1, head_only,
				      pa220_web_response,
				      sizeof(pa220_web_response), &len))
		return -1;
	pa220_web_response_len = len;
	if (!head_only) {
		memcpy(pa220_web_response + len, body, sizeof(body) - 1);
		pa220_web_response_len =
			(u16)(len + (u16)(sizeof(body) - 1));
	}
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	pa220_web_response_off = 0;
	return 0;
}

static u8 pa220_web_lower(u8 c)
{
	return (c >= 'A' && c <= 'Z') ? (u8)(c + 32) : c;
}

/* Bounded case-insensitive needle scan. */
static const char *pa220_web_ci_find(const char *hay, u16 hay_len,
				     const char *needle)
{
	u16 n = (u16)strlen(needle);
	u16 i, j;

	if (!n || hay_len < n)
		return NULL;
	for (i = 0; i + n <= hay_len; i++) {
		for (j = 0; j < n; j++)
			if (pa220_web_lower((u8)hay[i + j]) !=
			    pa220_web_lower((u8)needle[j]))
				break;
		if (j == n)
			return hay + i;
	}
	return NULL;
}

/* Pull the multipart boundary out of the Content-Type header, if any. */
static void pa220_web_upload_extract_boundary(const struct http_request *q)
{
	u16 i;

	pa220_web_upload_boundary_len = 0;
	if (!q)
		return;
	for (i = 0; i < q->header_count; i++) {
		const char *v = q->headers[i].value;
		u16 vlen = (u16)strlen(v);
		const char *b;

		if (!pa220_web_ci_find(q->headers[i].name,
				       (u16)strlen(q->headers[i].name),
				       "content-type"))
			continue;
		if (!pa220_web_ci_find(v, vlen, "multipart/form-data"))
			continue;
		b = pa220_web_ci_find(v, vlen, "boundary=");
		if (b) {
			const char *p = b + 9;
			u16 n = 0;

			while (p[n] && p[n] != ';' && p[n] != ' ' && n < 70)
				n++;
			if (n >= 2 && p[0] == '"' && p[n - 1] == '"') {
				p++;
				n -= 2;
			}
			if (n) {
				memcpy(pa220_web_upload_boundary, p, n);
				pa220_web_upload_boundary_len = n;
			}
		}
		return;
	}
}

/*
 * Validate the fully buffered multipart body and reduce it to the raw file
 * payload at the sink base.  Every failure leaves upload_result == 2.
 */
static void pa220_web_upload_finish(void)
{
	u32 total = pa220_web_upload_received;
	u8 *body = pa220_web_upload_base;
	u16 blen = pa220_web_upload_boundary_len;
	u32 scan_end, p, payload_start = 0, payload_end = 0, file_size;
	u8 elf = 0;

	pa220_web_upload_result = 2;
	pa220_web_upload_fail_type = 1; /* part_not_found */
	pa220_web_upload_bytes = 0;
	if (!body || !blen || total != pa220_web_upload_expected ||
	    total < (u32)(blen + 8U))
		return;

	/* Part header ends at the first CRLFCRLF (bounded to the first 2KB). */
	scan_end = total < 2048U ? total : 2048U;
	for (p = 0; p + 4 <= scan_end; p++)
		if (body[p] == '\r' && body[p + 1] == '\n' &&
		    body[p + 2] == '\r' && body[p + 3] == '\n')
			break;
	if (p + 4 > scan_end)
		return;
	payload_start = p + 4;

	/* Closing delimiter: CRLF "--" boundary "--" (epilogue tolerated,
	 * searched within the last 1KB so a huge payload is never scanned). */
	{
		u32 start = total > 1024U ? total - 1024U : 0;
		u32 found = 0;

		if (start < payload_start)
			start = payload_start;
		for (p = start; p + (u32)blen + 6U <= total; p++) {
			if (body[p] == '\r' && body[p + 1] == '\n' &&
			    body[p + 2] == '-' && body[p + 3] == '-' &&
			    !memcmp(body + p + 4, pa220_web_upload_boundary,
				    blen) &&
			    body[p + 4 + blen] == '-' &&
			    body[p + 5 + blen] == '-') {
				found = 1;
				payload_end = p;
				break;
			}
		}
		if (!found)
			return;
	}
	if (payload_end <= payload_start)
		return;
	file_size = payload_end - payload_start;

	/* filename="..." from the part header (best effort, bounded). */
	{
		const char *fn = pa220_web_ci_find(
			(const char *)body, (u16)payload_start, "filename=\"");
		u16 i;

		if (fn) {
			const char *v = fn + 10;

			for (i = 0; i < HTTP_HANDLER_TEXT_MAX - 1 &&
				    &v[i] < (const char *)body + payload_start &&
				    v[i] != '"';
			     i++)
				pa220_web_upload_name[i] = v[i];
			pa220_web_upload_name[i] = '\0';
		}
	}

	/* uBootKit upgrade type: the multipart part name (firmware/uboot/
	 * initramfs/...).  Best effort, bounded, same header window. */
	{
		const char *fn = pa220_web_ci_find(
			(const char *)body, (u16)payload_start, "name=\"");
		u16 i;

		if (fn) {
			const char *v = fn + 6;

			for (i = 0; i < sizeof(pa220_web_upload_field) - 1 &&
				    &v[i] < (const char *)body + payload_start &&
				    v[i] != '\"';
			     i++)
				pa220_web_upload_field[i] = v[i];
			pa220_web_upload_field[i] = '\0';
		}
	}

	if (file_size >= 4 && body[payload_start] == 0x7f &&
	    body[payload_start + 1] == 'E' && body[payload_start + 2] == 'L' &&
	    body[payload_start + 3] == 'F')
		elf = 1;
	/* K8 initramfs: gzip (0x1f 0x8b, CM=8) or cpio newc payloads are
	 * the uBootKit initramfs upload type -- flagged for the /result RAM
	 * boot flow. */
	else if (file_size >= 64 &&
		 ((body[payload_start] == 0x1f &&
		  body[payload_start + 1] == 0x8b &&
		  body[payload_start + 2] == 8) ||
		  !memcmp(body + payload_start, "070701", 6)))
		elf = 2;

	memmove(body, body + payload_start, file_size);
	pa220_web_upload_bytes = file_size;
	pa220_web_upload_image = elf;
	pa220_web_upload_result = 1;
	pa220_web_upload_fail_type = 0;
	/* K5: persist the validated payload across connections so the
	 * separate POST /result exchange can plan against it. */
	pa220_web_install_valid = 1;
	pa220_web_uboot_armed = 0; /* a new image invalidates an armed plan */
	pa220_web_mmc_armed = 0;
	pa220_web_apply_reboot = 0;
	pa220_web_boot_pending = 0; /* a new image cancels an armed boot */
	pa220_web_install_base = pa220_web_upload_base;
	pa220_web_install_bytes = file_size;
	pa220_web_install_image = elf;
	memcpy(pa220_web_install_name, pa220_web_upload_name,
	       sizeof(pa220_web_install_name));
	memcpy(pa220_web_install_field, pa220_web_upload_field,
	       sizeof(pa220_web_install_field));
}

/*
 * K8 v27: /webterm/upload file-info parser.  Identical multipart payload
 * extraction to pa220_web_upload_finish (filename + raw payload at the
 * sink base) but it deliberately does NOT arm the firmware install plan:
 * a web terminal file upload is informational only.
 */
static void pa220_web_webterm_upload_finish(void)
{
	u32 total = pa220_web_upload_received;
	u8 *body = pa220_web_upload_base;
	u16 blen = pa220_web_upload_boundary_len;
	u32 scan_end, p, payload_start = 0, payload_end = 0, file_size;

	pa220_web_upload_result = 2;
	pa220_web_upload_fail_type = 1;
	pa220_web_upload_bytes = 0;
	if (!body || !blen || total != pa220_web_upload_expected ||
	    total < (u32)(blen + 8U))
		return;

	scan_end = total < 2048U ? total : 2048U;
	for (p = 0; p + 4 <= scan_end; p++)
		if (body[p] == '\r' && body[p + 1] == '\n' &&
		    body[p + 2] == '\r' && body[p + 3] == '\n')
			break;
	if (p + 4 > scan_end)
		return;
	payload_start = p + 4;

	{
		u32 start = total > 1024U ? total - 1024U : 0;
		u32 found = 0;

		if (start < payload_start)
			start = payload_start;
		for (p = start; p + (u32)blen + 6U <= total; p++) {
			if (body[p] == '\r' && body[p + 1] == '\n' &&
			    body[p + 2] == '-' && body[p + 3] == '-' &&
			    !memcmp(body + p + 4, pa220_web_upload_boundary,
				    blen) &&
			    body[p + 4 + blen] == '-' &&
			    body[p + 5 + blen] == '-') {
				found = 1;
				payload_end = p;
				break;
			}
		}
		if (!found)
			return;
	}
	if (payload_end <= payload_start)
		return;
	file_size = payload_end - payload_start;

	{
		const char *fn = pa220_web_ci_find(
			(const char *)body, (u16)payload_start, "filename=\"");
		u16 i;

		if (fn) {
			const char *v = fn + 10;

			for (i = 0; i < HTTP_HANDLER_TEXT_MAX - 1 &&
				    &v[i] < (const char *)body + payload_start &&
				    v[i] != '"';
			     i++)
				pa220_web_upload_name[i] = v[i];
			pa220_web_upload_name[i] = '\0';
		}
	}

	memmove(body, body + payload_start, file_size);
	pa220_web_upload_bytes = file_size;
	pa220_web_upload_result = 1;
	pa220_web_upload_fail_type = 0;
}

/*
 * Decide the sink for the announced body.  Returns 0 when the drain may
 * proceed, -1 when the request must be answered with 413 without draining.
 */
static int pa220_web_upload_begin(const struct http_request *q)
{
	u32 cl = q ? q->content_length : 0;
	u8 *base = NULL;

	pa220_web_upload_state_clear();
	pa220_web_upload_expected = cl;
	if (!q || memcmp(q->method, "POST", 4) || q->method[4])
		return 0; /* null drain: count bytes, no sink */
	if (pa220_web_request_uri_len(q) == 12 &&
	    !memcmp(q->uri, "/api/storage", 12))
		return 0; /* GET-only resource; the dispatcher answers 405 */

	/* K5: POST /result captures its small multipart form fields; the
	 * install plan is built after the drain completes. */
	if (pa220_web_request_uri_len(q) == 7 &&
	    !memcmp(q->uri, "/result", 7)) {
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K7.5(A): POST /backup carries the same small multipart form
	 * (mode/target/start/size); the export window is resolved and the
	 * body streams from flash after the drain completes.  GET /backup
	 * falls through to the null drain and the dispatcher answers 405. */
	if (pa220_web_request_uri_len(q) == 7 &&
	    !memcmp(q->uri, "/backup", 7)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* GET-only-ish: the dispatcher 405s */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K8 v25: POST /network/set captures its small form the same
	 * way /env/set does; the operation runs after the drain. */
	if (pa220_web_request_uri_len(q) == 12 &&
	    !memcmp(q->uri, "/network/set", 12)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K8.5: POST /env/set|del|reset capture their small form the
	 * same way /result does; the operation runs after the drain. */
	if (pa220_web_request_uri_len(q) >= 5 &&
	    !memcmp(q->uri, "/env/", 5)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K7.5(C): POST /uboot/apply carries the small confirm form
	 * (confirm/offset); the gated chunk write runs after the drain. */
	if (pa220_web_request_uri_len(q) == 12 &&
	    !memcmp(q->uri, "/uboot/apply", 12)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K8: POST /mmc/apply carries the same small confirm form. */
	if (pa220_web_request_uri_len(q) == 10 &&
	    !memcmp(q->uri, "/mmc/apply", 10)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}
	/* R stage: POST /restore/plan carries a small form; a segment is a
	 * raw (non-multipart) body landing at the RAM load area. */
	if (pa220_web_request_uri_len(q) == 13 &&
	    !memcmp(q->uri, "/restore/plan", 13)) {
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}
	if (pa220_web_request_uri_len(q) > 17 &&
	    !memcmp(q->uri, "/restore/segment?", 17)) {
		if (!cl || cl > PA220_WEB_RESTORE_SEG)
			return -1; /* 413: one segment at most */
#ifdef PA220_WEB_HOST_TEST
		if (pa220_host_upload_reserve(cl, &base))
			return -1;
#else
		if (pa220_web_upload_reserve_ram(cl, &base))
			return -1;
#endif
		/* The segment overwrites any staged firmware image. */
		pa220_web_install_invalidate();
		pa220_web_upload_active = 1;
		pa220_web_restore_upload = 1;
		pa220_web_upload_base = base;
		return 0;
	}
	/* v34: POST /boot/plan and /boot/apply carry small forms. */
	if ((pa220_web_request_uri_len(q) == 10 &&
	     !memcmp(q->uri, "/boot/plan", 10)) ||
	    (pa220_web_request_uri_len(q) == 11 &&
	     !memcmp(q->uri, "/boot/apply", 11))) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}
	/* P3: POST /repart/plan and /repart/apply carry small forms. */
	if ((pa220_web_request_uri_len(q) == 12 &&
	     !memcmp(q->uri, "/repart/plan", 12)) ||
	    (pa220_web_request_uri_len(q) == 13 &&
	     !memcmp(q->uri, "/repart/apply", 13))) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}
	/* K8 v27: POST /webterm/exec carries the small "cmd" form field;
	 * the command runs after the drain. */
	if (pa220_web_request_uri_len(q) == 13 &&
	    !memcmp(q->uri, "/webterm/exec", 13)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K8 v27: POST /mac/set carries the small "mac_data" form field. */
	if (pa220_web_request_uri_len(q) == 8 &&
	    !memcmp(q->uri, "/mac/set", 8)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 2;
		pa220_web_upload_extract_boundary(q);
		if (cl > PA220_WEB_RESULT_CAPTURE_MAX)
			return -1; /* 413: form capture overflow */
		pa220_web_upload_base = pa220_web_result_capture;
		return 0;
	}

	/* K8 v27: POST /webterm/upload captures a generic file into RAM
	 * (same drain as /upload) but is informational only -- the webterm
	 * finish parser extracts name/size without arming the install plan. */
	if (pa220_web_request_uri_len(q) == 15 &&
	    !memcmp(q->uri, "/webterm/upload", 15)) {
		if (memcmp(q->method, "POST", 4) || q->method[4])
			return 0; /* the dispatcher answers 405 */
		pa220_web_upload_active = 1;
		pa220_web_upload_result = 2;
		pa220_web_upload_fail_type = 1;
		pa220_web_upload_extract_boundary(q);
		if (!pa220_web_upload_boundary_len || !cl)
			return 0; /* sink stays NULL: finish reports the framing failure */
		pa220_web_webterm_upload = 1;
		/* v33: the file lands on the staged firmware image. */
		pa220_web_install_invalidate();
#ifdef PA220_WEB_HOST_TEST
		if (pa220_host_upload_reserve(cl, &base))
			return -1;
#else
		if (pa220_web_upload_reserve_ram(cl, &base))
			return -1;
#endif
		pa220_web_upload_base = base;
		return 0;
	}

	if (pa220_web_request_uri_len(q) != 7 ||
	    memcmp(q->uri, "/upload", 7))
		return 0; /* null drain: count bytes, no RAM sink */

	pa220_web_upload_active = 1;
	pa220_web_upload_result = 2;
	pa220_web_upload_fail_type = 1;
	pa220_web_upload_extract_boundary(q);
	if (!pa220_web_upload_boundary_len || !cl)
		return 0; /* sink stays NULL: finish reports the framing failure */
	/* v33: a new image replaces the staged one; armed plans die here. */
	pa220_web_install_invalidate();
#ifdef PA220_WEB_HOST_TEST
	if (pa220_host_upload_reserve(cl, &base))
		return -1;
#else
	if (pa220_web_upload_reserve_ram(cl, &base))
		return -1;
#endif
	pa220_web_upload_base = base;
	return 0;
}

/* Consume one drained chunk.  Completing the drain builds the response. */
static void pa220_web_drain_chunk(const u8 *data, u16 len, u32 now)
{
	u32 take = len;

	if (len > pa220_web_drain_remaining) {
		/* More bytes than announced: framing violation, fail closed. */
		pa220_web_drain_active = 0;
		pa220_web_upload_active = 0;
		(void)pa220_web_build_error_response();
		return;
	}
	if (pa220_web_upload_active && take && pa220_web_upload_base)
		memcpy(pa220_web_upload_base + pa220_web_upload_received,
		       data, (size_t)take);
	pa220_web_upload_received += take;
	pa220_web_drain_remaining -= take;
	/* Every delivered chunk pushes the inactivity deadline out. */
	pa220_web_request_deadline = now + PA220_WEB_REQUEST_TIMEOUT_MS;
	if (pa220_web_drain_remaining)
		return;
	pa220_web_drain_active = 0;
	if (pa220_web_upload_active == 1) {
		if (pa220_web_restore_upload) {
			pa220_web_upload_bytes = pa220_web_upload_received;
			pa220_web_upload_result = 1;
		} else if (pa220_web_webterm_upload)
			pa220_web_webterm_upload_finish();
		else
			pa220_web_upload_finish();
	}
	(void)pa220_web_build_request_response();
}

/* K2: bounded request-target length for exact fsdata lookups. */
static u16 pa220_web_request_uri_len(const struct http_request *q)
{
	u16 n;
	if (!q)
		return 0;
	for (n = 0; n < HTTP_REQ_URI_MAX && q->uri[n]; n++)
		;
	return n;
}

/* Bounded method probe; never normalizes case or token order. */
static u8 pa220_web_method_get_or_head(const struct http_request *q)
{
	u16 n;
	if (!q)
		return 0;
	for (n = 0; n < sizeof(q->method) && q->method[n]; n++)
		;
	if (n == 3 && !memcmp(q->method, "GET", 3))
		return 1;
	if (n == 4 && !memcmp(q->method, "HEAD", 4))
		return 1;
	return 0;
}

/*
 * K2: serve a generated fsdata asset.  The header advertises the full
 * asset length (u32) and Content-Encoding for pre-gzipped assets; the
 * body itself streams from the read-only asset table in MSS-sized
 * segments.  HEAD advertises the same length with no body.
 */
static int pa220_web_build_asset_response(
	const struct http_request *request,
	const struct pa220_fsdata_asset *asset, int status)
{
	int head_only = request && !memcmp(request->method, "HEAD", 4) &&
			request->method[4] == '\0';
	const char *encoding =
		(asset->flags & PA220_FSDATA_FLAG_GZIP) ? "gzip" : NULL;

	pa220_web_response_len = 0;
	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	if (http_handler_build_header(request, status,
					      asset->content_type, encoding,
					      asset->length, head_only,
					      pa220_web_response,
					      sizeof(pa220_web_response),
					      &pa220_web_response_len))
		return -1;
	if (!head_only) {
		pa220_web_body_data = asset->data;
		pa220_web_body_len = asset->length;
	}
	pa220_web_log_request(request, status);
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	return 0;
}

/* K8.5: user-editable environment keys.  Default-deny: any name outside
 * this list is rejected so the web recovery contract, network runtime
 * keys and everything u-boot internals rely on stay untouched. */
static const char *const pa220_web_env_allowlist[] = {
	"bootcmd", "bootdelay", "bootpart", "loadaddr", "ramimage",
	"ipaddr", "serverip", "netmask", "gatewayip", "dnsip",
	"autoload", "ethact", "ethprime",
	"pa220_web_log", /* v34: serial verbosity 0..2 */
};

static int pa220_web_env_allowed(const char *name)
{
	unsigned i;

	if (!name || !name[0] || strlen(name) >= 32)
		return 0;
	for (i = 0;
	     i < sizeof(pa220_web_env_allowlist) /
		 sizeof(pa220_web_env_allowlist[0]);
	     i++)
		if (!strcmp(name, pa220_web_env_allowlist[i]))
			return 1;
	return 0;
}

/* GET /env/list: printenv-style lines over the editable set -- the
 * frozen uBootKit main.js parses exactly this shape.  v28c: like the
 * upstream printenv list, only variables that are actually set are
 * listed.  Listing unset names as empty rows made the page's Add
 * button refuse every editable name ("already exists") and its Delete
 * button fail with "variable is not set". */
static int pa220_web_build_env_list(void)
{
	static char body[1600];
	u32 n = 0;
	int i, count = (int)(sizeof(pa220_web_env_allowlist) /
			     sizeof(pa220_web_env_allowlist[0]));

	for (i = 0; i < count; i++) {
		const char *v = getenv(pa220_web_env_allowlist[i]);

		if (v && *v)
			n += (u32)snprintf(body + n, sizeof(body) - n,
					   "%s=%s\n",
					   pa220_web_env_allowlist[i], v);
	}
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "text/plain",
						 body, n);
}

static int pa220_web_build_env_ok(void)
{
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "text/plain", "ok", 2);
}

static int pa220_web_build_env_fail(const char *msg)
{
	printf("[web] env rejected: %s\n", msg);
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 400, "text/plain",
						 msg, (u32)strlen(msg));
}

/* POST /env/set|unset|reset/single: one serial line per operation,
 * default-deny on the name, saveenv() before the response is built. */
static int pa220_web_build_env_op(const char *op)
{
	struct pa220_web_form_fields fields;
	const char *dflt;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	if (!pa220_web_env_allowed(fields.ename)) {
		printf("[web] env %s rejected: \"%s\" is not editable\n",
		       op, fields.ename[0] ? fields.ename : "<empty>");
		return pa220_web_build_env_fail(
			"name is not in the editable set");
	}
	if (!strcmp(op, "set")) {
		if (setenv(fields.ename, fields.evalue)) {
			printf("[web] env set %s: setenv failed\n",
			       fields.ename);
			return pa220_web_build_env_fail(
				"setenv rejected the value");
		}
	} else if (!strcmp(op, "unset")) {
		if (!getenv(fields.ename)) {
			printf("[web] env unset %s: not present\n",
			       fields.ename);
			return pa220_web_build_env_fail(
				"variable is not set");
		}
		if (setenv(fields.ename, NULL)) {
			printf("[web] env unset %s: setenv failed\n",
			       fields.ename);
			return pa220_web_build_env_fail(
				"setenv rejected the delete");
		}
	} else { /* reset/single */
		dflt = getenv_default(fields.ename);
		if (!dflt) {
			printf("[web] env reset %s: no default\n",
			       fields.ename);
			return pa220_web_build_env_fail(
				"variable has no default");
		}
		if (setenv(fields.ename, dflt)) {
			printf("[web] env reset %s: setenv failed\n",
			       fields.ename);
			return pa220_web_build_env_fail(
				"setenv rejected the value");
		}
	}
	if (pa220_web_saveenv()) {
		printf("[web] env %s %s: saveenv failed\n", op,
		       fields.ename);
		return pa220_web_build_env_fail(
			"environment could not be saved");
	}
	printf("[web] env %s %s=%s saved\n", op, fields.ename,
	       getenv(fields.ename) ? getenv(fields.ename) : "");
	return pa220_web_build_env_ok();
}

/* POST /env/reset/all: reset every editable variable that has a
 * factory default; variables without one are left untouched. */
static int pa220_web_build_env_reset_all(void)
{
	int i, count = (int)(sizeof(pa220_web_env_allowlist) /
			     sizeof(pa220_web_env_allowlist[0]));

	for (i = 0; i < count; i++) {
		const char *dflt = getenv_default(pa220_web_env_allowlist[i]);

		if (dflt && strcmp(dflt, getenv(pa220_web_env_allowlist[i]) ?
				   getenv(pa220_web_env_allowlist[i]) : ""))
			if (setenv(pa220_web_env_allowlist[i], dflt)) {
				printf("[web] env reset-all %s: setenv "
				       "failed\n",
				       pa220_web_env_allowlist[i]);
				return pa220_web_build_env_fail(
					"setenv rejected the value");
			}
	}
	if (pa220_web_saveenv()) {
		printf("[web] env reset-all: saveenv failed\n");
		return pa220_web_build_env_fail(
			"environment could not be saved");
	}
	printf("[web] env reset-all saved\n");
	return pa220_web_build_env_ok();
}

/* POST /env/restore: import a printenv-style dump; lines naming
 * variables outside the editable set are skipped, so a full factory
 * dump restores the user keys without touching the contract keys. */
static int pa220_web_build_env_restore(void)
{
	struct pa220_web_form_fields fields;
	const char *p;
	int applied = 0;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	for (p = fields.envfile; *p; ) {
		const char *eol = strchr(p, '\n');
		const char *eq = strchr(p, '=');
		size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
		char name[32];
		size_t name_len;

		if (!eq || eq >= p + line_len) {
			if (!eol)
				break;
			p = eol + 1;
			continue;
		}
		name_len = (size_t)(eq - p);
		if (name_len >= sizeof(name)) {
			if (!eol)
				break;
			p = eol + 1;
			continue;
		}
		memcpy(name, p, name_len);
		name[name_len] = '\0';
		if (pa220_web_env_allowed(name)) {
			char value[256];
			size_t value_len = line_len - name_len - 1;

			if (value_len >= sizeof(value))
				value_len = sizeof(value) - 1;
			memcpy(value, eq + 1, value_len);
			value[value_len] = '\0';
			if (!setenv(name, value)) {
				pa220_web_logf(2, "[web] env restore %s=%s\n", name,
				       value);
				applied++;
			}
		}
		if (!eol)
			break;
		p = eol + 1;
	}
	if (!applied) {
		printf("[web] env restore: nothing editable imported\n");
		return pa220_web_build_env_fail(
			"no editable variables imported");
	}
	if (pa220_web_saveenv()) {
		printf("[web] env restore: saveenv failed\n");
		return pa220_web_build_env_fail(
			"environment could not be saved");
	}
	printf("[web] env restore saved: %d variables\n", applied);
	return pa220_web_build_env_ok();
}

/* K8 v25: network settings for the frozen main.js networkManager.
 * GET  /network/info  -> {"ipaddr":..,"netmask":..,"serverip":..}
 * POST /network/set   -> multipart ipaddr/netmask/serverip; "ok" body.
 * POST /network/reset -> restore the factory default of each variable
 *                        (unset when none exists); "ok" body.
 * All three persist through the same setenv+saveenv path as /env/set
 * and are allowlist-bound to exactly these three names. */
static int pa220_web_ip4_octet(const char *s, int *off_out)
{
	int v = 0, digits = 0, o = *off_out;

	while (s[o] >= '0' && s[o] <= '9') {
		v = v * 10 + (s[o] - '0');
		o++;
		digits++;
		if (digits > 3 || v > 255)
			return -1;
	}
	if (!digits)
		return -1;
	*off_out = o;
	return v;
}

/* Pure dotted-quad parse (no host-address policy: netmasks start
 * with 255, which the device-address guard below would reject). */
static int pa220_web_ip4_parse(const char *s)
{
	int o = 0, a, b, c, d;

	if (!s || !s[0])
		return 0;
	a = pa220_web_ip4_octet(s, &o);
	if (a < 0 || s[o++] != '.')
		return 0;
	b = pa220_web_ip4_octet(s, &o);
	if (b < 0 || s[o++] != '.')
		return 0;
	c = pa220_web_ip4_octet(s, &o);
	if (c < 0 || s[o++] != '.')
		return 0;
	d = pa220_web_ip4_octet(s, &o);
	if (d < 0 || s[o])
		return 0;
	return (a << 24) | (b << 16) | (c << 8) | d;
}

static int pa220_web_ip4_valid(const char *s)
{
	int a = s ? pa220_web_ip4_parse(s) : 0;

	if (!a)
		return 0;
	if ((a >> 24) == 0 || (a >> 24) == 127 || (a >> 24) >= 224)
		return 0; /* no unspecified/loopback/class-D+ device addrs */
	return a;
}

static int pa220_web_netmask_valid(const char *s)
{
	int v = pa220_web_ip4_parse(s), i, seen_zero = 0;

	if (!v)
		return 0;
	for (i = 31; i >= 0; i--) {
		if (v & (1 << i)) {
			if (seen_zero)
				return 0; /* non-contiguous mask */
		} else {
			seen_zero = 1;
		}
	}
	return 1;
}

static int pa220_web_build_network_info(void)
{
	static char body[192];
	const char *v[3];
	int i;
	u32 n = 0;
	static const char *const keys[3] = {
		"ipaddr", "netmask", "serverip"
	};

	n += (u32)snprintf(body + n, sizeof(body) - n, "{");
	for (i = 0; i < 3; i++) {
		v[i] = getenv(keys[i]);
		if (!v[i] || !v[i][0])
			/* Unset tracks the original uBootKit failsafe
			 * factory defaults so the page prefills them. */
			v[i] = getenv_default(keys[i]);
		n += (u32)snprintf(body + n, sizeof(body) - n,
				   "%s\"%s\":\"%s\"",
				   i ? "," : "", keys[i],
				   v[i] && v[i][0] ? v[i] : "");
	}
	n += (u32)snprintf(body + n, sizeof(body) - n, "}");
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 body, n);
}

static int pa220_web_build_network_set(void)
{
	struct pa220_web_form_fields fields;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	if (!pa220_web_ip4_valid(fields.ipaddr))
		return pa220_web_build_env_fail("invalid ipaddr");
	if (!pa220_web_netmask_valid(fields.netmask))
		return pa220_web_build_env_fail("invalid netmask");
	if (!pa220_web_ip4_valid(fields.serverip))
		return pa220_web_build_env_fail("invalid serverip");
	if (setenv("ipaddr", fields.ipaddr) || setenv("netmask", fields.netmask) ||
	    setenv("serverip", fields.serverip)) {
		printf("[web] network set: setenv failed\n");
		return pa220_web_build_env_fail("setenv rejected the value");
	}
	if (pa220_web_saveenv()) {
		printf("[web] network set: saveenv failed\n");
		return pa220_web_build_env_fail("environment could not be saved");
	}
	printf("[web] network set ipaddr=%s netmask=%s serverip=%s saved\n",
	       fields.ipaddr, fields.netmask, fields.serverip);
	return pa220_web_build_env_ok();
}

static int pa220_web_build_network_reset(void)
{
	static const char *const keys[3] = {
		"ipaddr", "netmask", "serverip"
	};
	int i;

	for (i = 0; i < 3; i++) {
		const char *dflt = getenv_default(keys[i]);

		if (setenv(keys[i], dflt)) {
			printf("[web] network reset %s: setenv failed\n",
			       keys[i]);
			return pa220_web_build_env_fail(
				"setenv rejected the value");
		}
	}
	if (pa220_web_saveenv()) {
		printf("[web] network reset: saveenv failed\n");
		return pa220_web_build_env_fail("environment could not be saved");
	}
	printf("[web] network reset to factory defaults saved\n");
	return pa220_web_build_env_ok();
}

/* ================= K8 v27: MAC (EEPROM TLV backend) =================
 * The PA-220 stores its MAC descriptor as an EEPROM TLV tuple of type
 * EEPROM_MAC_ADDR_TYPE (octeon_eeprom_mac_addr_t: header + base[6] +
 * count).  At boot __octeon_board_get_mac_addr() loads it into
 * gd->arch.mac_desc, so /mac/info reads that RAM copy directly.  /mac/set
 * rewrites the tuple through the existing write_tlv_tuple() helper and
 * refreshes gd->arch.mac_desc so the running system uses the new base.
 * The frontend contract (frozen main.js macManager):
 *   GET  /mac/info  -> {"part_name":"...","macs":["AA:BB:...",...]}
 *   POST /mac/set   -> field mac_data = ';'-separated MACs, body "ok"
 *
 * K8 Stage 3 storage-layout alignment with uBootKit's mac module: the
 * upstream module stores MAC data in a flash partition named by
 * CONFIG_MAC_PART_NAME at CONFIG_MAC_OFFSET_IN_PART, with
 * CONFIG_MAC_COUNT entries in RAW_HEX or ASCII format.  The PA-220
 * EEPROM TLV backend is the hardware-specific equivalent, but the
 * layout configuration is made explicit and configurable here so the
 * storage-layout contract matches uBootKit:
 *   PA220_MAC_PART_NAME  -- the "part_name" reported in /mac/info
 *   PA220_MAC_COUNT      -- max MAC entries (uBootKit CONFIG_MAC_COUNT)
 *   PA220_MAC_TYPE_RAW   -- 1 = raw 6-byte entries (uBootKit RAW_HEX)
 * The PA-220 always stores raw bytes (the EEPROM TLV base[6] + count
 * layout is inherently RAW_HEX), so PA220_MAC_TYPE_RAW is fixed at 1.
 */
#define PA220_MAC_PART_NAME   "EEPROM"
#define PA220_MAC_COUNT       16
#define PA220_MAC_TYPE_RAW    1

/* v31: derived MAC i = base + i as one 48-bit number (carry into the
 * upper octets).  The old code added i to the last octet only, so a base
 * ending in 0xF8 showed ...:F8, ...:00 instead of ...:F9:00. */
static void pa220_web_mac_add(const unsigned char *base, unsigned int add,
			      unsigned char *out)
{
	int k;
	unsigned int carry = add;

	for (k = 5; k >= 0; k--) {
		unsigned int v = (unsigned int)base[k] + (carry & 0xffU);

		carry = (carry >> 8) + (v >> 8);
		out[k] = (unsigned char)v;
	}
}

/* Parse one hex byte "XX" (case-insensitive) at *sp; advance on success. */
static int pa220_web_mac_hex_byte(const char **sp, unsigned char *out)
{
	const char *p = *sp;
	unsigned v = 0;
	int i;

	for (i = 0; i < 2; i++) {
		char c = *p++;

		if (c >= '0' && c <= '9')
			v = v * 16u + (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v = v * 16u + (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v = v * 16u + (unsigned)(c - 'A' + 10);
		else
			return -1;
	}
	*out = (unsigned char)v;
	*sp = p;
	return 0;
}

/* Validate and parse a "XX:XX:XX:XX:XX:XX" MAC into 6 bytes. */
static int pa220_web_mac_parse(const char *s, unsigned char out[6])
{
	const char *p = s;
	int i;

	if (!s)
		return -1;
	for (i = 0; i < 6; i++) {
		if (i) {
			if (*p != ':')
				return -1;
			p++; /* consume the separator */
		}
		if (pa220_web_mac_hex_byte(&p, &out[i]))
			return -1;
	}
	if (*p != '\0')
		return -1;
	return 0;
}

static int pa220_web_build_mac_info(void)
{
	const unsigned char *base = gd->arch.mac_desc.mac_addr_base;
	unsigned int count = gd->arch.mac_desc.count;
	u32 n = 0;
	unsigned int i;

	unsigned int shown;

	/* Always surface at least the base MAC so the page has data.  v31:
	 * "count" is the real EEPROM count (the list is capped at
	 * PA220_MAC_COUNT rows); "base" is the only stored address. */
	shown = count ? count : 1;
	if (shown > PA220_MAC_COUNT)
		shown = PA220_MAC_COUNT;

	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n,
				  "{\"part_name\":\"%s\",\"count\":%u,"
				  "\"base\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
				  "\"macs\":[", PA220_MAC_PART_NAME, count,
				  base[0], base[1], base[2], base[3], base[4],
				  base[5]);
	for (i = 0; i < shown; i++) {
		unsigned char mac[6];

		pa220_web_mac_add(base, i, mac);
		n = pa220_web_json_append(pa220_web_json_buf,
					  sizeof(pa220_web_json_buf), n,
					  "%s\"%02X:%02X:%02X:%02X:%02X:%02X\"",
					  i ? "," : "",
					  mac[0], mac[1], mac[2],
					  mac[3], mac[4], mac[5]);
	}
	n = pa220_web_json_append(pa220_web_json_buf,
				  sizeof(pa220_web_json_buf), n, "]}");
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						  200, "application/json",
						  pa220_web_json_buf, n);
}

static int pa220_web_build_mac_set(void)
{
	struct pa220_web_form_fields fields;
	octeon_eeprom_mac_addr_t mac;
	const char *p;
	unsigned int count = 0;
	unsigned char first[6];

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	if (!fields.mac_data[0])
		return pa220_web_build_fail_json("no_mac_data",
						 "mac_data field is required");

	/* Validate every ';'-separated MAC; the first becomes the base. */
	memset(&mac, 0, sizeof(mac));
	for (p = fields.mac_data;;) {
		const char *end = strchr(p, ';');
		unsigned char bytes[6];

		if (end)
			*((char *)end) = '\0';
		if (pa220_web_mac_parse(p, bytes)) {
			if (end)
				*((char *)end) = ';';
			return pa220_web_build_fail_json("invalid_mac",
						       "malformed MAC address");
		}
		if (!count)
			memcpy(first, bytes, 6);
		count++;
		if (!end)
			break;
		*((char *)end) = ';';
		p = end + 1;
		if (!*p)
			break;
	}
	if (!count || count > PA220_MAC_COUNT)
		return pa220_web_build_fail_json("invalid_mac_count",
					       "MAC count out of range");
	/* v31: only base + count are stored.  The list the page sends is
	 * base, base+1, ... (derived), so its length is NOT the count: the
	 * page shows at most PA220_MAC_COUNT rows and the factory count is
	 * 255.  Use the explicit mac_count field, else keep the current
	 * count; the list length is only a fallback for an empty tuple. */
	if (fields.mac_count[0]) {
		const char *c = fields.mac_count;
		unsigned int v = 0;

		while (*c >= '0' && *c <= '9' && v < 1000)
			v = v * 10U + (unsigned int)(*c++ - '0');
		if (*c || !v || v > 255)
			return pa220_web_build_fail_json("invalid_mac_count",
					"mac_count must be 1..255");
		count = v;
	} else if (gd->arch.mac_desc.count) {
		count = gd->arch.mac_desc.count;
	}
	if ((first[0] & 1) || !(first[0] | first[1] | first[2] | first[3] |
				first[4] | first[5]))
		return pa220_web_build_fail_json("invalid_mac",
				"base MAC must be a non-zero unicast address");

	mac.header.type = EEPROM_MAC_ADDR_TYPE;
	mac.header.length = sizeof(octeon_eeprom_mac_addr_t);
	mac.header.checksum = 0;
	mac.header.major_version = OCTEON_EEPROM_MAC_ADDR_MAJOR_VER;
	mac.header.minor_version = OCTEON_EEPROM_MAC_ADDR_MINOR_VER;
	memcpy(mac.mac_addr_base, first, 6);
	mac.count = (uint8_t)count;

	if (write_tlv_tuple(&mac.header)) {
		printf("[web] mac set: write_tlv_tuple failed\n");
		return pa220_web_build_fail_json("eeprom_write_failed",
					       "EEPROM write rejected");
	}
	/* v31: read the tuple back (checksum-validated by the reader) and
	 * only then adopt it in RAM. */
	{
		static uint8_t rb[OCTEON_EEPROM_MAX_TUPLE_LENGTH];
		const octeon_eeprom_mac_addr_t *r = (const void *)rb;
		int addr;

		memset(rb, 0, sizeof(rb));
		addr = octeon_tlv_get_tuple_addr(CONFIG_SYS_DEF_EEPROM_ADDR,
				EEPROM_MAC_ADDR_TYPE,
				OCTEON_EEPROM_MAC_ADDR_MAJOR_VER, rb,
				sizeof(rb));
		if (addr < 0 || memcmp(r->mac_addr_base, first, 6) ||
		    r->count != (uint8_t)count) {
			printf("[web] mac set: readback mismatch (addr 0x%x)\n",
			       (unsigned)addr);
			return pa220_web_build_fail_json("eeprom_readback_failed",
				"EEPROM readback does not match; check "
				"'tlv_eeprom display' on the serial console");
		}
	}
	/* Refresh the in-RAM descriptor so the running system adopts it.
	 * Interfaces already initialised keep their address until reboot. */
	memcpy(gd->arch.mac_desc.mac_addr_base, first, 6);
	gd->arch.mac_desc.count = (uint8_t)count;
	printf("[web] mac set base=%02X:%02X:%02X:%02X:%02X:%02X count=%u "
	       "saved and verified\n",
	       first[0], first[1], first[2], first[3], first[4], first[5],
	       count);
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						  200, "text/plain", "ok", 2);
}

/* ================= K8 v27: web terminal =================
 * Contract (frozen main.js webTerminalManager):
 *   GET  /webterm/cmdlist -> {"cmdlist":[{"name":..,"usage":..},...]}
 *   POST /webterm/exec    -> field cmd, body = command output (text/plain)
 *   POST /webterm/upload  -> field file, body = file info (text/plain)
 */

/* v28c: dedicated buffer + escaped usage.  The shared 4 KiB JSON
 * buffer silently truncated the list (the board registers well over a
 * hundred commands) and unescaped usage strings could break the JSON;
 * either way main.js's response.json() threw and the web terminal
 * answered "unknown command!" to everything.  An entry that does not
 * fit is dropped whole, so the reply is always valid JSON. */
static char pa220_web_cmdlist_buf[16384];
static int pa220_web_build_webterm_cmdlist(void)
{
	cmd_tbl_t *cmd_start = ll_entry_start(cmd_tbl_t, cmd);
	const int cmd_items = ll_entry_count(cmd_tbl_t, cmd);
	const u32 cap = (u32)sizeof(pa220_web_cmdlist_buf);
	char *buf = pa220_web_cmdlist_buf;
	u32 n, mark;
	int i, listed = 0, dropped = 0;

	n = pa220_web_json_append(buf, cap, 0, "{\"cmdlist\":[");
	for (i = 0; i < cmd_items; i++) {
		mark = n;
		n = pa220_web_json_append(buf, cap, n, "%s{\"name\":",
					  listed ? "," : "");
		n = pa220_web_json_string(buf, cap, n, cmd_start[i].name ?
					  cmd_start[i].name : "");
		n = pa220_web_json_append(buf, cap, n, ",\"usage\":");
		n = pa220_web_json_string(buf, cap, n, cmd_start[i].usage ?
					  cmd_start[i].usage : "");
		n = pa220_web_json_append(buf, cap, n, "}");
		/* json_string stops 6 bytes short of cap when it runs
		 * out of room, so any clipped field leaves n within 16 of
		 * cap: drop the entry and keep room for the closing "]}". */
		if (n + 16 >= cap) {
			n = mark;
			dropped++;
			continue;
		}
		listed++;
	}
	n = pa220_web_json_append(buf, cap, n, "]}");
	if (dropped)
		pa220_web_logf(1, "[web] webterm cmdlist: %d of %d commands dropped "
		       "(buffer full)\n", dropped, cmd_items);
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						 200, "application/json",
						 buf, n);
}

#define PA220_WEB_WEBTERM_OUT_MAX 16666
static char pa220_web_webterm_out[PA220_WEB_WEBTERM_OUT_MAX];
static char pa220_web_webterm_last[256];

/* v31: set while a web-terminal command runs inside the web service.
 * The cooperative CLI hooks (cmd_call -> pa220_maintenance_command_begin)
 * used to stop the web service around every command -- including the one
 * the web terminal itself was running from inside a request handler.  The
 * connection was torn down mid-request, the reply never left, the page
 * sat at "running" forever and the stop/start messages vanished into the
 * capture buffer.  With this flag set the hooks only count depth. */
static u8 pa220_web_webterm_inline;

static int pa220_web_webterm_run_command(void *arg)
{
	int rc;

	pa220_web_webterm_inline = 1;
	rc = run_command((const char *)arg, 0);
	pa220_web_webterm_inline = 0;
	return rc;
}

/* Commands the web terminal refuses: they take over the network the web
 * service is using (ping/tftp/dhcp/...), stop or restart the service
 * itself (pa220), leave U-Boot (boot*, go, reset) or run scripts that may
 * do any of that (run), or wait for console input (mm/nm/editenv/loop). */
static const char *const pa220_web_webterm_blocked[] = {
	"ping", "ping6", "tftp", "tftpboot", "tftpput", "tftpsrv", "dhcp", "bootp",
	"rarpboot", "nfs", "sntp", "dns", "cdp", "pxe", "link_local",
	"pa220", "reset", "boot", "bootd", "bootm", "bootelf", "bootoctlinux",
	"bootoctelf", "bootoct", "bootvx", "go", "run", "loop", "mm", "nm",
	"editenv", "ubootenter",
};

/* Resolve a command word like U-Boot does (exact name, else a unique
 * prefix; ".b/.w/.l" suffixes ignored) and test it against the list. */
static int pa220_web_webterm_word_blocked(const char *word)
{
	cmd_tbl_t *tbl = ll_entry_start(cmd_tbl_t, cmd);
	const int items = ll_entry_count(cmd_tbl_t, cmd);
	char base[40];
	const char *name = base;
	u32 len = 0, i;
	int k, hits = 0;

	if (strchr(word, '$'))
		return 1; /* the command name comes from a variable */
	while (word[len] && word[len] != '.' && len < sizeof(base) - 1) {
		base[len] = word[len];
		len++;
	}
	base[len] = '\0';
	if (!len)
		return 0;
	for (k = 0; tbl && k < items; k++) {
		if (!tbl[k].name || strncmp(tbl[k].name, base, len))
			continue;
		if (strlen(tbl[k].name) == len) {
			name = tbl[k].name;
			hits = 1;
			break;
		}
		if (!hits++)
			name = tbl[k].name;
	}
	if (hits != 1)
		name = base;
	for (i = 0; i < sizeof(pa220_web_webterm_blocked) /
		    sizeof(pa220_web_webterm_blocked[0]); i++)
		if (!strcmp(name, pa220_web_webterm_blocked[i]))
			return 1;
	return 0;
}

/* Scan a hush command line and test every word in command position
 * (line start, after ; newline && ||, after if/then/else/elif/do/while/
 * until/!).  Quoted text is one word; arguments are never tested, so
 * "setenv bootcmd 'mmc read ...; bootoctlinux ...'" is allowed.
 * Returns 1 and copies the offending word into bad when blocked. */
static int pa220_web_webterm_check(const char *line, char *bad, u32 badsz)
{
	const char *p = line;
	int cmdpos = 1;

	while (*p) {
		char word[40];
		u32 n = 0;
		char q = 0;

		while (*p == ' ' || *p == '\t' || *p == '\r')
			p++;
		if (!*p)
			break;
		if (*p == ';' || *p == '\n') {
			cmdpos = 1;
			p++;
			continue;
		}
		if ((p[0] == '&' && p[1] == '&') || (p[0] == '|' && p[1] == '|')) {
			cmdpos = 1;
			p += 2;
			continue;
		}
		while (*p && (q || (*p != ' ' && *p != '\t' && *p != '\r' &&
				    *p != ';' && *p != '\n' &&
				    !(p[0] == '&' && p[1] == '&') &&
				    !(p[0] == '|' && p[1] == '|')))) {
			if (q) {
				if (*p == q)
					q = 0;
				else if (n < sizeof(word) - 1)
					word[n++] = *p;
			} else if (*p == '\'' || *p == '"') {
				q = *p;
			} else if (*p == '\\' && p[1]) {
				p++;
				if (n < sizeof(word) - 1)
					word[n++] = *p;
			} else if (n < sizeof(word) - 1) {
				word[n++] = *p;
			}
			p++;
		}
		word[n] = '\0';
		if (!cmdpos)
			continue;
		if (!strcmp(word, "if") || !strcmp(word, "then") ||
		    !strcmp(word, "else") || !strcmp(word, "elif") ||
		    !strcmp(word, "do") || !strcmp(word, "while") ||
		    !strcmp(word, "until") || !strcmp(word, "!"))
			continue; /* the next word is a command */
		cmdpos = 0;
		if (!strcmp(word, "fi") || !strcmp(word, "done") ||
		    !strcmp(word, "for"))
			continue;
		if (strchr(word, '=') && word[0] != '=' && !strchr(word, '$')) {
			cmdpos = 1; /* hush variable assignment */
			continue;
		}
		if (pa220_web_webterm_word_blocked(word)) {
			if (badsz)
				snprintf(bad, badsz, "%s", word);
			return 1;
		}
	}
	return 0;
}

static int pa220_web_build_webterm_exec(void)
{
	struct pa220_web_form_fields fields;
	size_t out_len = 0;
	int ret;

	pa220_web_parse_form_fields(pa220_web_result_capture,
				    pa220_web_upload_received, &fields);
	if (!fields.cmd[0]) {
		/* Empty/cancel tokens: no command to run.  The UI echoes the
		 * prompt itself, so return an empty body. */
		return pa220_web_build_buffered_response(
			&pa220_web_parser.request, 200, "text/plain", "", 0);
	}

	if (!strcmp(fields.cmd, "__CANCEL_REPEAT__")) {
		pa220_web_webterm_last[0] = '\0';
		return pa220_web_build_buffered_response(
			&pa220_web_parser.request, 200, "text/plain", "", 0);
	}

	if (!strcmp(fields.cmd, "__DO_REPEAT__")) {
		if (!pa220_web_webterm_last[0])
			return pa220_web_build_buffered_response(
				&pa220_web_parser.request, 200,
				"text/plain", "", 0);
		strcpy(fields.cmd, pa220_web_webterm_last);
	} else {
		strncpy(pa220_web_webterm_last, fields.cmd,
			sizeof(pa220_web_webterm_last) - 1);
		pa220_web_webterm_last[sizeof(pa220_web_webterm_last) - 1] = '\0';
	}

	{
		char bad[40];

		if (pa220_web_webterm_check(fields.cmd, bad, sizeof(bad))) {
			int n = snprintf(pa220_web_webterm_out,
				sizeof(pa220_web_webterm_out),
				"%s: not available in the web terminal (it would "
				"take over the network, leave U-Boot or wait for "
				"console input); use the serial console\n", bad);

			printf("[web] webterm exec: blocked '%s'\n", bad);
			pa220_web_webterm_last[0] = '\0';
			return pa220_web_build_buffered_response(
				&pa220_web_parser.request, 200, "text/plain",
				pa220_web_webterm_out, (u32)n);
		}
	}
	pa220_web_logf(1, "[web] webterm exec: %s\n", fields.cmd);
	ret = call_func_capture(pa220_web_webterm_run_command, fields.cmd,
				pa220_web_webterm_out,
				sizeof(pa220_web_webterm_out), &out_len);
	pa220_web_logf(1, "[web] webterm exec: rc=%d output=%u bytes\n", ret,
	       (unsigned)out_len);
	return pa220_web_build_buffered_response(&pa220_web_parser.request,
						  200, "text/plain",
						  pa220_web_webterm_out,
						  (u32)out_len);
}

static int pa220_web_build_webterm_upload(void)
{
	static char body[512];
	unsigned char md5_sum[16];
	u32 n = 0;
	u32 i;

	if (pa220_web_upload_result != 1 || !pa220_web_upload_bytes) {
		n = (u32)snprintf(body, sizeof(body),
				 "upload failed (no file received)\n");
		return pa220_web_build_buffered_response(
			&pa220_web_parser.request, 200, "text/plain",
			body, n);
	}

	md5((unsigned char *)pa220_web_upload_base,
	    (int)pa220_web_upload_bytes, md5_sum);

	n += (u32)snprintf(body + n, sizeof(body) - n,
			   "\n==================================\n");
	n += (u32)snprintf(body + n, sizeof(body) - n,
			   " [FILE] %s\n",
			   pa220_web_upload_name[0] ?
			   pa220_web_upload_name : "(unnamed)");
	n += (u32)snprintf(body + n, sizeof(body) - n,
			   " [SIZE] %u (0x%x bytes)\n",
			   (unsigned)pa220_web_upload_bytes,
			   (unsigned)pa220_web_upload_bytes);
	n += (u32)snprintf(body + n, sizeof(body) - n,
			   " [ADDR] 0x%lx\n",
			   (unsigned long)pa220_web_upload_base);
	n += (u32)snprintf(body + n, sizeof(body) - n, " [ MD5] ");
	for (i = 0; i < 16 && n + 4 < sizeof(body); i++)
		n += (u32)snprintf(body + n, sizeof(body) - n, "%02x",
				   md5_sum[i] & 0xFF);
	n += (u32)snprintf(body + n, sizeof(body) - n,
			   "\n==================================\n");
	return pa220_web_build_buffered_response(
		&pa220_web_parser.request, 200, "text/plain", body, n);
}

static int pa220_web_build_request_response(void)
{
	const struct pa220_fsdata_asset *asset;
	struct http_request *q = &pa220_web_parser.request;
	u16 uri_len = pa220_web_request_uri_len(q);

	/* K5: web-owned install resources.  Method surface is enforced
	 * here; anything else falls through to the dynamic handler. */
	if (uri_len == 7 && !memcmp(q->uri, "/result", 7)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_result_response())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K7.5(A): uBootKit flash backup export.  POST-only; the export
	 * window is resolved against the /sysinfo snapshot and streamed
	 * from flash after the drain.  Failures stay 400 pages because
	 * they are decided before any header byte is sent. */
	if (uri_len == 7 && !memcmp(q->uri, "/backup", 7)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_backup_response())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K7.5(C): armed-plan inspection for the U-Boot upgrade page. */
	if (uri_len == 11 && !memcmp(q->uri, "/uboot/plan", 11)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_logf(1, "[web] /uboot/plan rejected: method not GET\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_uboot_plan_response())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 12 && !memcmp(q->uri, "/uboot/apply", 12)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_uboot_apply())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K7.5: uBootKit reboot contract.  POST-only; the response is sent
	 * before the reset fires (see pa220_web_reboot_pending). */
	if (uri_len == 7 && !memcmp(q->uri, "/reboot", 7)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /reboot rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_reboot_response())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8: armed eMMC plan inspection for the firmware page. */
	if (uri_len == 9 && !memcmp(q->uri, "/mmc/plan", 9)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_logf(1, "[web] /mmc/plan rejected: method not GET\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_mmc_plan_response())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 10 && !memcmp(q->uri, "/mmc/apply", 10)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /mmc/apply rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_mmc_apply())
			return pa220_web_build_error_response();
		return 0;
	}
	/* R stage: full-image restore. */
	if ((uri_len == 13 && !memcmp(q->uri, "/restore/plan", 13)) ||
	    (uri_len > 17 && !memcmp(q->uri, "/restore/segment?", 17)) ||
	    (uri_len > 14 && !memcmp(q->uri, "/restore/zero?", 14))) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /restore rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (uri_len == 13 ? pa220_web_build_restore_plan() :
		    pa220_web_build_restore_segment(q->uri,
						    q->uri[9] == 'z'))
			return pa220_web_build_error_response();
		return 0;
	}
	/* P3: repartition plan / gated apply. */
	if ((uri_len == 12 && !memcmp(q->uri, "/repart/plan", 12)) ||
	    (uri_len == 13 && !memcmp(q->uri, "/repart/apply", 13))) {
		int plan = uri_len == 12;

		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /repart/%s rejected: method not POST\n",
			       plan ? "plan" : "apply");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (plan ? pa220_web_build_repart_plan() :
			   pa220_web_build_repart_apply())
			return pa220_web_build_error_response();
		return 0;
	}
	/* v34: installed systems + boot selection (boot.html). */
	if (uri_len == 12 && !memcmp(q->uri, "/api/systems", 12)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_systems_response())
			return pa220_web_build_error_response();
		return 0;
	}
	if ((uri_len == 10 && !memcmp(q->uri, "/boot/plan", 10)) ||
	    (uri_len == 11 && !memcmp(q->uri, "/boot/apply", 11))) {
		int plan = uri_len == 10;

		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /boot/%s rejected: method not POST\n",
			       plan ? "plan" : "apply");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (plan ? pa220_web_build_boot_plan() :
			   pa220_web_build_boot_apply())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8 v25: network settings consumed by the frozen networkManager. */
	if (uri_len == 13 && !memcmp(q->uri, "/network/info", 13)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_logf(1, "[web] /network/info rejected: method not GET\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_network_info())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 12 && !memcmp(q->uri, "/network/set", 12)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /network/set rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_network_set())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 14 && !memcmp(q->uri, "/network/reset", 14)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /network/reset rejected: "
			       "method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_network_reset())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8.5: uBootKit-style user environment editing. */
	if (uri_len == 9 && !memcmp(q->uri, "/env/list", 9)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_env_list())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 8 && !memcmp(q->uri, "/env/set", 8)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /env/set rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_env_op("set"))
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 10 && !memcmp(q->uri, "/env/unset", 10)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /env/unset rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_env_op("unset"))
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 17 && !memcmp(q->uri, "/env/reset/single", 17)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /env/reset/single rejected: "
			       "method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_env_op("reset/single"))
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 14 && !memcmp(q->uri, "/env/reset/all", 14)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /env/reset/all rejected: "
			       "method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_env_reset_all())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 12 && !memcmp(q->uri, "/env/restore", 12)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /env/restore rejected: "
			       "method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_env_restore())
			return pa220_web_build_error_response();
		return 0;
	}
	if (uri_len == 12 && !memcmp(q->uri, "/api/storage", 12)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_storage_response())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8 v27: web terminal command enumeration (uBootKit contract). */
	if (uri_len == 16 && !memcmp(q->uri, "/webterm/cmdlist", 16)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_logf(1, "[web] /webterm/cmdlist rejected: method not GET\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_webterm_cmdlist())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8 v27: web terminal command execution (sync, captured output). */
	if (uri_len == 13 && !memcmp(q->uri, "/webterm/exec", 13)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /webterm/exec rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_webterm_exec())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8 v27: web terminal file upload (informational file info). */
	if (uri_len == 15 && !memcmp(q->uri, "/webterm/upload", 15)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /webterm/upload rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_webterm_upload())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8 v27: MAC descriptor inspection (EEPROM TLV backend). */
	if (uri_len == 9 && !memcmp(q->uri, "/mac/info", 9)) {
		if (memcmp(q->method, "GET", 3) || q->method[3]) {
			pa220_web_logf(1, "[web] /mac/info rejected: method not GET\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_mac_info())
			return pa220_web_build_error_response();
		return 0;
	}
	/* K8 v27: MAC descriptor write (EEPROM TLV backend). */
	if (uri_len == 8 && !memcmp(q->uri, "/mac/set", 8)) {
		if (memcmp(q->method, "POST", 4) || q->method[4]) {
			pa220_web_logf(1, "[web] /mac/set rejected: method not POST\n");
			pa220_web_log_request(q, 405);
			return pa220_web_build_method_error(q, 405);
		}
		if (pa220_web_build_mac_set())
			return pa220_web_build_error_response();
		return 0;
	}

	if (http_handler_get_device_info(&pa220_web_info))
		memset(&pa220_web_info, 0, sizeof(pa220_web_info));
	/* K4: overlay the RAM-upload drain outcome for the /upload route. */
	pa220_web_info.upload_result = pa220_web_upload_result;
	pa220_web_info.upload_image = pa220_web_upload_image;
	pa220_web_info.upload_fail_type = pa220_web_upload_fail_type;
	pa220_web_info.upload_bytes = pa220_web_upload_bytes;
	memcpy(pa220_web_info.upload_name, pa220_web_upload_name,
	       sizeof(pa220_web_info.upload_name));


	/* K7.5(B): /sysinfo with the extended storage/partition blocks.
	 * GET/HEAD only; other methods fall through to the dispatcher so
	 * the 405 surface stays in one place. */
	if (uri_len == 8 && !memcmp(q->uri, "/sysinfo", 8) &&
	    pa220_web_method_get_or_head(q)) {
		int head_only = !memcmp(q->method, "HEAD", 4) &&
				q->method[4] == '\0';
		u16 sysinfo_len = 0;

		if (http_handler_build_sysinfo_json(&pa220_web_info,
						    pa220_web_sysinfo_body,
						    sizeof(pa220_web_sysinfo_body),
						    &sysinfo_len))
			return pa220_web_build_error_response();
		pa220_web_response_len = 0;
		pa220_web_response_off = 0;
		pa220_web_body_data = NULL;
		pa220_web_body_len = 0;
		pa220_web_body_off = 0;
		if (http_handler_build_header(q, 200, "application/json",
					      NULL, sysinfo_len, head_only,
					      pa220_web_response,
					      sizeof(pa220_web_response),
					      &pa220_web_response_len))
			return pa220_web_build_error_response();
		if (!head_only) {
			pa220_web_body_data = pa220_web_sysinfo_body;
			pa220_web_body_len = sysinfo_len;
		}
		pa220_web_log_request(q, 200);
		pa220_web_response_ready = 1;
		pa220_web_conn_served = 1;
		/* v21: the capture phase of this request is over. */
		pa220_web_upload_active = 0;
		/* v21: the request is over -- the "between exchanges" condition
		 * (served && !request_started) must be reachable on a
		 * keep-alive connection, or the poll socket can never be
		 * adopted away from and a click waits for the browser to
		 * discard it (the v19/v20 pending floods). */
		pa220_web_request_started = 0;
		return 0;
	}

	/* K2: fsdata assets take precedence for GET/HEAD.  Other methods
	 * fall through to the dynamic handler, which owns 400/405 semantics
	 * (asset serving must never widen the method surface). */
	if (pa220_web_method_get_or_head(q)) {
		asset = pa220_fsdata_find(q->uri, uri_len);
		/* v28c: upstream serves the overview page under both "/"
		 * and "/index.html" (main.js maps both to sysinfo). */
		if (!asset && uri_len == 11 &&
		    !memcmp(q->uri, "/index.html", 11))
			asset = pa220_fsdata_find("/", 1);
		if (asset)
			return pa220_web_build_asset_response(q, asset, 200);
	}

	if (http_handler_build(q, &pa220_web_info,
			       pa220_web_response, sizeof(pa220_web_response),
			       &pa220_web_response_len))
		return pa220_web_build_error_response();

	/* Unknown URI: replace the handler text fallback with the generated
	 * 404 page when available.  The status line is fixed-format
	 * ("HTTP/1.x NNN"), so the code is read back positionally. */
	if (pa220_web_response_len >= 13 &&
	    !memcmp(pa220_web_response, "HTTP/1.", 7) &&
	    !memcmp(pa220_web_response + 9, "404", 3) &&
	    pa220_web_method_get_or_head(q)) {
		asset = pa220_fsdata_find("/404.html", 9);
		if (asset)
			return pa220_web_build_asset_response(q, asset, 404);
	}

	pa220_web_response_off = 0;
	pa220_web_body_data = NULL;
	pa220_web_body_len = 0;
	pa220_web_body_off = 0;
	if (pa220_web_response_len >= 13 &&
	    !memcmp(pa220_web_response, "HTTP/1.", 7) &&
	    pa220_web_response[9] >= '0' && pa220_web_response[9] <= '9')
		pa220_web_log_request(q, (pa220_web_response[9] - '0') * 100 +
				      (pa220_web_response[10] - '0') * 10 +
				      (pa220_web_response[11] - '0'));
	pa220_web_response_ready = 1;
	pa220_web_conn_served = 1;
	/* v21: the capture phase of this request is over. */
	pa220_web_upload_active = 0;
	/* v21: the request is over -- the "between exchanges" condition
	 * (served && !request_started) must be reachable on a
	 * keep-alive connection, or the poll socket can never be
	 * adopted away from and a click waits for the browser to
	 * discard it (the v19/v20 pending floods). */
	pa220_web_request_started = 0;
	return 0;
}

/*
 * Drain TCP RX before examining CLOSE-WAIT.  tcp_core_input() has already
 * copied payload from a FIN-bearing segment into rx_data before changing the
 * state, so this also preserves the final request bytes.
 */
static void pa220_web_service_http_rx(u32 now)
{
	int count;
	enum http_req_status status;

	if (pa220_web_response_ready ||
	    (pa220_web_connection.state != TCP_CORE_ESTABLISHED &&
	     pa220_web_connection.state != TCP_CORE_CLOSE_WAIT))
		return;

	for (;;) {
		count = tcp_core_read(&pa220_web_connection, pa220_web_rx,
				      sizeof(pa220_web_rx));
		if (count <= 0)
			break;

		if (!pa220_web_request_started) {
			pa220_web_request_started = 1;
			pa220_web_request_deadline =
				now + PA220_WEB_REQUEST_TIMEOUT_MS;
		}

		/* K4: an announced body is drained before any response is
		 * built; the sink (upload RAM buffer or plain counter) is
		 * selected once at head completion. */
		if (pa220_web_drain_active) {
			pa220_web_drain_chunk(pa220_web_rx, (u16)count, now);
			if (pa220_web_response_ready)
				return;
			continue;
		}

		status = http_request_parser_feed(&pa220_web_parser,
						  pa220_web_rx, (u16)count);
		if (status == HTTP_REQ_COMPLETE) {
			u32 cl = pa220_web_parser.request.content_length;
			u16 buffered;

			if (pa220_web_parser.error ==
			    HTTP_REQ_ERR_BODY_NOT_SUPPORTED) {
				(void)pa220_web_build_413_response();
				return;
			}
			buffered = (u16)(pa220_web_parser.rx_len -
					 pa220_web_parser.request.header_end);
			if (cl) {
				if (pa220_web_upload_begin(
					    &pa220_web_parser.request)) {
					(void)pa220_web_build_413_response();
					return;
				}
				pa220_web_drain_active = 1;
				pa220_web_drain_remaining = cl;
				pa220_web_upload_received = 0;
				if (buffered) {
					pa220_web_drain_chunk(
						pa220_web_parser.rx +
							pa220_web_parser.request.header_end,
						buffered, now);
					if (pa220_web_response_ready)
						return;
				}
				if (pa220_web_drain_remaining)
					return;
			}
			(void)pa220_web_build_request_response();
			return;
		}
		if (status == HTTP_REQ_ERROR) {
			if (pa220_web_parser.error ==
			    HTTP_REQ_ERR_BODY_NOT_SUPPORTED)
				(void)pa220_web_build_413_response();
			else
				(void)pa220_web_build_error_response();
			return;
		}
	}

	/* FIN before the terminating CRLFCRLF: answer deterministically with
	 * 400.  K4: a truncated announced body finishes the drain honestly --
	 * the upload result reports the truncation as a validation failure. */
	if (pa220_web_connection.state == TCP_CORE_CLOSE_WAIT &&
	    !pa220_web_response_ready &&
	    pa220_web_request_started) {
		if (pa220_web_drain_active) {
			pa220_web_drain_active = 0;
			if (pa220_web_upload_active == 1) {
				pa220_web_upload_finish();
				(void)pa220_web_build_request_response();
				return;
			}
			if (pa220_web_upload_active == 2) {
				(void)pa220_web_build_request_response();
				return;
			}
		}
		(void)pa220_web_build_error_response();
	}
}

static int pa220_web_time_reached(u32 now, u32 deadline)
{
	return (s32)(now - deadline) >= 0;
}

/* Retired TIME_WAIT tuples retain the original IP, ports, sequence numbers
 * and L2 peer.  Full capacity leaves the active slot in TIME_WAIT rather than
 * evicting an unexpired tuple.  Calls are serialized in the foreground. */
static void pa220_web_timewait_expire(u32 now)
{
	unsigned int i;

	for (i = 0; i < PA220_WEB_TIMEWAIT_SLOTS; i++)
		if (pa220_web_timewait[i].valid &&
		    pa220_web_time_reached(now, pa220_web_timewait[i].deadline))
			memset(&pa220_web_timewait[i], 0,
			       sizeof(pa220_web_timewait[i]));
}

static void pa220_web_timewait_retire(u32 now)
{
	struct pa220_web_timewait *w;
	unsigned int i;

	pa220_web_timewait_expire(now);
	if (pa220_web_connection.state != TCP_CORE_TIME_WAIT ||
	    !pa220_web_peer.valid)
		return;
	for (i = 0; i < PA220_WEB_TIMEWAIT_SLOTS; i++) {
		w = &pa220_web_timewait[i];
		if (w->valid)
			continue;
		w->peer = pa220_web_peer;
		memcpy(w->local_ip, pa220_web_connection.local_ip, 4);
		w->local_port = pa220_web_connection.local_port;
		w->remote_port = pa220_web_connection.remote_port;
		w->snd_nxt = pa220_web_connection.snd_nxt;
		w->rcv_nxt = pa220_web_connection.rcv_nxt;
		w->deadline = pa220_web_connection.time_wait_deadline;
		w->valid = 1;
		pa220_web_reset_listener();
		return;
	}
}

static void pa220_web_service_request_timeout(u32 now)
{
	if (!pa220_web_response_ready && pa220_web_request_started &&
	    pa220_web_request_deadline &&
	    pa220_web_time_reached(now, pa220_web_request_deadline))
		(void)pa220_web_build_error_response();
}

/* v32: bytes the response still has to hand to the TCP core. */
static int pa220_web_tx_has_data(void)
{
	if (pa220_web_response_ready &&
	    pa220_web_response_off < pa220_web_response_len)
		return 1;
	if (pa220_web_body_data && pa220_web_body_off < pa220_web_body_len)
		return 1;
	return pa220_web_backup_streaming &&
	       pa220_web_backup_done < pa220_web_backup_total;
}

/*
 * Hand response bytes to the TCP core.  The response offset advances only by
 * the positive byte count actually accepted.
 *
 * v32 sliding window: v31 device capture (64 MiB backup, 914 KiB/s) showed
 * the old "return while anything is pending" gate turned the 8-slot ring
 * into stop-and-wait bursts -- 8 segments, then idle until the last one was
 * ACKed.  A 32 KiB chunk ends in an odd 7-segment burst, so every chunk also
 * waited for the Windows delayed ACK (ack RTT 0.1 ms -> 3.4 ms).  New data
 * now goes out as soon as a ring slot frees.  Once everything is written the
 * gate still holds until the last byte is ACKed, so the completion and FIN
 * logic below keep their "all ACKed" precondition.
 */
static void pa220_web_service_tx(u32 now)
{
	u16 remaining, limit;
	int accepted;

	if (pa220_web_connection.pending &&
	    (pa220_web_connection.inflight_count >= TCP_CORE_INFLIGHT_MAX ||
	     !pa220_web_tx_has_data()))
		return;
	if (pa220_web_connection.state != TCP_CORE_ESTABLISHED &&
	    pa220_web_connection.state != TCP_CORE_CLOSE_WAIT)
		return;
	if (pa220_web_write_retry_deadline &&
	    !pa220_web_time_reached(now, pa220_web_write_retry_deadline))
		return;

	/* v21: a fully written response is no longer "busy" even before
	 * its ACKs arrive -- the bytes are in the core ring and the FIN
	 * path below still runs on the following ticks.  busy (used by
	 * the adoption invariant) must reflect "nothing more to write",
	 * or a served keep-alive socket stays busy forever and a foreign
	 * SYN can never adopt it between exchanges.  A backup export is
	 * not complete while more flash chunks are still being refilled
	 * into the body buffer. */
	if (pa220_web_response_ready &&
	    pa220_web_response_off >= pa220_web_response_len &&
	    (!pa220_web_body_data ||
	     pa220_web_body_off >= pa220_web_body_len) &&
	    !(pa220_web_backup_streaming &&
	      pa220_web_backup_done < pa220_web_backup_total)) {
		if (pa220_web_backup_streaming) {
			/* v32: reached only once every byte is ACKed. */
			u32 ms = (u32)get_timer(0) - pa220_web_backup_t0;
			u64 kib = pa220_web_backup_total / 1024ULL;

			printf("[web] backup sent: %llu bytes in %u ms "
			       "(%u KiB/s; storage read %u ms)\n",
			       (unsigned long long)pa220_web_backup_total, ms,
			       ms ? (u32)(kib * 1000ULL / ms) : 0U,
			       pa220_web_backup_read_ms);
			pa220_web_backup_streaming = 0;
		}
		pa220_web_response_ready = 0;
	}

	if (pa220_web_response_ready &&
	    pa220_web_response_off < pa220_web_response_len) {
		u32 inflight, budget;

		remaining = pa220_web_response_len - pa220_web_response_off;
		limit = pa220_web_connection.peer_mss;
		if (!limit || limit > TCP_CORE_MAX_MSS)
			limit = TCP_CORE_MAX_MSS;
		if (limit > TCP_CORE_TX_CAPACITY)
			limit = TCP_CORE_TX_CAPACITY;
		/* K8 transport burst: keep the window in flight; the core
		 * splits by MSS and 0 budget means nothing to send now. */
		inflight = tcp_core_inflight_bytes(&pa220_web_connection);
		budget = pa220_web_connection.peer_window > inflight ?
			 pa220_web_connection.peer_window - inflight : 0;
		budget *= (u32)TCP_CORE_INFLIGHT_MAX;
		if (budget > (u32)(TCP_CORE_INFLIGHT_MAX * limit))
			budget = (u32)(TCP_CORE_INFLIGHT_MAX * limit);
		if (!budget)
			return; /* Zero window: preserve the exact response offset. */
		if (remaining > budget)
			remaining = (u16)budget;

		accepted = tcp_core_write(&pa220_web_connection,
					  pa220_web_response +
					  pa220_web_response_off,
					  remaining, now, tcp_ipv4_tx_emit,
					  &pa220_web_peer);
		if (accepted > 0) {
			if (accepted > remaining) {
				/* Defensive invariant: never trust an impossible result. */
				pa220_web_response_ready = 0;
				return;
			}
			pa220_web_response_off += (u16)accepted;
			pa220_web_write_retry_deadline = 0;
			pa220_web_progress_ms = now;
		} else if (accepted < 0) {
			pa220_web_write_retry_deadline =
				now + PA220_WEB_WRITE_RETRY_MS;
		}
		return;
	}

	/* K7.5(A) backup refill: the previous flash window chunk drained,
	 * so pull the next slice.  Buffer reuse is safe because
	 * tcp_core_write() copies every accepted segment into the ring.  A
	 * read error truncates the stream and lets the normal close path
	 * FIN the connection (the browser sees a short download). */
	if (pa220_web_backup_streaming &&
	    pa220_web_body_off >= pa220_web_body_len &&
	    pa220_web_backup_done < pa220_web_backup_total) {
		u32 chunk = (u32)(pa220_web_backup_total -
				  pa220_web_backup_done);
		u32 t_read = (u32)get_timer(0);
		int fill_rc;

		if (chunk > PA220_WEB_BACKUP_CHUNK)
			chunk = PA220_WEB_BACKUP_CHUNK;
		fill_rc = pa220_web_backup_fill(pa220_web_backup_buf, chunk);
		pa220_web_backup_read_ms += (u32)get_timer(0) - t_read;
		if (fill_rc) {
			pa220_web_backup_streaming = 0;
			pa220_web_body_len = (u32)pa220_web_body_off;
			http_handler_syslog_event("backup read error", 17);
		} else {
			pa220_web_body_data = pa220_web_backup_buf;
			pa220_web_body_off = 0;
			pa220_web_body_len = chunk;
			pa220_web_backup_done += chunk;
		}
	}

	/* K2 body phase: stream the fsdata asset with the same one-segment-
	 * per-ACK rhythm as the header.  Offsets stay u32; the chunk is
	 * capped by MSS and the peer window exactly like the header. */
	if (pa220_web_body_data && pa220_web_body_off < pa220_web_body_len) {
		u32 body_remaining = pa220_web_body_len - pa220_web_body_off;
		u32 inflight, budget;
		u16 body_chunk;

		limit = pa220_web_connection.peer_mss;
		if (!limit || limit > TCP_CORE_MAX_MSS)
			limit = TCP_CORE_MAX_MSS;
		if (limit > TCP_CORE_TX_CAPACITY)
			limit = TCP_CORE_TX_CAPACITY;
		/* K8 transport burst: same budget rule as the header phase.
		 * write() copies each accepted segment into the core ring,
		 * so the bounce buffer is free at acceptance time. */
		inflight = tcp_core_inflight_bytes(&pa220_web_connection);
		budget = pa220_web_connection.peer_window > inflight ?
			 pa220_web_connection.peer_window - inflight : 0;
		budget *= (u32)TCP_CORE_INFLIGHT_MAX;
		if (budget > (u32)(TCP_CORE_INFLIGHT_MAX * limit))
			budget = (u32)(TCP_CORE_INFLIGHT_MAX * limit);
		if (!budget)
			return; /* Zero window: preserve the exact body offset. */
		body_chunk = body_remaining > budget ?
			     (u16)budget : (u16)body_remaining;

		accepted = tcp_core_write(&pa220_web_connection,
						  pa220_web_body_data +
						  pa220_web_body_off,
						  body_chunk, now, tcp_ipv4_tx_emit,
						  &pa220_web_peer);
		if (accepted > 0) {
			if ((u32)accepted > body_remaining) {
				pa220_web_response_ready = 0;
				return;
			}
			pa220_web_body_off += (u32)accepted;
			pa220_web_write_retry_deadline = 0;
			pa220_web_progress_ms = now;
		} else if (accepted < 0) {
			pa220_web_write_retry_deadline =
				now + PA220_WEB_WRITE_RETRY_MS;
		}
		return;
	}

	/* All response bytes have been ACKed: only now may we send FIN. */
	if (pa220_web_close_retry_deadline &&
	    !pa220_web_time_reached(now, pa220_web_close_retry_deadline))
		return;
	if (!pa220_web_connection.pending) {
		if (!tcp_core_close(&pa220_web_connection, now,
				    tcp_ipv4_tx_emit, &pa220_web_peer)) {
			pa220_web_response_closing = 1;
			pa220_web_close_retry_deadline = 0;
			/* K7.5: every response byte was ACKed and the FIN
			 * just went out, so the browser already has the
			 * reboot JSON and the page; reset now.  K8
			 * initramfs: an armed RAM boot takes precedence
			 * over the reset. */
			if (pa220_web_boot_pending) {
				pa220_web_fire_boot();
			} else if (pa220_web_reboot_pending) {
				pa220_web_reboot_pending = 0;
				pa220_web_reboot_deadline = 0;
				puts("[web] response drained, resetting\n");
				(void)do_reset(NULL, 0, 0, NULL);
			}
		} else {
			pa220_web_close_retry_deadline =
				now + PA220_WEB_CLOSE_RETRY_MS;
		}
	}
}

static void pa220_web_service(u32 now)
{
	u8 was_ready = pa220_web_response_ready;
	/* K8 initramfs: a stalled drain must not swallow the armed RAM
	 * boot.  The 200 JSON is on the wire long before this fires, so
	 * forcing keeps the browser contract and the serial line explains
	 * why. */
	if (pa220_web_boot_pending) {
		if (!pa220_web_boot_deadline)
			pa220_web_boot_deadline =
				now + PA220_WEB_REBOOT_FORCE_MS;
		if (pa220_web_time_reached(now, pa220_web_boot_deadline)) {
			printf("[web] boot forced after drain stall: "
			       "inflight=%u win=%u state=%d\n",
			       tcp_core_inflight_bytes(&pa220_web_connection),
			       pa220_web_connection.peer_window,
			       (int)pa220_web_connection.state);
			pa220_web_fire_boot();
			return;
		}
	}
	/* K8: a stalled drain must not swallow the user-visible reboot.
	 * The 200 JSON is on the wire long before this fires, so forcing
	 * keeps the browser contract and the serial line explains why. */
	if (pa220_web_reboot_pending) {
		if (!pa220_web_reboot_deadline)
			pa220_web_reboot_deadline =
				now + PA220_WEB_REBOOT_FORCE_MS;
		if (pa220_web_time_reached(now,
					   pa220_web_reboot_deadline)) {
			printf("[web] reboot forced after drain stall: "
			       "inflight=%u win=%u state=%d\n",
			       tcp_core_inflight_bytes(&pa220_web_connection),
			       pa220_web_connection.peer_window,
			       (int)pa220_web_connection.state);
			pa220_web_reboot_pending = 0;
			pa220_web_reboot_deadline = 0;
			(void)do_reset(NULL, 0, 0, NULL);
			return;
		}
	}
	/* K8 listener guard: a slot that is neither listening nor moving
	 * bytes (silent peer, stalled FIN/drain loop) would otherwise
	 * swallow every new connection forever -- device evidence:
	 * after a large upload the polls timed out with zero responses. */
	if (pa220_web_connection.state != TCP_CORE_LISTEN &&
	    pa220_web_progress_ms) {
		u32 guard_ms = PA220_WEB_LISTEN_GUARD_MS;

		/* The 4s deadline guards a stalled DRAIN (we owe bytes
		 * nobody takes).  Everything else -- idle keep-alive AND
		 * a long RX upload -- gets the idle window. */
		if (!pa220_web_response_ready && !pa220_web_response_closing)
			guard_ms = PA220_WEB_IDLE_GUARD_MS;
		/* v34c: a drain stalled by the PEER's zero window (slow PC
		 * disk; device T0 RST an 8 GB backup at 1432 MiB) stays
		 * alive: tcp.c probes once per second and every reply is
		 * peer traffic, which refreshes pa220_web_progress_ms in
		 * the RX path below. */
		if (pa220_web_time_reached(now, pa220_web_progress_ms +
					   guard_ms)) {
			if (pa220_web_boot_pending) {
				/* A silent peer must not eat an armed
				 * RAM boot: force it here, before the
				 * recovery would clear the flag. */
				pa220_web_fire_boot();
				return;
			}
			if (pa220_web_reboot_pending) {
				/* A silent peer must not eat an armed
				 * reboot: force it here, before the
				 * recovery would clear the flag. */
				pa220_web_reboot_pending = 0;
				pa220_web_reboot_deadline = 0;
				printf("[web] listener guard: armed reboot "
				       "with silent peer -- forcing reset\n");
				(void)do_reset(NULL, 0, 0, NULL);
				return;
			}
			if (pa220_web_peer.valid &&
			    tcp_core_send_rst(&pa220_web_connection,
					      tcp_ipv4_tx_emit,
					      &pa220_web_peer) == 0)
				pa220_web_logf(1, "[web] listener guard: RST sent after "
				       "%ums idle, state=%d -- recovering\n",
				       guard_ms,
				       (int)pa220_web_connection.state);
			else
				pa220_web_logf(1, "[web] listener guard: no progress "
				       "%ums state=%d closing=%u ready=%u "
				       "-- recovering\n", guard_ms,
				       (int)pa220_web_connection.state,
				       (unsigned)pa220_web_response_closing,
				       (unsigned)pa220_web_response_ready);
			pa220_web_reset_listener();
			return;
		}
	}
	if (pa220_web_connection.state == TCP_CORE_LISTEN) {
		if (pa220_web_peer.valid)
			tcp_ipv4_tx_clear(&pa220_web_peer);
		pa220_web_http_reset();
		return;
	}

	was_ready = pa220_web_response_ready;
	pa220_web_service_http_rx(now);
	pa220_web_service_request_timeout(now);

	/* K8 v25: a long handler (the 48 MiB region verify ran ~8 s on
	 * the v24 device) eats the guard window while the loop is blocked
	 * inside the request handler.  The guard then fired on the first
	 * tick after completion and RST'd the slot before the freshly
	 * built response drained once -- the browser saw status 0 and the
	 * done=1 tail response was lost.  A response that has just been
	 * built restarts the guard window here; a drain that is *really*
	 * stuck still trips it 4 s later. */
	if (pa220_web_response_ready && !was_ready)
		pa220_web_progress_ms = now;

	if (pa220_web_response_ready) {
		pa220_web_service_tx(now);
		return;
	}

	/*
	 * A peer may close without sending any request bytes.  Do not leave a
	 * half-open application session behind; reply with a bounded 400.
	 */
	if (pa220_web_connection.state == TCP_CORE_CLOSE_WAIT)
		(void)pa220_web_build_error_response();

	(void)pa220_web_close_retry_deadline;
	(void)pa220_web_response_closing;
}

/* K8 v16: never silently drop a browser connection.  v15 dropped
 * cross-port segments and Chrome retransmitted them forever -- pages
 * lost style.css/main.js ("plain text" rendering) and uploads died.
 * Every stray segment now draws RST|ACK so the browser retires that
 * pooled connection immediately and re-issues the request on a fresh
 * one, which the adopted slot then serves. */
static struct tcp_core_connection pa220_web_rst_scratch;

/* RST|ACK to an arbitrary peer connection identified by the incoming
 * segment (we do not track its state machine). */
static void pa220_web_rst_segment(const struct tcp_segment_view *view,
				  const u8 src[4], const u8 dst[4],
				  const uchar src_mac[6])
{
	struct tcp_ipv4_tx_peer p;

	memset(&pa220_web_rst_scratch, 0, sizeof(pa220_web_rst_scratch));
	memcpy(pa220_web_rst_scratch.local_ip, dst, 4);
	memcpy(pa220_web_rst_scratch.remote_ip, src, 4);
	pa220_web_rst_scratch.local_port = view->dest_port;
	pa220_web_rst_scratch.remote_port = view->source_port;
	pa220_web_rst_scratch.state = TCP_CORE_ESTABLISHED;
	pa220_web_rst_scratch.snd_nxt = view->acknowledgment;
	pa220_web_rst_scratch.rcv_nxt = view->sequence +
		(u32)view->payload_len +
		((view->flags & (TCP_FLAG_SYN | TCP_FLAG_FIN)) ? 1U : 0U);
	memset(&p, 0, sizeof(p));
	p.valid = 1;
	memcpy(p.ip, src, 4);
	memcpy(p.mac, src_mac, 6);
	(void)tcp_core_send_rst(&pa220_web_rst_scratch, tcp_ipv4_tx_emit, &p);
}

/* RST the connection the slot currently holds, just before it is
 * superseded, so a still-live peer retires it at once. */
static void pa220_web_rst_slot(const struct tcp_core_connection *c,
			       const struct tcp_ipv4_tx_peer *p)
{
	struct tcp_ipv4_tx_peer q;

	if (!p || !p->valid || !c->remote_port ||
	    c->state == TCP_CORE_LISTEN)
		return;
	memcpy(&pa220_web_rst_scratch, c, sizeof(pa220_web_rst_scratch));
	memcpy(&q, p, sizeof(q));
	(void)tcp_core_send_rst(&pa220_web_rst_scratch, tcp_ipv4_tx_emit, &q);
}

static void pa220_web_tcp_rx(const uchar *segment, unsigned len,
			     IPaddr_t src_ip, IPaddr_t dst_ip,
			     const uchar src_mac[6])
{
	struct tcp_segment_view view;
	struct pa220_web_timewait *w;
	unsigned int i;
	u8 src[4], dst[4];
	u32 now = (u32)get_timer(0);

	if (!segment || len < TCP_CORE_HEADER_MIN || len > 0xffffU ||
	    !src_mac)
		return;

	memcpy(src, &src_ip, sizeof(src));
	memcpy(dst, &dst_ip, sizeof(dst));
	if (tcp_segment_parse(segment, (u16)len, &view) ||
	    !tcp_checksum_ipv4_valid(src, dst, segment, (u16)len))
		return;

	/* Old four-tuples are checked first, even with another live peer. */
	pa220_web_timewait_expire(now);
	for (i = 0; i < PA220_WEB_TIMEWAIT_SLOTS; i++) {
		w = &pa220_web_timewait[i];
		if (!w->valid || view.source_port != w->remote_port ||
		    view.dest_port != w->local_port ||
		    memcmp(src, w->peer.ip, 4) || memcmp(dst, w->local_ip, 4))
			continue;
		if (!tcp_ipv4_tx_peer_matches(&w->peer, src, src_mac))
			return;
		tcp_core_init(&pa220_web_timewait_scratch);
		pa220_web_timewait_scratch.state = TCP_CORE_TIME_WAIT;
		memcpy(pa220_web_timewait_scratch.local_ip, w->local_ip, 4);
		memcpy(pa220_web_timewait_scratch.remote_ip, w->peer.ip, 4);
		pa220_web_timewait_scratch.local_port = w->local_port;
		pa220_web_timewait_scratch.remote_port = w->remote_port;
		pa220_web_timewait_scratch.snd_nxt = w->snd_nxt;
		pa220_web_timewait_scratch.rcv_nxt = w->rcv_nxt;
		pa220_web_timewait_scratch.time_wait_deadline = w->deadline;
		(void)tcp_core_input(&pa220_web_timewait_scratch, src, dst,
				     segment, (u16)len, now, tcp_ipv4_tx_emit,
				     &w->peer);
		w->deadline = pa220_web_timewait_scratch.time_wait_deadline;
		return;
	}

	if (pa220_web_connection.state == TCP_CORE_LISTEN) {
		/* Learn L2 only from a valid, payload-free SYN addressed to us. */
		if (view.dest_port != PA220_WEB_TCP_PORT ||
		    !view.source_port || view.flags != TCP_FLAG_SYN ||
		    view.payload_len ||
		    memcmp(dst, pa220_web_connection.local_ip, sizeof(dst)) ||
		    tcp_ipv4_tx_learn_peer(&pa220_web_peer, src, src_mac))
			return;
	} else {
		int busy, adoptable, terminal;

		if (!pa220_web_peer.valid ||
		    memcmp(src, pa220_web_peer.ip, sizeof(src)))
			return;
		if (!tcp_ipv4_tx_peer_matches(&pa220_web_peer, src, src_mac)) {
			pa220_web_reset_listener();
			return;
		}
		/* Segments for another local port are not ours. */
		if (view.dest_port != PA220_WEB_TCP_PORT)
			return;
		busy = pa220_web_upload_active == 2 ||
		       pa220_web_response_ready || pa220_web_response_closing;
		terminal =
		    (pa220_web_connection.state == TCP_CORE_FIN_WAIT_1 ||
		     pa220_web_connection.state == TCP_CORE_FIN_WAIT_2 ||
		     pa220_web_connection.state == TCP_CORE_CLOSE_WAIT ||
		     pa220_web_connection.state == TCP_CORE_CLOSING ||
		     pa220_web_connection.state == TCP_CORE_LAST_ACK ||
		     pa220_web_connection.state == TCP_CORE_TIME_WAIT);
		adoptable =
		    /* Terminal/zombie connection: adopt even while the
		     * closing flags are set -- only the upload (always
		     * ESTABLISHED) must stay protected. */
		    (terminal && pa220_web_upload_active != 2) ||
		    (!busy &&
		     ((pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
		       pa220_web_conn_served &&
		       !pa220_web_request_started) ||
		      /* Empty-established zombie: handshake done, zero
			* bytes since, no request in progress.  Cannot
			* phase-lock: poll traffic completing sets
			* conn_served, and a true zombie receives nothing,
			* so the age always grows past the gate. */
		      (pa220_web_connection.state == TCP_CORE_ESTABLISHED &&
		       !pa220_web_conn_served &&
		       !pa220_web_request_started &&
		       (u32)(now - pa220_web_progress_ms) >=
			   PA220_WEB_EMPTY_ZOMBIE_MS)));
		/* K8 v15..v19: the source PORT identifies the browser
		 * connection -- the peer IP is shared by all of them (Chrome
		 * keeps several keep-alive connections in parallel).  A
		 * foreign SYN adopts the slot exactly when nothing live can
		 * be preempted (the v19 invariant above); otherwise it is
		 * left alone for the browser to retry -- RSTing it would
		 * preempt a handshake or an exchange mid-flight (the v16
		 * storm).  Stray non-SYN data still draws RST so no
		 * connection ever sits in a v15-style silent black hole. */
		if (view.source_port != pa220_web_connection.remote_port) {
			if (view.flags == TCP_FLAG_SYN && !view.payload_len &&
			    adoptable) {
				pa220_web_logf(2, "[web] new SYN port %u supersedes slot "
				       "(port %u state %d served %u) -- "
				       "adopting, RST to old port\n",
				       (unsigned)view.source_port,
				       (unsigned)
				       pa220_web_connection.remote_port,
				       (int)pa220_web_connection.state,
				       (unsigned)pa220_web_conn_served);
				pa220_web_rst_slot(&pa220_web_connection,
						   &pa220_web_peer);
				pa220_web_reset_listener();
				if (tcp_ipv4_tx_learn_peer(&pa220_web_peer,
							   src, src_mac))
					return;
				/* fall through: the SYN is accepted below */
			} else if (view.flags == TCP_FLAG_SYN &&
				   !view.payload_len && !busy) {
				/* Mid-handshake or a fresh slot that has not
				 * served anything yet: leave the SYN alone --
				 * the browser retransmits it and it adopts as
				 * soon as the slot is between exchanges. */
				pa220_web_logf(2, "[web] new SYN port %u -- pending "
				       "(slot state %d served %u req %u ready %u "
				       "rxpend %d)\n",
				       (unsigned)view.source_port,
				       (int)pa220_web_connection.state,
				       (unsigned)pa220_web_conn_served,
				       (unsigned)pa220_web_request_started,
				       (unsigned)pa220_web_response_ready,
				       tcp_core_rx_pending(&pa220_web_connection));
				return;
			} else {
				pa220_web_logf(2, "[web] stray segment port %u state %d "
				       "flags 0x%02x len %u -- RST\n",
				       (unsigned)view.source_port,
				       (int)pa220_web_connection.state,
				       (unsigned)view.flags,
				       (unsigned)view.payload_len);
				pa220_web_rst_segment(&view, src, dst, src_mac);
				return;
			}
		} else if (view.flags == TCP_FLAG_SYN &&
			   !view.payload_len &&
			   (pa220_web_connection.state ==
			    TCP_CORE_FIN_WAIT_1 ||
			    pa220_web_connection.state ==
			    TCP_CORE_FIN_WAIT_2 ||
			    pa220_web_connection.state ==
			    TCP_CORE_CLOSE_WAIT ||
			    pa220_web_connection.state ==
			    TCP_CORE_CLOSING ||
			    pa220_web_connection.state ==
			    TCP_CORE_LAST_ACK ||
			    pa220_web_connection.state ==
			    TCP_CORE_TIME_WAIT)) {
			/* K8: a bare SYN on the same port while the slot is
			 * in a terminal state is a new connection too.
			 * reset_listener clears the L2 peer, so it must be
			 * re-learned or the SYN-ACK cannot be emitted. */
			pa220_web_logf(2, "[web] new SYN adopts terminal slot "
			       "(state=%d) -- re-listening\n",
			       (int)pa220_web_connection.state);
			pa220_web_reset_listener();
			if (tcp_ipv4_tx_learn_peer(&pa220_web_peer, src,
						   src_mac))
				return;
		}
	}

	(void)tcp_core_input(&pa220_web_connection, src, dst, segment,
			     (u16)len, now, tcp_ipv4_tx_emit,
			     &pa220_web_peer);
	/* K8: ANY peer traffic proves the slot is alive -- a 48 MiB
	 * upload streams for minutes as pure RX with no TCP state
	 * transitions and nothing to send, so the tracker must watch
	 * the receive side too or the guard kills healthy uploads. */
	pa220_web_progress_ms = now;
	pa220_web_timewait_retire(now);

	/* Process buffered payload after TCP has recorded any FIN in this segment. */
	pa220_web_service(now);
}

/* The background path uses a PA-220-specific no-wait receive.  This avoids
 * the driver's ordinary POW wait; it is not a proven hard latency bound. */
/* v33: returns the number of frames taken from the queue (0 or 1; the
 * blocking foreground path always reports 0), or -1 on an ownership
 * mismatch. */
static int pa220_web_poll_once(int cooperative)
{
	u32 now;
	int got = 0;

	WATCHDOG_RESET();
	if (cooperative) {
		int rx;

		if (!pa220_web_owner_dev || eth_get_dev() != pa220_web_owner_dev)
			return -1;
		rx = pa220_octeon_mgt_rx();
		if (rx < 0)
			return -1;
		got = rx > 0;
	} else {
		eth_rx();
	}
	now = (u32)get_timer(0);
	pa220_web_service(now);
	if (pa220_web_dhcpd_enabled)
		pa220_dhcpd_expire(&pa220_web_dhcpd_state, now);
	(void)tcp_core_poll(&pa220_web_connection, now,
			    tcp_ipv4_tx_emit, &pa220_web_peer);
	pa220_web_timewait_retire(now);
	pa220_web_service(now);
	return got;
}

/* Foreground-owned state.  Not yet safe to share with CLI or NetLoop. */
struct pa220_web_runtime {
	int active;
	int eth_attempted;
	int tcp_registered;
	int env_snapshot;
	int env_current_selected;
	int net_initialized;
	int changed_ethact, changed_ipaddr, changed_netmask, changed_ethrotate;
	int had_ethact, had_ipaddr, had_netmask, had_ethrotate;
	char saved_ethact[32], saved_ipaddr[16], saved_netmask[16];
	char saved_ethrotate[32];
};

static struct pa220_web_runtime pa220_web_runtime;
/* Startup's rollback result must remain visible to the CLI fault policy. */
static int pa220_web_last_cleanup_failed;

/* Restore only a value still owned by this service.  Do not overwrite a
 * value changed by another actor after startup.  A failed setenv may also
 * have left the original value intact, in which case no restore is needed. */
static int pa220_web_restore_env(const char *name, int changed, int had_value,
				 const char *saved_value, const char *owned_value)
{
	const char *current;

	if (!changed)
		return 0;
	current = getenv(name);
	if ((!had_value && !current) ||
	    (had_value && current && !strcmp(current, saved_value)))
		return 0;
	if (!current || strcmp(current, owned_value)) {
		printf("[web] dhcpd: %s changed externally; not overwriting\n",
		       name);
		return -1;
	}
	return setenv(name, had_value ? saved_value : NULL) ? -1 : 0;
}

/* Reverse acquired resources and report incomplete environment restoration. */
static int pa220_web_stop(void)
{
	struct pa220_web_runtime *r = &pa220_web_runtime;
	int failed = 0;
	int ethact_restored = 1;

	if (r->eth_attempted)
		eth_halt();
	if (r->tcp_registered)
		net_set_tcp_handler(NULL);
	if (pa220_web_dhcpd_enabled) {
		net_set_udp_handler(pa220_web_previous_udp_handler);
		pa220_web_previous_udp_handler = NULL;
		pa220_web_dhcpd_enabled = 0;
		memset(&pa220_web_dhcpd_state, 0,
		       sizeof(pa220_web_dhcpd_state));
	}
	if (r->env_snapshot) {
		if (pa220_web_restore_env("ethrotate", r->changed_ethrotate,
					  r->had_ethrotate, r->saved_ethrotate,
					  PA220_WEB_NO_ETH_ROTATION)) {
			puts("[web] dhcpd: warning restoring ethrotate failed\n");
			failed = 1;
		}
		if (pa220_web_restore_env("ethact", r->changed_ethact,
					  r->had_ethact, r->saved_ethact,
					  PA220_WEB_MGT_IFACE)) {
			puts("[web] dhcpd: warning restoring ethact failed\n");
			failed = 1;
			ethact_restored = 0;
		}
		if (pa220_web_restore_env("ipaddr", r->changed_ipaddr,
					  r->had_ipaddr, r->saved_ipaddr,
					  PA220_WEB_DHCP_DEFAULT_IP)) {
			puts("[web] dhcpd: warning restoring ipaddr failed\n");
			failed = 1;
		}
		if (pa220_web_restore_env("netmask", r->changed_netmask,
					  r->had_netmask, r->saved_netmask,
					  PA220_WEB_DHCP_DEFAULT_MASK)) {
			puts("[web] dhcpd: warning restoring netmask failed\n");
			failed = 1;
		}
		/* eth_set_current() can rewrite even a value which we did not
		 * own or could not restore.  Never normalize such a conflict. */
		if (r->env_current_selected && ethact_restored &&
		    !r->changed_ethact) {
			const char *current = getenv("ethact");

			if ((!r->had_ethact && current) ||
			    (r->had_ethact &&
			     (!current || strcmp(current, r->saved_ethact)))) {
				puts("[web] dhcpd: ethact changed externally; "
				     "not reselecting interface\n");
				failed = 1;
				ethact_restored = 0;
			}
		}
		/* Do not initialize or reselect a network that startup never touched.
		 * In particular the first net_init() clears callbacks and ARP. */
		if (r->env_current_selected && ethact_restored)
			eth_set_current();
		if (r->net_initialized)
			net_init();
		/* eth_set_current() may itself recreate or normalize ethact. */
		if (r->changed_ethact && ethact_restored) {
			const char *current = getenv("ethact");

			if ((!r->had_ethact && current) ||
			    (r->had_ethact &&
			     (!current || strcmp(current, r->saved_ethact)))) {
				puts("[web] dhcpd: ethact changed during interface restore\n");
				failed = 1;
			}
		}
	}
	pa220_web_http_reset();
	tcp_ipv4_tx_clear(&pa220_web_peer);
	tcp_core_init(&pa220_web_connection);
	memset(pa220_web_timewait, 0, sizeof(pa220_web_timewait));
	tcp_core_init(&pa220_web_timewait_scratch);
	pa220_web_owner_dev = NULL;
	memset(r, 0, sizeof(*r));
	pa220_web_last_cleanup_failed = failed;
	return failed ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
}

static int pa220_web_start(int dhcpd_mode)
{
	struct pa220_web_runtime *r = &pa220_web_runtime;
	struct eth_device *dev;
	static const uchar zero_mac[6] = { 0, 0, 0, 0, 0, 0 };
	static const uchar broadcast_mac[6] =
		{ 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	u8 local_ip[4];
	u32 initial_sequence;
	const char *saved_value;

	if (r->active)
		return CMD_RET_FAILURE;
	pa220_web_last_cleanup_failed = 0;
	memset(r, 0, sizeof(*r));
	if (dhcpd_mode) {
		if (!eth_get_dev_by_name(PA220_WEB_MGT_IFACE)) {
			puts("[web] dhcpd: physical PA-220 MGT interface octrgmii0 "
			     "is not registered; refusing fallback\n");
			return CMD_RET_FAILURE;
		}
		r->env_snapshot = 1;
		saved_value = getenv("ethact");
		if (saved_value) {
			if (strlen(saved_value) >= sizeof(r->saved_ethact)) {
				puts("[web] dhcpd: ethact too long to restore safely\n");
				r->env_snapshot = 0;
				return CMD_RET_FAILURE;
			}
			strncpy(r->saved_ethact, saved_value, sizeof(r->saved_ethact) - 1);
			r->had_ethact = 1;
		}
		saved_value = getenv("ipaddr");
		if (saved_value) {
			if (strlen(saved_value) >= sizeof(r->saved_ipaddr)) {
				puts("[web] dhcpd: ipaddr too long to restore safely\n");
				r->env_snapshot = 0;
				return CMD_RET_FAILURE;
			}
			strncpy(r->saved_ipaddr, saved_value, sizeof(r->saved_ipaddr) - 1);
			r->had_ipaddr = 1;
		}
		saved_value = getenv("netmask");
		if (saved_value) {
			if (strlen(saved_value) >= sizeof(r->saved_netmask)) {
				puts("[web] dhcpd: netmask too long to restore safely\n");
				r->env_snapshot = 0;
				return CMD_RET_FAILURE;
			}
			strncpy(r->saved_netmask, saved_value, sizeof(r->saved_netmask) - 1);
			r->had_netmask = 1;
		}
		saved_value = getenv("ethrotate");
		if (saved_value) {
			if (strlen(saved_value) >= sizeof(r->saved_ethrotate)) {
				puts("[web] dhcpd: ethrotate too long to restore safely\n");
				r->env_snapshot = 0;
				return CMD_RET_FAILURE;
			}
			strncpy(r->saved_ethrotate, saved_value,
				sizeof(r->saved_ethrotate) - 1);
			r->had_ethrotate = 1;
		}
		/* Mark attempted changes before calling setenv so cleanup also
		 * handles a failing setter that nevertheless changed a value. */
		if (!r->had_ethrotate ||
		    strcmp(r->saved_ethrotate, PA220_WEB_NO_ETH_ROTATION)) {
			r->changed_ethrotate = 1;
			if (setenv("ethrotate", PA220_WEB_NO_ETH_ROTATION)) {
				puts("[web] dhcpd: cannot disable interface rotation\n");
				goto fail;
			}
		}
		if (!r->had_ethact || strcmp(r->saved_ethact, PA220_WEB_MGT_IFACE)) {
			r->changed_ethact = 1;
			if (setenv("ethact", PA220_WEB_MGT_IFACE)) {
				puts("[web] dhcpd: cannot select MGT interface\n");
				goto fail;
			}
		}
		if (!r->had_ipaddr || !r->saved_ipaddr[0]) {
			r->changed_ipaddr = 1;
			if (setenv("ipaddr", PA220_WEB_DHCP_DEFAULT_IP))
				goto fail;
		}
		if (!r->had_netmask || !r->saved_netmask[0]) {
			r->changed_netmask = 1;
			if (setenv("netmask", PA220_WEB_DHCP_DEFAULT_MASK))
				goto fail;
		}
		/* Select MGT before net_init() so NetOurEther follows octrgmii0. */
		r->env_current_selected = 1;
		eth_set_current();
	}

	r->net_initialized = 1;
	net_init();
	eth_halt();
	eth_set_current();
	dev = eth_get_dev();
	if (!dev) {
		puts("[web] no current Ethernet device\n");
		goto fail;
	}
	if (dhcpd_mode && strcmp(dev->name, PA220_WEB_MGT_IFACE)) {
		puts("[web] dhcpd: current device is not octrgmii0; refusing "
		     "to serve on another interface\n");
		goto fail;
	}
	if (!memcmp(dev->enetaddr, zero_mac, sizeof(zero_mac)) ||
	    !memcmp(dev->enetaddr, broadcast_mac, sizeof(broadcast_mac)) ||
	    (dev->enetaddr[0] & 1)) {
		puts("[web] current Ethernet device has no valid MAC\n");
		goto fail;
	}
	if (!NetOurIP) {
		puts("[web] ipaddr is not configured\n");
		goto fail;
	}
	if (dhcpd_mode && pa220_web_dhcpd_prepare())
		goto fail;

	r->eth_attempted = 1;
	if (eth_init(gd->bd) < 0) {
		puts("[web] Ethernet initialization failed\n");
		goto fail;
	}
	/* eth_init() can change the current device and update its MAC from
	 * the environment.  Do not register handlers until both are rechecked. */
	if (dhcpd_mode && (eth_get_dev() != dev ||
			   strcmp(dev->name, PA220_WEB_MGT_IFACE))) {
		puts("[web] dhcpd: interface changed during initialization\n");
		goto fail;
	}
	dev = eth_get_dev();
	if (!dev || !memcmp(dev->enetaddr, zero_mac, sizeof(zero_mac)) ||
	    !memcmp(dev->enetaddr, broadcast_mac, sizeof(broadcast_mac)) ||
	    (dev->enetaddr[0] & 1)) {
		puts("[web] Ethernet MAC invalid after initialization\n");
		goto fail;
	}
	/* Refresh NetOurEther after eth_init() applies environment MAC values. */
	net_init();

	memcpy(local_ip, &NetOurIP, sizeof(local_ip));
	initial_sequence = (u32)get_timer(0) ^ (u32)NetOurIP;
	tcp_core_init(&pa220_web_connection);
	if (tcp_core_listen(&pa220_web_connection, local_ip,
			    PA220_WEB_TCP_PORT, initial_sequence)) {
		puts("[web] TCP listener initialization failed\n");
		goto fail;
	}

	tcp_ipv4_tx_clear(&pa220_web_peer);
	pa220_web_http_reset();
	pa220_web_owner_dev = dev;
	net_set_tcp_handler(pa220_web_tcp_rx);
	r->tcp_registered = 1;
	http_handler_syslog_event("pa220 web: TCP listener ready on port 80\n",
				  sizeof("pa220 web: TCP listener ready on port 80\n") - 1);
	if (dhcpd_mode) {
		pa220_web_previous_udp_handler = net_get_udp_handler();
		net_set_udp_handler(pa220_web_dhcpd_udp_rx);
		pa220_web_dhcpd_enabled = 1;
		/* K8: the two-line serial banner is gone (user decision A);
		 * the pool facts remain in the syslog event below. */
		http_handler_syslog_event(
			"pa220 web: RAM-only DHCP server enabled (pool .100-.107, lease 3600s)\n",
			sizeof("pa220 web: RAM-only DHCP server enabled (pool .100-.107, lease 3600s)\n") - 1);
	}
	r->active = 1;
	return CMD_RET_SUCCESS;

fail:
	pa220_web_stop();
	return CMD_RET_FAILURE;
}

/* P4-7 cooperative CLI control.  This is single-threaded scheduling, not
 * a general network/POW lock.  See the P4-7 work status for limitations.
 * A pause drops active TCP connections and lease state; resume starts afresh. */
static struct {
	unsigned int command_depth;
	int desired;
	int running;
	int failed;
	int unsafe_cleanup;
	int cli_entered;
} pa220_maintenance;

/* Network console reads and writes can themselves use NetLoop/NetTxPacket.
 * Require exactly the registered serial device on all actual I/O routes.
 * In particular, environment variables alone do not describe a mux safely. */
static int pa220_maintenance_serial_console_only(void)
{
	int i;

	for (i = 0; i < MAX_FILES; i++) {
#ifdef CONFIG_CONSOLE_MUX
		if (cd_count[i] != 1 || !console_devices[i] ||
		    !console_devices[i][0] ||
		    strcmp(console_devices[i][0]->name, "serial"))
			return 0;
#else
		if (!stdio_devices[i] || strcmp(stdio_devices[i]->name, "serial"))
			return 0;
#endif
	}
	return 1;
}

enum pa220_maintenance_status pa220_maintenance_status(void)
{
	if (pa220_maintenance.failed)
		return PA220_MAINTENANCE_FAILED;
	if (pa220_maintenance.running)
		return PA220_MAINTENANCE_RUNNING;
	if (pa220_maintenance.desired && pa220_maintenance.command_depth)
		return PA220_MAINTENANCE_PAUSED;
	return PA220_MAINTENANCE_OFF;
}

int pa220_maintenance_enable(void)
{
	if (pa220_maintenance.failed)
		return CMD_RET_FAILURE;
	if (pa220_maintenance.running)
		return CMD_RET_SUCCESS;
	pa220_maintenance.desired = 1;
	if (pa220_maintenance.command_depth)
		return CMD_RET_SUCCESS;
	/* Do not print on a possibly network-backed console at this boundary. */
	if (!pa220_maintenance_serial_console_only()) {
		pa220_maintenance.desired = 0;
		pa220_maintenance.failed = 1;
		return CMD_RET_FAILURE;
	}
	/* net_init() can erase pre-existing callbacks on its first call.  This
	 * observation is only an admission check, never a substitute for the
	 * external network ownership protocol required by this controller. */
	if (!net_pa220_callbacks_idle()) {
		puts("[web] maintenance: network callbacks or ARP are busy\n");
		pa220_maintenance.desired = 0;
		pa220_maintenance.failed = 1;
		return CMD_RET_FAILURE;
	}
	if (pa220_web_start(1)) {
		pa220_maintenance.desired = 0;
		pa220_maintenance.failed = 1;
		pa220_maintenance.unsafe_cleanup = pa220_web_last_cleanup_failed;
		return CMD_RET_FAILURE;
	}
	pa220_maintenance.running = 1;
	return CMD_RET_SUCCESS;
}

int pa220_maintenance_disable(void)
{
	pa220_maintenance.desired = 0;
	if (pa220_maintenance.running) {
		pa220_maintenance.running = 0;
		if (pa220_web_stop()) {
			pa220_maintenance.failed = 1;
			pa220_maintenance.unsafe_cleanup = 1;
		}
	}
	return pa220_maintenance.failed ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
}

int pa220_maintenance_command_begin(void)
{
	/* A failed startup with complete rollback must not lock the CLI.  A
	 * failed cleanup is different: refuse ordinary commands until recovery. */
	if (pa220_maintenance.failed && pa220_maintenance.unsafe_cleanup)
		return CMD_RET_FAILURE;
	if (pa220_maintenance.command_depth == ~0U) {
		(void)pa220_maintenance_disable();
		pa220_maintenance.failed = 1;
		return CMD_RET_FAILURE;
	}
	if (pa220_web_webterm_inline) {
		/* The web terminal runs this command from inside a request
		 * handler: keep the service (and that connection) alive. */
		pa220_maintenance.command_depth++;
		return CMD_RET_SUCCESS;
	}
	if (pa220_maintenance.running) {
		pa220_maintenance.running = 0;
		if (pa220_web_stop()) {
			pa220_maintenance.desired = 0;
			pa220_maintenance.failed = 1;
			pa220_maintenance.unsafe_cleanup = 1;
			return CMD_RET_FAILURE;
		}
	}
	pa220_maintenance.command_depth++;
	return CMD_RET_SUCCESS;
}

int pa220_maintenance_command_end(void)
{
	if (!pa220_maintenance.command_depth) {
		(void)pa220_maintenance_disable();
		pa220_maintenance.failed = 1;
		return CMD_RET_FAILURE;
	}
	pa220_maintenance.command_depth--;
	if (pa220_web_webterm_inline)
		return CMD_RET_SUCCESS; /* service never stopped */
	if (pa220_maintenance.failed)
		return pa220_maintenance.unsafe_cleanup ?
			CMD_RET_FAILURE : CMD_RET_SUCCESS;
	if (!pa220_maintenance.command_depth && pa220_maintenance.desired)
		return pa220_maintenance_enable();
	return CMD_RET_SUCCESS;
}

/*
 * v33: drain the receive queue.  The CLI idle hook (patch 0009) used to take
 * ONE frame per call and then udelay(1000) unconditionally, so the service
 * handled at most ~1 frame per millisecond: v32 device capture showed one
 * data segment every 0.59 ms (2 per Windows ACK) = 2.3 MB/s backup, and the
 * same cap bounded uploads (~1.3 MB/s, one segment per ms).  Now every
 * queued frame is serviced (bounded by PA220_WEB_POLL_BUDGET so the console
 * still gets its tstc() check between calls), and the count is returned so
 * the idle hook sleeps only when the queue was empty.
 */
#define PA220_WEB_POLL_BUDGET 64
int pa220_maintenance_poll(void)
{
	int handled = 0, rc;

	while (pa220_maintenance.running && !pa220_maintenance.command_depth &&
	       !pa220_maintenance.failed) {
		rc = pa220_web_poll_once(1);
		if (rc < 0) {
			/* Current device/driver changed unexpectedly.  Do not
			 * halt or clear callbacks potentially owned by somebody
			 * else.  Fail closed. */
			pa220_maintenance.running = 0;
			pa220_maintenance.desired = 0;
			pa220_maintenance.failed = 1;
			pa220_maintenance.unsafe_cleanup = 1;
			puts("[web] maintenance: RX ownership lost; "
			     "service disabled\n");
			break;
		}
		if (!rc)
			break;
		handled += rc;
		if (handled >= PA220_WEB_POLL_BUDGET)
			break;
	}
	return handled;
}

/* Entry is separate from the board LED hook so its existing early return and
 * CPLD behaviour are unaffected.  Startup failure must return to the shell. */
void pa220_maintenance_enter_cli(void)
{
	pa220_maintenance.cli_entered = 1;
	if (pa220_maintenance_enable() && pa220_maintenance_serial_console_only())
		puts("[web] maintenance: automatic service unavailable\n");
}

int pa220_maintenance_in_cli(void)
{
	return pa220_maintenance.cli_entered;
}

int do_pa220_web(cmd_tbl_t *cmdtp, int flag, int argc,
		 char * const argv[])
{
	struct eth_device *dev;
	static const uchar zero_mac[6] = { 0, 0, 0, 0, 0, 0 };
	static const uchar broadcast_mac[6] =
		{ 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	int dhcpd_mode = 0;

	(void)cmdtp;
	(void)flag;

	if ((argc != 2 && argc != 3) || strcmp(argv[1], "web"))
		return CMD_RET_USAGE;

	if (argc == 3 && !strcmp(argv[2], "status")) {
		const char *state;

		switch (pa220_maintenance_status()) {
		case PA220_MAINTENANCE_RUNNING: state = "RUNNING"; break;
		case PA220_MAINTENANCE_PAUSED: state = "PAUSED (command active)"; break;
		case PA220_MAINTENANCE_FAILED: state = "FAILED"; break;
		default: state = "OFF"; break;
		}
		printf("[web] maintenance: %s\n", state);
		if (pa220_maintenance.unsafe_cleanup)
			puts("[web] maintenance: cleanup incomplete; network commands blocked\n");
		return CMD_RET_SUCCESS;
	}
	if (argc == 3 && !strcmp(argv[2], "stop"))
		return pa220_maintenance_disable();
	if (argc == 3 && !strcmp(argv[2], "start")) {
		if (!pa220_maintenance.cli_entered) {
			puts("[web] maintenance: CLI scheduler not active\n");
			return CMD_RET_FAILURE;
		}
		/* Retry only after a failure with complete rollback. */
		if (pa220_maintenance.failed && !pa220_maintenance.unsafe_cleanup)
			pa220_maintenance.failed = 0;
		return pa220_maintenance_enable();
	}

	/* Read-only registration preflight: do not select or initialize the port. */
	if (argc == 3 && !strcmp(argv[2], "mgt-check")) {
		dev = eth_get_dev_by_name(PA220_WEB_MGT_IFACE);
		if (!dev) {
			puts("pa220 web mgt-check: octrgmii0 NOT_REGISTERED\n");
			return CMD_RET_FAILURE;
		}
		if (strcmp(dev->name, PA220_WEB_MGT_IFACE) ||
		    !memcmp(dev->enetaddr, zero_mac, sizeof(zero_mac)) ||
		    !memcmp(dev->enetaddr, broadcast_mac, sizeof(broadcast_mac)) ||
		    (dev->enetaddr[0] & 1)) {
			puts("pa220 web mgt-check: registered device identity/MAC invalid\n");
			return CMD_RET_FAILURE;
		}
		printf("pa220 web mgt-check: octrgmii0 REGISTERED MAC=%02x:%02x:%02x:%02x:%02x:%02x\n",
		       dev->enetaddr[0], dev->enetaddr[1], dev->enetaddr[2],
		       dev->enetaddr[3], dev->enetaddr[4], dev->enetaddr[5]);
		puts("Link state is not verified by this read-only check.\n");
		return CMD_RET_SUCCESS;
	}

	if (argc == 3 && strcmp(argv[2], "dhcpd"))
		return CMD_RET_USAGE;
	if (argc == 3)
		dhcpd_mode = 1;

	if (pa220_web_start(dhcpd_mode))
		return CMD_RET_FAILURE;
	printf("[web] uBootKit web UI on TCP port 80 (serial log level %d, "
	       "env pa220_web_log=0..2)\n", pa220_web_log_level());
	puts("[web] Press Ctrl-C to stop.\n");

	while (!ctrlc())
		(void)pa220_web_poll_once(0);

	puts("\n[web] stopped by user\n");
	return pa220_web_stop();
}

/*
 * K8 v27: host-test stubs for the device-only symbols the new webterm/mac
 * endpoints call.  The real definitions live in the device tree (capture.c,
 * lib_md5.c, command.c, cmd_octeon_tlveeprom.c); the host harness includes
 * this file directly and needs weak stand-ins so the test binaries link.
 * PA220_WEB_HOST_TEST is never defined in a device build, so these never
 * shadow the real symbols there.  Every host harness build defines at
 * least one of the PA220_*_HOST_TEST macros; the device build defines
 * none, so the combined guard below is host-only.
 */
#if defined(PA220_WEB_HOST_TEST) || defined(PA220_IMAGE_HOST_TEST) || \
    defined(PA220_PARTITION_HOST_TEST) || defined(PA220_INSTALL_PLAN_HOST_TEST)
__attribute__((weak)) int call_func_capture(int (*func)(void *), void *arg,
					    char *buf, size_t buf_size,
					    size_t *len)
{
	int ret;

	(void)buf_size;
	buf[0] = '\0';
	ret = func(arg);
	if (len)
		*len = 0;
	return ret;
}

__attribute__((weak)) void http_handler_storage_invalidate(void)
{
}

__attribute__((weak)) int run_command(const char *cmd, int flag)
{
	(void)cmd;
	(void)flag;
	return 0;
}

__attribute__((weak)) void md5(unsigned char *input, int len,
			       unsigned char output[16])
{
	int i;

	for (i = 0; i < 16; i++)
		output[i] = 0;
	(void)input;
	(void)len;
}

static uint8_t pa220_host_tlv[64];

__attribute__((weak)) int write_tlv_tuple(octeon_eeprom_header_t *tlv_hdr_ptr)
{
	u32 len = tlv_hdr_ptr->length;

	if (len > sizeof(pa220_host_tlv))
		len = sizeof(pa220_host_tlv);
	memcpy(pa220_host_tlv, tlv_hdr_ptr, len);
	return 0;
}

__attribute__((weak)) int octeon_tlv_get_tuple_addr(uint8_t dev_addr,
		uint16_t type, uint8_t major_version, uint8_t *eeprom_buf,
		uint32_t buf_len)
{
	const octeon_eeprom_header_t *h = (const void *)pa220_host_tlv;

	(void)dev_addr;
	(void)major_version;
	if (h->type != type)
		return (int)(1U << 31);
	memcpy(eeprom_buf, pa220_host_tlv, buf_len < sizeof(pa220_host_tlv) ?
	       buf_len : sizeof(pa220_host_tlv));
	return 0x24;
}
#endif /* PA220_WEB_HOST_TEST */
