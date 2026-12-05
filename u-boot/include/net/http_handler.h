/*
 * PA-220 bounded read-only HTTP URI handler.
 * SPDX-License-Identifier: GPL-2.0+
 */
#ifndef __PA220_HTTP_HANDLER_H__
#define __PA220_HTTP_HANDLER_H__
#include <linux/types.h>
#include <net/http_request.h>
#define HTTP_HANDLER_TX_CAPACITY 1460
/* 192 + 25 (K8 v23 Cache-Control: no-store) + margin for long
 * Content-Disposition names on backup exports. */
#define HTTP_HANDLER_HEADER_CAPACITY 256
#define HTTP_HANDLER_TEXT_MAX 64
#define HTTP_HANDLER_VERSION_MAX 128
#define HTTP_INFO_MEMORY_VALID 0x01
#define HTTP_INFO_ETH_PRESENT 0x02
#define HTTP_INFO_MAC_VALID 0x04
#define HTTP_INFO_IP_VALID 0x08
#define HTTP_INFO_NETMASK_VALID 0x10
#define HTTP_INFO_SERVERIP_VALID 0x20
#define HTTP_INFO_VERSION_VALID 0x40
#define HTTP_INFO_ETH_INIT 0
#define HTTP_INFO_ETH_PASSIVE 1
#define HTTP_INFO_ETH_ACTIVE 2
/*
 * K7.5(B): storage/partition snapshot served by GET /sysinfo.  Values are
 * device-read facts (SPI/MMC probe, MBR scan) or the documented OEM SPI
 * layout (P7-2 forensics, reports/pa220/P7-2).  Absent devices carry
 * present=0 and the JSON omits their blocks entirely, so legacy consumers
 * and fixtures that leave this struct zeroed see the pre-K7.5 schema.
 */
#define HTTP_HANDLER_PART_MAX 12
/* v31: MMC rows carry the filesystem label (ext/swap/GPT, <= 16 chars
 * here, see pa220_partition_names()) or "partN"; index is the MBR/EBR
 * partition number (0 for SPI rows). */
#define HTTP_HANDLER_PART_NAME_MAX 20
struct http_handler_partition {
	char name[HTTP_HANDLER_PART_NAME_MAX];
	u64 start;
	u64 size;
	u32 index;
};
struct http_handler_storage {
	u8 spi_present;
	u64 spi_size;
	u32 spi_page_size;
	u32 spi_sector_size;
	u32 spi_block_size;
	u32 spi_erase_size;
	u8 spi_parts;
	struct http_handler_partition spi_part[HTTP_HANDLER_PART_MAX];
	u8 mmc_present;
	u64 mmc_size;
	u32 mmc_block_size;
	char mmc_version[24];
	u8 mmc_parts;
	struct http_handler_partition mmc_part[HTTP_HANDLER_PART_MAX];
	u8 nand_present;
};
struct http_handler_info {
 char board_name[HTTP_HANDLER_TEXT_MAX];
 char cpu_name[HTTP_HANDLER_TEXT_MAX];
 char interface_name[16];
 u64 memory_start;
 u64 memory_total_bytes;
 u32 board_type;
 u32 cpu_clock_hz;
 u32 uptime_ms;
 u8 mac[6];
 u8 ip[4];
 /* K3: runtime values the uBootKit-shaped endpoints serve.  version is
  * NUL-terminated within the array; netmask/server_ip are 4-byte IPs. */
 char version[HTTP_HANDLER_VERSION_MAX];
 u8 netmask[4];
 u8 server_ip[4];
 /* K4: outcome of the RAM upload drain for the current request. */
 u8 upload_result; /* 0 none, 1 success, 2 fail */
 u8 upload_image;  /* 0 raw, 1 elf, 2 initramfs */
 u8 upload_fail_type; /* 0 unknown, 1 part_not_found, 2 file_too_big */
 u32 upload_bytes;
 char upload_name[HTTP_HANDLER_TEXT_MAX];
 struct http_handler_storage storage;
 u8 flags;
 u8 eth_state;
};
int http_handler_get_device_info(struct http_handler_info *info);
int http_handler_build(const struct http_request *request,
 const struct http_handler_info *info, u8 *output,
 u16 output_capacity, u16 *output_length);
/*
 * K7.5(B): storage snapshot glue hook.  Device builds implement it in
 * net/pa220_storage_uboot.c (one-shot SPI/MMC probe + MBR scan); host
 * fixtures provide their own definition.  Leaving it as a no-op keeps
 * the legacy /sysinfo schema (the extended blocks are omitted when no
 * device is present).
 */
void http_handler_storage_fill(struct http_handler_storage *storage);
/* v31: forget the cached MMC partition rows (after any eMMC write that
 * may change the table or a filesystem label); the next fill rescans. */
void http_handler_storage_invalidate(void);
/*
 * K7.5(B): emit ONLY the /sysinfo JSON body (no HTTP header).  Device
 * callers stream this from a dedicated buffer because the extended
 * storage/partition blocks exceed the 1268-byte dispatch body storage;
 * the case-6 dispatch path still calls the same builder, so the schema
 * has exactly one source.  Returns -1 when the buffer is too small.
 */
int http_handler_build_sysinfo_json(const struct http_handler_info *info,
 u8 *output, u16 capacity, u16 *output_length);
/*
 * K3 maintenance event ring backing GET /syslog/poll.  Producers append
 * whole lines (no NUL, no trailing-NUL requirement; the ring clamps each
 * event to HTTP_HANDLER_SYSLOG_LINE_MAX bytes).  The poll take returns the
 * bytes appended since the previous take across ALL callers -- a single
 * device-wide cursor, not per-session state, matching the single-browser
 * maintenance use case.  When a poller falls behind the ring window the
 * take resyncs from the oldest intact byte and prefixes a truncation marker.
 */
#define HTTP_HANDLER_SYSLOG_CAPACITY 4096
#define HTTP_HANDLER_SYSLOG_LINE_MAX 128
void http_handler_syslog_event(const char *line, u16 len);
u16 http_handler_syslog_take(u8 *out, u16 capacity);
/*
 * Build only the response header block (CRLF-CRLF terminated).  body_len may
 * exceed 65535: large fsdata bodies stream separately through the service
 * loop.  content_encoding (e.g. "gzip") is emitted before Content-Length
 * when non-NULL.  head_only still advertises the full body_len (HEAD).
 */
int http_handler_build_header(const struct http_request *request,
 int status, const char *content_type, const char *content_encoding,
 u32 body_len, int head_only, u8 *output, u16 output_capacity,
 u16 *output_length);
/*
 * K7.5(A): variant that appends an optional Content-Disposition line
 * (e.g. attachment filenames for the /backup export) before the
 * Connection header.  NULL keeps the wire format byte-identical to
 * http_handler_build_header().
 */
int http_handler_build_header_ex(const struct http_request *request,
 int status, const char *content_type, const char *content_encoding,
 u32 body_len, int head_only, const char *content_disposition,
 u8 *output, u16 output_capacity, u16 *output_length);
#endif
