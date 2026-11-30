/*
 * PA-220 bounded read-only HTTP URI handler.
 * SPDX-License-Identifier: GPL-2.0+
 */
#ifndef __PA220_HTTP_HANDLER_H__
#define __PA220_HTTP_HANDLER_H__
#include <linux/types.h>
#include <net/http_request.h>
#define HTTP_HANDLER_TX_CAPACITY 1460
#define HTTP_HANDLER_HEADER_CAPACITY 192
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
 u8 upload_image;  /* 0 raw, 1 elf */
 u8 upload_fail_type; /* 0 unknown, 1 part_not_found, 2 file_too_big */
 u32 upload_bytes;
 char upload_name[HTTP_HANDLER_TEXT_MAX];
 u8 flags;
 u8 eth_state;
};
int http_handler_get_device_info(struct http_handler_info *info);
int http_handler_build(const struct http_request *request,
 const struct http_handler_info *info, u8 *output,
 u16 output_capacity, u16 *output_length);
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
#endif
