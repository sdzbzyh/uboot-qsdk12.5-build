/*
 * PA-220 bounded read-only HTTP/1.x URI handler.
 * Exact URI allowlist; no decoding, filesystem access, commands or writes.
 * SPDX-License-Identifier: GPL-2.0+
 */
#include <common.h>
#include <net/http_handler.h>

#define HTTP_STATUS_200 200
#define HTTP_STATUS_400 400
#define HTTP_STATUS_404 404
#define HTTP_STATUS_405 405
#define HTTP_STATUS_500 500
#define HTTP_STATUS_413 413

struct http_writer {
 u8 *data;
 u16 capacity;
 u16 length;
 int failed;
};

static const char home_prefix[] =
 "<!doctype html><html><meta charset=utf-8>"
 "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
 "<meta http-equiv=refresh content=30><style>"
 ":root{--b:#101827;--c:#19263a;--t:#e8eef8;--m:#91a2bb}"
 "body{margin:0;background:var(--b);color:var(--t);font:15px system-ui}"
 "header{display:flex;justify-content:space-between}"
 ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));"
 "gap:8px}.card,button{background:var(--c);color:var(--t);padding:10px}"
 "small{color:var(--m)}"
 ".light{--b:#f2f5fa;--c:#fff;--t:#1b2a40;--m:#63748b}"
 "</style><body><main><header><small>UBOOTKIT / READ ONLY</small>"
 "<button id=t>Theme</button></header><h1>PA-220</h1><div class=grid>";
static const char home_status_prefix[] =
 "<section class=card><small>STATUS</small><h2>U-Boot online</h2><p>Uptime ";
static const char home_status_suffix[] = "s</p></section>";
static const char home_board_prefix[] =
 "<section class=card><small>BOARD</small><h2>";
static const char home_board_type[] = "</h2><p>Type ";
static const char home_board_cpu[] = " · CPU ";
static const char home_board_clock[] = " · ";
static const char home_board_suffix[] = " MHz</p></section>";
static const char home_memory_prefix[] =
 "<section class=card><small>DRAM</small><h2>";
static const char home_memory_suffix[] = " MiB</h2></section>";
static const char home_network_prefix[] =
 "<section class=card><small>NETWORK</small><h2>";
static const char home_network_state[] = "</h2><p>";
static const char home_network_ip[] = " · IP ";
static const char home_network_mac[] = " · MAC ";
static const char home_card_suffix[] = "</p></section>";
static const char home_suffix[] =
 "</div></main><script>document.getElementById('t').onclick=function(){"
 "document.body.classList.toggle('light')};</script></body></html>";
static const char error_400[] = "Bad Request\n";
static const char error_404[] = "Not Found\n";
static const char error_405[] = "Method Not Allowed\n";
static const char error_500[] = "Internal Server Error\n";

struct http_route {
 const char *uri;
 u16 length;
 const char *content_type;
};
static const struct http_route routes[] = {
 { "/", 1, "text/html; charset=utf-8" },
 { "/api/status", 11, "application/json" },
 { "/api/board", 10, "application/json" },
 { "/api/memory", 11, "application/json" },
 { "/api/network", 12, "application/json" },
 /* K3: uBootKit-shaped resources.  Write URIs (env/mac/backup/webterm/
  * reboot, network/set|reset) intentionally stay unrouted: unknown URIs
  * fail closed as 404, which the UI surfaces as an error state. */
 { "/version", 8, "text/plain; charset=utf-8" },
 { "/sysinfo", 8, "application/json" },
 { "/network/info", 13, "application/json" },
 { "/syslog/poll", 12, "text/plain; charset=utf-8" },
 /* K4: RAM upload sink.  POST only; the body was already drained into
  * RAM by the service loop before this route builds a response. */
 { "/upload", 7, "application/json" }
};

static u16 bounded_length(const char *s, u16 max)
{
 u16 n;
 if (!s) return 0;
 for (n=0; n<max && s[n]; n++) ;
 return n;
}

/*
 * K3 maintenance event ring (see http_handler.h).  Single producer-safe
 * append because the whole web/DHCP service runs on one loop.
 */
static char syslog_buf[HTTP_HANDLER_SYSLOG_CAPACITY];
static u32 syslog_total;
static u32 syslog_poll;

void http_handler_syslog_event(const char *line, u16 len)
{
 u16 i;
 if(!line) return;
 if(len>HTTP_HANDLER_SYSLOG_LINE_MAX) len=HTTP_HANDLER_SYSLOG_LINE_MAX;
 for(i=0;i<len;i++) {
  syslog_buf[syslog_total%HTTP_HANDLER_SYSLOG_CAPACITY]=line[i];
  syslog_total++;
 }
}

u16 http_handler_syslog_take(u8 *out, u16 capacity)
{
 u32 start,n,i;
 u16 out_n=0;
 if(!out||!capacity) return 0;
 if(syslog_total-syslog_poll>HTTP_HANDLER_SYSLOG_CAPACITY) {
  /* The poller fell behind the window: resync from the oldest intact
   * byte and mark the discontinuity so the client does not stitch a
   * half-lost line onto its history. */
  start=syslog_total-HTTP_HANDLER_SYSLOG_CAPACITY;
  syslog_poll=start;
  if(capacity>=16) {
   memcpy(out,"[log truncated]\n",16);
   out_n=16;
  }
 } else {
  start=syslog_poll;
 }
 n=syslog_total-start;
 if(n>(u32)(capacity-out_n)) n=capacity-out_n;
 for(i=0;i<n;i++)
  out[out_n+i]=(u8)syslog_buf[(start+i)%HTTP_HANDLER_SYSLOG_CAPACITY];
 syslog_poll=start+n;
 return (u16)(out_n+n);
}

static void writer_init(struct http_writer *w, u8 *data, u16 capacity)
{
 w->data=data; w->capacity=capacity; w->length=0; w->failed=0;
}

static void writer_bytes(struct http_writer *w, const char *s, u16 n)
{
 if (w->failed) return;
 if (!s || w->length>w->capacity || n>(u16)(w->capacity-w->length)) {
  w->failed=1; return;
 }
 if (n) memcpy(w->data+w->length,s,n);
 w->length+=n;
}

static void writer_cstr(struct http_writer *w, const char *s)
{
 u16 n=bounded_length(s,256);
 if (n==256) { w->failed=1; return; }
 writer_bytes(w,s,n);
}

static void writer_u64(struct http_writer *w, u64 value)
{
 char digits[20];
 u16 n=0;
 do {
  digits[n++]=(char)('0'+value%10);
  value/=10;
 } while (value && n<sizeof(digits));
 while (n) writer_bytes(w,&digits[--n],1);
}

static void writer_json_string(struct http_writer *w,const char *s,u16 max)
{
 u16 i,n;
 u8 c;
 static const char hex[]="0123456789abcdef";
 if (!s) { writer_cstr(w,"null"); return; }
 n=bounded_length(s,max);
 if (n==max) { w->failed=1; return; }
 writer_cstr(w,"\"");
 for (i=0;i<n;i++) {
  c=(u8)s[i];
  if (c=='"' || c=='\\') {
   char pair[2]; pair[0]='\\'; pair[1]=(char)c;
   writer_bytes(w,pair,2);
  } else if (c<0x20) {
   char esc[6]={'\\','u','0','0',hex[c>>4],hex[c&15]};
   writer_bytes(w,esc,6);
  } else {
   writer_bytes(w,&s[i],1);
  }
 }
 writer_cstr(w,"\"");
}

static void writer_html_string(struct http_writer *w,const char *s,u16 max)
{
 u16 i,n;
 if (!s) { w->failed=1; return; }
 n=bounded_length(s,max);
 if (n==max) { w->failed=1; return; }
 for (i=0;i<n;i++) {
  switch (s[i]) {
  case '&': writer_cstr(w,"&amp;"); break;
  case '<': writer_cstr(w,"&lt;"); break;
  case '>': writer_cstr(w,"&gt;"); break;
  case '"': writer_cstr(w,"&quot;"); break;
  case '\'': writer_cstr(w,"&#39;"); break;
  default: writer_bytes(w,&s[i],1); break;
  }
 }
}

static void writer_mac(struct http_writer *w,const u8 mac[6])
{
 static const char hex[]="0123456789abcdef";
 u16 i;
 for (i=0;i<6;i++) {
  char pair[2];
  pair[0]=hex[mac[i]>>4]; pair[1]=hex[mac[i]&15];
  writer_bytes(w,pair,2);
  if (i!=5) writer_cstr(w,":");
 }
}

static void writer_ip(struct http_writer *w,const u8 ip[4])
{
 u16 i;
 for (i=0;i<4;i++) {
  if (i) writer_cstr(w,".");
  writer_u64(w,ip[i]);
 }
}

static int string_equal(const char *a,const char *b,u16 n)
{
 return a && b && !memcmp(a,b,n) && a[n]=='\0';
}

static int method_token(u8 c)
{
 if ((c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z'))
  return 1;
 switch (c) {
 case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
 case '+': case '-': case '.': case '^': case '_': case 0x60:
 case '|': case '~': return 1;
 default: return 0;
 }
}

/* Syntax validation never normalizes or decodes the request-target. */
static int uri_valid(const char *uri,u16 n)
{
 u16 i;
 u8 c;
 if (!uri || !n || uri[0]!='/') return 0;
 for (i=0;i<n;i++) {
  c=(u8)uri[i];
  if ((c>='0'&&c<='9')||(c>='A'&&c<='Z')||
      (c>='a'&&c<='z')||c=='-'||c=='.'||c=='_'||c=='~'||
      c=='/'||c=='?'||c=='&'||c=='='||c==':'||c=='@'||
      c=='+'||c==','||c==';'||c=='$'||c=='!'||c=='\''||
      c=='('||c==')'||c=='*'||c=='['||c==']')
   continue;
  if (c=='%') {
   if (i+2>=n) return 0;
   if (!((uri[i+1]>='0'&&uri[i+1]<='9')||
         (uri[i+1]>='A'&&uri[i+1]<='F')||
         (uri[i+1]>='a'&&uri[i+1]<='f'))||
       !((uri[i+2]>='0'&&uri[i+2]<='9')||
         (uri[i+2]>='A'&&uri[i+2]<='F')||
         (uri[i+2]>='a'&&uri[i+2]<='f')))
    return 0;
   i+=2; continue;
  }
  return 0;
 }
 return 1;
}

static int route_find(const char *uri,u16 n)
{
 u16 i;
 for (i=0;i<sizeof(routes)/sizeof(routes[0]);i++)
  if (n==routes[i].length && !memcmp(uri,routes[i].uri,n))
   return (int)i;
 return -1;
}

static void build_home(struct http_writer *w,const struct http_handler_info *info)
{
 writer_bytes(w,home_prefix,sizeof(home_prefix)-1);

 writer_bytes(w,home_status_prefix,sizeof(home_status_prefix)-1);
 writer_u64(w,info->uptime_ms/1000U);
 writer_bytes(w,home_status_suffix,sizeof(home_status_suffix)-1);

 writer_bytes(w,home_board_prefix,sizeof(home_board_prefix)-1);
 writer_html_string(w,info->board_name,HTTP_HANDLER_TEXT_MAX);
 writer_bytes(w,home_board_type,sizeof(home_board_type)-1);
 writer_u64(w,info->board_type);
 writer_bytes(w,home_board_cpu,sizeof(home_board_cpu)-1);
 if (info->cpu_name[0])
  writer_html_string(w,info->cpu_name,HTTP_HANDLER_TEXT_MAX);
 else
  writer_cstr(w,"Unavailable");
 writer_bytes(w,home_board_clock,sizeof(home_board_clock)-1);
 writer_u64(w,info->cpu_clock_hz/1000000U);
 writer_bytes(w,home_board_suffix,sizeof(home_board_suffix)-1);

 writer_bytes(w,home_memory_prefix,sizeof(home_memory_prefix)-1);
 if ((info->flags&HTTP_INFO_MEMORY_VALID)&&info->memory_total_bytes)
  writer_u64(w,info->memory_total_bytes/1048576ULL);
 else
  writer_cstr(w,"Unavailable");
 writer_bytes(w,home_memory_suffix,sizeof(home_memory_suffix)-1);

 writer_bytes(w,home_network_prefix,sizeof(home_network_prefix)-1);
 if (info->flags&HTTP_INFO_ETH_PRESENT)
  writer_html_string(w,info->interface_name,sizeof(info->interface_name));
 else
  writer_cstr(w,"Unavailable");
 writer_bytes(w,home_network_state,sizeof(home_network_state)-1);
 if (!(info->flags&HTTP_INFO_ETH_PRESENT))
  writer_cstr(w,"Unavailable");
 else if (info->eth_state==HTTP_INFO_ETH_ACTIVE)
  writer_cstr(w,"Active");
 else if (info->eth_state==HTTP_INFO_ETH_PASSIVE)
  writer_cstr(w,"Passive");
 else
  writer_cstr(w,"Init");
 writer_bytes(w,home_network_ip,sizeof(home_network_ip)-1);
 if (info->flags&HTTP_INFO_IP_VALID)
  writer_ip(w,info->ip);
 else
  writer_cstr(w,"Not configured");
 writer_bytes(w,home_network_mac,sizeof(home_network_mac)-1);
 if (info->flags&HTTP_INFO_MAC_VALID)
  writer_mac(w,info->mac);
 else
  writer_cstr(w,"Unavailable");
 writer_bytes(w,home_card_suffix,sizeof(home_card_suffix)-1);

 writer_bytes(w,home_suffix,sizeof(home_suffix)-1);
}
static void build_status(struct http_writer *w,const struct http_handler_info *info)
{
 writer_cstr(w,"{\"state\":\"running\",\"uptime_ms\":");
 writer_u64(w,info->uptime_ms);
 writer_cstr(w,"}");
}

static void build_board(struct http_writer *w,const struct http_handler_info *info)
{
 writer_cstr(w,"{\"board\":");
 writer_json_string(w,info->board_name,HTTP_HANDLER_TEXT_MAX);
 writer_cstr(w,",\"board_type\":");
 writer_u64(w,info->board_type);
 writer_cstr(w,",\"cpu\":");
 writer_json_string(w,info->cpu_name,HTTP_HANDLER_TEXT_MAX);
 writer_cstr(w,",\"cpu_clock_hz\":");
 writer_u64(w,info->cpu_clock_hz);
 writer_cstr(w,"}");
}

static void build_memory(struct http_writer *w,const struct http_handler_info *info)
{
 writer_cstr(w,"{\"dram_start_bytes\":");
 writer_u64(w,info->memory_start);
 writer_cstr(w,",\"dram_total_bytes\":");
 writer_u64(w,info->memory_total_bytes);
 writer_cstr(w,",\"dram_total_mib\":");
 writer_u64(w,info->memory_total_bytes/1048576ULL);
 writer_cstr(w,"}");
}

static void build_network(struct http_writer *w,const struct http_handler_info *info)
{
 writer_cstr(w,"{\"interface\":");
 if (info->flags&HTTP_INFO_ETH_PRESENT)
  writer_json_string(w,info->interface_name,sizeof(info->interface_name));
 else writer_cstr(w,"null");
 writer_cstr(w,",\"device_state\":");
 if (!(info->flags&HTTP_INFO_ETH_PRESENT))
  writer_json_string(w,"unavailable",12);
 else if (info->eth_state==HTTP_INFO_ETH_ACTIVE)
  writer_json_string(w,"active",7);
 else if (info->eth_state==HTTP_INFO_ETH_PASSIVE)
  writer_json_string(w,"passive",8);
 else writer_json_string(w,"init",5);
 writer_cstr(w,",\"mac\":");
 if (info->flags&HTTP_INFO_MAC_VALID) {
  writer_cstr(w,"\"");
  writer_mac(w,info->mac);
  writer_cstr(w,"\"");
 } else writer_cstr(w,"null");
 writer_cstr(w,",\"ip\":");
 if (info->flags&HTTP_INFO_IP_VALID) {
  writer_cstr(w,"\"");
  writer_ip(w,info->ip);
  writer_cstr(w,"\"");
 } else writer_cstr(w,"null");
 writer_cstr(w,"}");
}

/* K3: uBootKit-shaped resource builders.  Every field is real device state
 * from struct http_handler_info; nothing is synthesized. */

static void build_version(struct http_writer *w,
 const struct http_handler_info *info)
{
 /* Plain-text banner; must keep the "U-Boot" prefix consumed by the
  * maintenance client's stage-3 probe. */
 writer_bytes(w,info->version,
              bounded_length(info->version,HTTP_HANDLER_VERSION_MAX));
}

static void build_sysinfo(struct http_writer *w,
 const struct http_handler_info *info)
{
 writer_cstr(w,"{\"board\":{\"model\":");
 writer_json_string(w,info->board_name,HTTP_HANDLER_TEXT_MAX);
 if (info->flags&HTTP_INFO_MEMORY_VALID) {
  writer_cstr(w,",\"ram_size\":");
  writer_u64(w,info->memory_total_bytes);
 }
 writer_cstr(w,"}");
 if (info->flags&HTTP_INFO_VERSION_VALID) {
  writer_cstr(w,",\"uboot_version\":");
  writer_json_string(w,info->version,HTTP_HANDLER_VERSION_MAX);
 }
 if (bounded_length(info->cpu_name,HTTP_HANDLER_TEXT_MAX)) {
  writer_cstr(w,",\"cpu\":{\"name\":");
  writer_json_string(w,info->cpu_name,HTTP_HANDLER_TEXT_MAX);
  writer_cstr(w,",\"clock_hz\":");
  writer_u64(w,info->cpu_clock_hz);
  writer_cstr(w,"}");
 }
 if (info->flags&HTTP_INFO_MAC_VALID) {
  writer_cstr(w,",\"mac\":\"");
  writer_mac(w,info->mac);
  writer_cstr(w,"\"");
 }
 if (info->flags&HTTP_INFO_IP_VALID) {
  writer_cstr(w,",\"ip\":\"");
  writer_ip(w,info->ip);
  writer_cstr(w,"\"");
 }
 if (info->flags&HTTP_INFO_NETMASK_VALID) {
  writer_cstr(w,",\"netmask\":\"");
  writer_ip(w,info->netmask);
  writer_cstr(w,"\"");
 }
 /* K7.5(B): storage device snapshot.  Emitted only when the device glue
  * filled at least one device, so zero-filled host fixtures keep the
  * legacy /sysinfo schema byte-for-byte. */
 if (info->storage.spi_present||info->storage.mmc_present||
     info->storage.nand_present) {
  writer_cstr(w,",\"devices\":{\"nand\":{\"present\":");
  writer_cstr(w,info->storage.nand_present?"true":"false");
  writer_cstr(w,"}");
  if (info->storage.spi_present) {
   writer_cstr(w,",\"spi\":{\"present\":true,\"size\":");
   writer_u64(w,info->storage.spi_size);
   writer_cstr(w,",\"page_size\":");
   writer_u64(w,info->storage.spi_page_size);
   writer_cstr(w,",\"sector_size\":");
   writer_u64(w,info->storage.spi_sector_size);
   writer_cstr(w,",\"block_size\":");
   writer_u64(w,info->storage.spi_block_size);
   writer_cstr(w,",\"erase_size\":");
   writer_u64(w,info->storage.spi_erase_size);
   writer_cstr(w,"}");
  }
  if (info->storage.mmc_present) {
   writer_cstr(w,",\"mmc\":{\"present\":true,\"size\":");
   writer_u64(w,info->storage.mmc_size);
   writer_cstr(w,",\"block_size\":");
   writer_u64(w,info->storage.mmc_block_size);
   writer_cstr(w,",\"version\":");
   writer_json_string(w,info->storage.mmc_version,
                      sizeof(info->storage.mmc_version));
   writer_cstr(w,"}");
  }
  writer_cstr(w,"}");
 }
 /* K7.5(B): partition tables grouped by bus.  "smem" is always absent on
  * PA-220 (no SMEM table exists); it is listed with present:false so the
  * uBootKit UI keeps its group ordering.  SPI rows mirror the documented
  * OEM flash layout (P7-2 forensics); MMC rows mirror the live MBR scan. */
 if (info->storage.spi_parts||info->storage.mmc_parts) {
  u16 p;
  writer_cstr(w,",\"partitions\":{\"smem\":{\"present\":false}");
  if (info->storage.spi_parts) {
   writer_cstr(w,",\"spi\":{\"present\":true,\"parts\":[");
   for (p=0;p<info->storage.spi_parts&&p<HTTP_HANDLER_PART_MAX;p++) {
    if (p) writer_cstr(w,",");
    writer_cstr(w,"{\"name\":");
    writer_json_string(w,info->storage.spi_part[p].name,
                       HTTP_HANDLER_PART_NAME_MAX);
    writer_cstr(w,",\"start\":");
    writer_u64(w,info->storage.spi_part[p].start);
    writer_cstr(w,",\"size\":");
    writer_u64(w,info->storage.spi_part[p].size);
    writer_cstr(w,"}");
   }
   writer_cstr(w,"]}");
  }
  if (info->storage.mmc_parts) {
   writer_cstr(w,",\"mmc\":{\"present\":true,\"parts\":[");
   for (p=0;p<info->storage.mmc_parts&&p<HTTP_HANDLER_PART_MAX;p++) {
    if (p) writer_cstr(w,",");
    writer_cstr(w,"{\"name\":");
    writer_json_string(w,info->storage.mmc_part[p].name,
                       HTTP_HANDLER_PART_NAME_MAX);
    writer_cstr(w,",\"start\":");
    writer_u64(w,info->storage.mmc_part[p].start);
    writer_cstr(w,",\"size\":");
    writer_u64(w,info->storage.mmc_part[p].size);
    if (info->storage.mmc_part[p].index) {
     writer_cstr(w,",\"index\":");
     writer_u64(w,info->storage.mmc_part[p].index);
    }
    writer_cstr(w,"}");
   }
   writer_cstr(w,"]}");
  }
  writer_cstr(w,"}");
 }
 writer_cstr(w,"}");
}

int http_handler_build_sysinfo_json(const struct http_handler_info *info,
 u8 *out,u16 capacity,u16 *out_len)
{
 struct http_writer w;
 if(!out_len) return -1;
 *out_len=0;
 if(!out||!capacity) return -1;
 if(!info||bounded_length(info->board_name,HTTP_HANDLER_TEXT_MAX)==0)
  return -1;
 writer_init(&w,out,capacity);
 build_sysinfo(&w,info);
 if(w.failed) return -1;
 *out_len=w.length;
 return 0;
}

static void build_network_info(struct http_writer *w,
 const struct http_handler_info *info)
{
 /* uBootKit's network page consumes exactly these three keys and maps
  * falsy values to empty inputs. */
 writer_cstr(w,"{\"ipaddr\":");
 if (info->flags&HTTP_INFO_IP_VALID) {
  writer_cstr(w,"\"");
  writer_ip(w,info->ip);
  writer_cstr(w,"\"");
 } else writer_cstr(w,"null");
 writer_cstr(w,",\"netmask\":");
 if (info->flags&HTTP_INFO_NETMASK_VALID) {
  writer_cstr(w,"\"");
  writer_ip(w,info->netmask);
  writer_cstr(w,"\"");
 } else writer_cstr(w,"null");
 writer_cstr(w,",\"serverip\":");
 if (info->flags&HTTP_INFO_SERVERIP_VALID) {
  writer_cstr(w,"\"");
  writer_ip(w,info->server_ip);
  writer_cstr(w,"\"");
 } else writer_cstr(w,"null");
 writer_cstr(w,"}");
}

static void build_syslog_poll(struct http_writer *w,
 const struct http_handler_info *info,int head_only)
{
 u8 *dst;
 u16 room,n;
 (void)info;
 /* HEAD advertises an empty body: the poll cursor must only move when
  * bytes are actually delivered to a poller. */
 if (head_only||w->failed) return;
 room=(u16)(w->capacity-w->length);
 dst=w->data+w->length;
 n=http_handler_syslog_take(dst,room);
 w->length=(u16)(w->length+n);
}

/* K4: uBootKit upload contract -- {"status":"success|fail","info":{...}}.
 * Success info renders Name/Size/Type rows in the UI (buildSuccessMessage);
 * failures key on info.type (buildErrorMessage: part_not_found et al). */
static void build_upload(struct http_writer *w,
 const struct http_handler_info *info)
{
 if (info->upload_result==1) {
  writer_cstr(w,"{\"status\":\"success\",\"info\":{\"name\":");
  if (info->upload_name[0])
   writer_json_string(w,info->upload_name,HTTP_HANDLER_TEXT_MAX);
  else writer_cstr(w,"\"firmware.bin\"");
  writer_cstr(w,",\"size\":");
  writer_u64(w,info->upload_bytes);
  writer_cstr(w,",\"type\":");
  if (info->upload_image==1) writer_cstr(w,"\"elf\"");
  else if (info->upload_image==2) writer_cstr(w,"\"initramfs\"");
  else writer_cstr(w,"\"raw\"");
  writer_cstr(w,"}}");
 } else {
  const char *kind="unknown";
  const char *msg="RAM upload validation failed";
  if (info->upload_fail_type==1) {
   kind="part_not_found";
   msg="multipart framing invalid or body truncated";
  } else if (info->upload_fail_type==2) {
   kind="file_too_big";
   msg="upload exceeds the RAM receive limit";
  }
  writer_cstr(w,"{\"status\":\"fail\",\"info\":{\"type\":");
  writer_json_string(w,kind,32);
  writer_cstr(w,",\"message\":");
  writer_json_string(w,msg,64);
  writer_cstr(w,"}}");
 }
}

static const char *reason(int status)
{
 switch(status) {
 case HTTP_STATUS_200: return "OK";
 case HTTP_STATUS_400: return "Bad Request";
 case HTTP_STATUS_404: return "Not Found";
 case HTTP_STATUS_405: return "Method Not Allowed";
 case HTTP_STATUS_413: return "Payload Too Large";
 default: return "Internal Server Error";
 }
}

static int header_bytes(char *h,u16 *n,const char *s,u16 count)
{
 if (count>(u16)(HTTP_HANDLER_HEADER_CAPACITY-*n)) return -1;
 memcpy(h+*n,s,count); *n+=count; return 0;
}

static int header_cstr(char *h,u16 *n,const char *s)
{
 u16 count=bounded_length(s,128);
 if (count==128) return -1;
 return header_bytes(h,n,s,count);
}

static int header_u64(char *h,u16 *n,u64 value)
{
 char digits[20];
 u16 count=0;
 do {
  digits[count++]=(char)('0'+value%10);
  value/=10;
 } while(value&&count<sizeof(digits));
 while(count)
  if(header_bytes(h,n,&digits[--count],1)) return -1;
 return 0;
}

static int build_response(const struct http_request *request,int status,
 const char *type,const u8 *body,u16 body_len,int head_only,
 u8 *out,u16 capacity,u16 *out_len)
{
 u16 n=0,total;
 if(http_handler_build_header(request,status,type,NULL,
                              (u32)body_len,head_only,
                              out,capacity,&n))
  return -1;
 if(!head_only&&body_len>capacity-n) return -1;
 total=(u16)(n+(head_only?0:body_len));
 if(!head_only&&body_len) memmove(out+n,body,body_len);
 *out_len=total;
 return 0;
}

int http_handler_build_header(const struct http_request *request,
 int status, const char *content_type, const char *content_encoding,
 u32 body_len, int head_only, u8 *out, u16 output_capacity,
 u16 *out_len)
{
 return http_handler_build_header_ex(request,status,content_type,
  content_encoding,body_len,head_only,NULL,out,output_capacity,out_len);
}

int http_handler_build_header_ex(const struct http_request *request,
 int status, const char *content_type, const char *content_encoding,
 u32 body_len, int head_only, const char *content_disposition,
 u8 *out, u16 output_capacity, u16 *out_len)
{
 char header[HTTP_HANDLER_HEADER_CAPACITY];
 const char *version="HTTP/1.1";
 u16 n=0;
 /* head_only is part of the caller contract but intentionally unused:
  * HEAD advertises the full body_len and sends no body afterwards. */
 (void)head_only;
 if(!out_len||!content_type) return -1;
 *out_len=0;
 if(!out||!output_capacity) return -1;
 if(request&&string_equal(request->version,"HTTP/1.0",8))
  version="HTTP/1.0";
 if(header_cstr(header,&n,version)||header_cstr(header,&n," ")||
    header_u64(header,&n,(u64)status)||header_cstr(header,&n," ")||
    header_cstr(header,&n,reason(status))||
    header_cstr(header,&n,"\r\nContent-Type: ")||
    header_cstr(header,&n,content_type))
  return -1;
 if(content_encoding) {
  if(header_cstr(header,&n,"\r\nContent-Encoding: ")||
     header_cstr(header,&n,content_encoding))
   return -1;
 }
 if(header_cstr(header,&n,"\r\nContent-Length: ")||
    header_u64(header,&n,(u64)body_len))
  return -1;
 if(content_disposition) {
  if(header_cstr(header,&n,"\r\nContent-Disposition: ")||
     header_cstr(header,&n,content_disposition))
   return -1;
 }
 /* K8 v23: every response is uncacheable.  The device image changes
  * between test sessions while the URL stays constant; Chrome's
  * heuristic caching served stale pages (the v22 auto-start never
  * ran because the browser executed an older cached firmware.html).
  * With no-store every navigation re-fetches the real page. */
 if(header_cstr(header,&n,"\r\nCache-Control: no-store"))
  return -1;
 if(header_cstr(header,&n,"\r\nConnection: close\r\n"))
  return -1;
 if(status==HTTP_STATUS_405) {
  /* Per-URI method surface: upload/result/backup/uboot-apply/reboot/
   * mmc-apply are POST-only, /api/storage and the two plan endpoints
   * are GET-only; every other route takes GET/HEAD. */
  const char *allow="Allow: GET, HEAD\r\n";
  u16 alen=bounded_length(request?request->uri:NULL,HTTP_REQ_URI_MAX);
  if(request&&alen==7&&!memcmp(request->uri,"/upload",7))
   allow="Allow: POST\r\n";
  else if(request&&alen==7&&!memcmp(request->uri,"/result",7))
   allow="Allow: POST\r\n";
  else if(request&&alen==7&&!memcmp(request->uri,"/backup",7))
   allow="Allow: POST\r\n";
  else if(request&&alen==12&&!memcmp(request->uri,"/uboot/apply",12))
   allow="Allow: POST\r\n";
  else if(request&&alen==7&&!memcmp(request->uri,"/reboot",7))
   allow="Allow: POST\r\n";
  else if(request&&alen==10&&!memcmp(request->uri,"/mmc/apply",10))
   allow="Allow: POST\r\n";
  else if(request&&alen==9&&!memcmp(request->uri,"/mmc/plan",9))
   allow="Allow: GET\r\n";
  else if(request&&alen==11&&!memcmp(request->uri,"/uboot/plan",11))
   allow="Allow: GET\r\n";
  else if(request&&alen==12&&!memcmp(request->uri,"/api/storage",12))
   allow="Allow: GET\r\n";
  if(header_cstr(header,&n,allow))
   return -1;
 }
 if(header_cstr(header,&n,"\r\n")) return -1;
 if(n>=HTTP_HANDLER_HEADER_CAPACITY||n>output_capacity)
  return -1;
 memcpy(out,header,n);
 *out_len=n;
 return 0;
}

int http_handler_build(const struct http_request *request,
 const struct http_handler_info *info,u8 *out,u16 capacity,u16 *out_len)
{
 struct http_writer body;
 const char *error_body=NULL;
 const char *type="text/plain; charset=utf-8";
 u16 error_len=0,method_len,uri_len;
 int status=HTTP_STATUS_200,head_only=0,route=-1;
 u8 body_storage[HTTP_HANDLER_TX_CAPACITY-HTTP_HANDLER_HEADER_CAPACITY];
 u16 i;

 if(!out_len) return -1;
 *out_len=0;
 if(!out||!capacity) return -1;
 if(capacity>HTTP_HANDLER_TX_CAPACITY) capacity=HTTP_HANDLER_TX_CAPACITY;
 out[0]=0;
 if(!request) {
  status=HTTP_STATUS_400; error_body=error_400;
  error_len=sizeof(error_400)-1; goto error_response;
 }
 method_len=bounded_length(request->method,sizeof(request->method));
 if(!method_len||method_len==sizeof(request->method)) {
  status=HTTP_STATUS_400; error_body=error_400;
  error_len=sizeof(error_400)-1; goto error_response;
 }
 for(i=0;i<method_len;i++)
  if(!method_token((u8)request->method[i])) {
   status=HTTP_STATUS_400; error_body=error_400;
   error_len=sizeof(error_400)-1; goto error_response;
  }
 /* Recognize HEAD before URI/version errors so even error replies have no body. */
 head_only=(method_len==4&&!memcmp(request->method,"HEAD",4));
 uri_len=bounded_length(request->uri,sizeof(request->uri));
 if(!uri_len||uri_len==sizeof(request->uri)||
    (!string_equal(request->version,"HTTP/1.0",8)&&
     !string_equal(request->version,"HTTP/1.1",8))) {
  status=HTTP_STATUS_400; error_body=error_400;
  error_len=sizeof(error_400)-1; goto error_response;
 }
 if(!uri_valid(request->uri,uri_len)) {
  status=HTTP_STATUS_400; error_body=error_400;
  error_len=sizeof(error_400)-1; goto error_response;
 }
 route=route_find(request->uri,uri_len);
 if(route<0) {
  status=HTTP_STATUS_404; error_body=error_404;
  error_len=sizeof(error_404)-1; goto error_response;
 }
 if(route==9) {
  /* /upload is POST-only by contract; GET/HEAD keep 405+Allow. */
  if(!string_equal(request->method,"POST",4)) {
   status=HTTP_STATUS_405; error_body=error_405;
   error_len=sizeof(error_405)-1; goto error_response;
  }
 } else if(!string_equal(request->method,"GET",3)&&!head_only) {
  status=HTTP_STATUS_405; error_body=error_405;
  error_len=sizeof(error_405)-1; goto error_response;
 }
 if(!info) {
  status=HTTP_STATUS_500; error_body=error_500;
  error_len=sizeof(error_500)-1; goto error_response;
 }
 if((route==0||route==2)&&
    bounded_length(info->board_name,HTTP_HANDLER_TEXT_MAX)==0) {
  status=HTTP_STATUS_500; error_body=error_500;
  error_len=sizeof(error_500)-1; goto error_response;
 }
 if(route==3&&(!(info->flags&HTTP_INFO_MEMORY_VALID)||
                !info->memory_total_bytes)) {
  status=HTTP_STATUS_500; error_body=error_500;
  error_len=sizeof(error_500)-1; goto error_response;
 }
 if(route==5&&!(info->flags&HTTP_INFO_VERSION_VALID)) {
  status=HTTP_STATUS_500; error_body=error_500;
  error_len=sizeof(error_500)-1; goto error_response;
 }
 if(route==9&&info->upload_result==0) {
  status=HTTP_STATUS_500; error_body=error_500;
  error_len=sizeof(error_500)-1; goto error_response;
 }
 if(route==6&&bounded_length(info->board_name,HTTP_HANDLER_TEXT_MAX)==0) {
  status=HTTP_STATUS_500; error_body=error_500;
  error_len=sizeof(error_500)-1; goto error_response;
 }

 type=routes[route].content_type;
 writer_init(&body,body_storage,sizeof(body_storage));
 switch(route) {
 case 0: build_home(&body,info); break;
 case 1: build_status(&body,info); break;
 case 2: build_board(&body,info); break;
 case 3: build_memory(&body,info); break;
 case 4: build_network(&body,info); break;
 case 5: build_version(&body,info); break;
 case 6: build_sysinfo(&body,info); break;
 case 7: build_network_info(&body,info); break;
 case 8: build_syslog_poll(&body,info,head_only); break;
 case 9: build_upload(&body,info); break;
 default: body.failed=1; break;
 }
 /* A render/capacity failure is not a response: publish no partial bytes. */
 if(body.failed) return -1;
 if(build_response(request,status,type,body_storage,
                   body.length,head_only,out,capacity,out_len))
  return -1;
 return 0;

error_response:
 writer_init(&body,body_storage,sizeof(body_storage));
 writer_bytes(&body,error_body,error_len);
 if(body.failed) return -1;
 if(build_response(request,status,"text/plain; charset=utf-8",
                   body_storage,body.length,head_only,
                   out,capacity,out_len))
  return -1;
 return 0;
}
