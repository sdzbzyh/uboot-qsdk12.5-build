#include <common.h>
#include <command.h>
#include <stdio_dev.h>
#include <net.h>
#include <net/tcp.h>
#include <net/tcp_ipv4_tx.h>
#include <net/http_handler.h>
#include <net/pa220_fsdata.h>
#include <asm/global_data.h>

extern int do_pa220_web(cmd_tbl_t *cmdtp, int flag, int argc, char * const argv[]);

static const u8 local_ip[4] = { 192, 0, 2, 1 };
static const u8 peer_ip[4] = { 192, 0, 2, 2 };
static const u8 peer_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const u8 alt_peer_ip[4] = { 192, 0, 2, 3 };
static const u8 alt_peer_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x66 };
static int allow_alt_peer;
static const char request_text[] =
 "GET /api/board HTTP/1.1\r\nHost: host\r\n\r\n";
static const char *request_text_ptr = request_text;
static unsigned psh_segments;
static char *service_argv[3];

IPaddr_t NetOurIP;
IPaddr_t NetOurSubnetMask;
/* /version source banner (http_handler_uboot.c reads this). */
const char version_string[] = "U-Boot 2016.11-pa220 (host fixture)";
/* K7.5: host stub for the POST /reboot reset path; the tests assert the
 * reset fires only after the response was drained. */
int do_reset_stub_count;
int do_reset(cmd_tbl_t *cmdtp, int flag, int argc, char * const argv[])
{
 (void)cmdtp; (void)flag; (void)argc; (void)argv;
 do_reset_stub_count++;
 return 0;
}
/* K7.5(B): host fixture keeps the legacy /sysinfo schema (no storage
 * snapshot).  Device builds get the real one from net/pa220_storage_uboot.c. */
void http_handler_storage_fill(struct http_handler_storage *storage)
{
 (void)storage;
}
static uchar tx_buffer[PKTSIZE];
uchar *NetTxPacket = tx_buffer;
uchar NetBcastAddr[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static struct eth_device device;
static int mgt_registered = 1;
static struct bd_info board_data;
static struct global_data global_data_storage;
struct global_data *gd = &global_data_storage;
struct stdio_dev *stdio_devices[MAX_FILES];
#ifdef CONFIG_CONSOLE_MUX
struct stdio_dev **console_devices[MAX_FILES];
int cd_count[MAX_FILES];
#endif

static void (*rx_handler)(const uchar *, unsigned, IPaddr_t, IPaddr_t,
                          const uchar [6]);
static u8 last_output[TCP_CORE_WIRE_MAX];
static u16 last_output_len;
/* K3 main.js gz is ~57KB: the capture window must hold a full response. */
static u8 response_capture[HTTP_HANDLER_TX_CAPACITY * 128];
static u32 response_capture_len;
static unsigned response_bytes_sent;
static unsigned response_bytes_acked;
static unsigned response_bytes_acked_at_fin;
static unsigned output_count;
static unsigned rx_events;
static unsigned watchdog_resets;
static unsigned eth_init_count;
static unsigned eth_halt_count;
static unsigned handler_register_count;
static int synack_seen;
static int fin_seen;
static int fin_acked;
static int service_complete;
static u32 fake_time = 100;

static void put16(u8 *p, u16 v) { p[0]=(u8)(v>>8); p[1]=(u8)v; }
static void put32(u8 *p, u32 v)
{
 p[0]=(u8)(v>>24); p[1]=(u8)(v>>16); p[2]=(u8)(v>>8); p[3]=(u8)v;
}
static u32 get32(const u8 *p)
{
 return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];
}
static u32 ip_value(const u8 ip[4])
{
 u32 value;
 memcpy(&value,ip,4);
 return value;
}
static u16 build_segment(u8 *out,u32 seq,u32 ack,u8 flags,
                         const u8 *payload,u16 payload_len)
{
 u16 len=(u16)(20+payload_len);
 memset(out,0,len);
 put16(out,49152); put16(out+2,80); put32(out+4,seq); put32(out+8,ack);
 out[12]=0x50; out[13]=flags; put16(out+14,4096);
 if(payload_len) memcpy(out+20,payload,payload_len);
 put16(out+16,tcp_checksum_ipv4(peer_ip,local_ip,out,len));
 return len;
}
static u32 last_server_end(void)
{
 u16 hlen;
 u32 end;
 u8 flags;
 if(last_output_len<20) return 0;
 hlen=(u16)((last_output[12]>>4)*4);
 if(hlen>last_output_len) return 0;
 flags=last_output[13];
 end=get32(last_output+4)+(last_output_len-hlen);
 if(flags&TCP_FLAG_SYN) end++;
 if(flags&TCP_FLAG_FIN) end++;
 return end;
}
static int contains_bytes(const u8 *hay,u16 hay_len,const char *needle)
{
 size_t n=strlen(needle);
 u16 i;
 if(n>hay_len) return 0;
 for(i=0;i<=hay_len-n;i++)
  if(!memcmp(hay+i,needle,n)) return 1;
 return 0;
}

void tcp_ipv4_tx_clear(struct tcp_ipv4_tx_peer *peer)
{
 if(peer) memset(peer,0,sizeof(*peer));
}
int tcp_ipv4_tx_learn_peer(struct tcp_ipv4_tx_peer *peer,
                           const u8 src[4],const u8 mac[6])
{
 if(!peer || ((memcmp(src,peer_ip,4) || memcmp(mac,peer_mac,6)) &&
              (!allow_alt_peer || memcmp(src,alt_peer_ip,4) ||
               memcmp(mac,alt_peer_mac,6)))) return -1;
 memcpy(peer->ip,src,4); memcpy(peer->mac,mac,6); peer->valid=1;
 return 0;
}
int tcp_ipv4_tx_peer_matches(const struct tcp_ipv4_tx_peer *peer,
                             const u8 src[4],const u8 mac[6])
{
 return peer&&peer->valid&&!memcmp(peer->ip,src,4)&&!memcmp(peer->mac,mac,6);
}
int tcp_ipv4_tx_emit(void *arg,const u8 src[4],const u8 dst[4],
                     const u8 *segment,u16 len)
{
 struct tcp_ipv4_tx_peer *peer=arg;
 u16 hlen;
 u8 flags;
 if(!peer||!peer->valid||memcmp(src,local_ip,4)||memcmp(dst,peer->ip,4)||
    len<20||len>sizeof(last_output)) return -1;
 memcpy(last_output,segment,len); last_output_len=len; output_count++;
 hlen=(u16)((segment[12]>>4)*4); flags=segment[13];
 if((flags&(TCP_FLAG_SYN|TCP_FLAG_ACK))==(TCP_FLAG_SYN|TCP_FLAG_ACK))
  synack_seen=1;
 if((flags&TCP_FLAG_PSH)&&len>=hlen) {
  u16 payload=(u16)(len-hlen);
  psh_segments++;
  if(response_capture_len+payload<=sizeof(response_capture)) {
   memcpy(response_capture+response_capture_len,segment+hlen,payload);
   response_capture_len+=payload;
   response_bytes_sent+=payload;
  }
 }
 if(flags&TCP_FLAG_FIN) {
  fin_seen=1;
  response_bytes_acked_at_fin=response_bytes_acked;
 }
 return 0;
}

void pa220_host_watchdog_reset(void) { watchdog_resets++; }
#define PA220_HOST_ENV_MAX 16
static char pa220_host_env_names[PA220_HOST_ENV_MAX][32];
static char pa220_host_env_vals[PA220_HOST_ENV_MAX][256];
static unsigned pa220_host_env_count;
char *pa220_host_getenv(const char *name)
{
 unsigned i;
 if (!name) return NULL;
 for (i = 0; i < pa220_host_env_count; i++)
  if (!strcmp(pa220_host_env_names[i], name))
   return pa220_host_env_vals[i];
 return NULL;
}
int pa220_host_setenv(const char *name, const char *value)
{
 unsigned i;
 if (!name || !name[0] || strlen(name) >= 32) return 1;
 for (i = 0; i < pa220_host_env_count; i++)
  if (!strcmp(pa220_host_env_names[i], name)) break;
 if (i == pa220_host_env_count) {
  if (i >= PA220_HOST_ENV_MAX) return 1;
  strcpy(pa220_host_env_names[i], name);
  pa220_host_env_count++;
 }
 if (!value) {
  if (i + 1 < pa220_host_env_count) {
   memmove(pa220_host_env_names[i], pa220_host_env_names[i + 1],
    (pa220_host_env_count - i - 1) * sizeof(pa220_host_env_names[0]));
   memmove(pa220_host_env_vals[i], pa220_host_env_vals[i + 1],
    (pa220_host_env_count - i - 1) * sizeof(pa220_host_env_vals[0]));
  }
  pa220_host_env_count--;
  return 0;
 }
 if (strlen(value) >= 256) return 1;
 strcpy(pa220_host_env_vals[i], value);
 return 0;
}
int pa220_host_saveenv(void) { return 0; }
char *pa220_host_getenv_default(const char *name)
{
 if (name && !strcmp(name, "bootdelay")) return "2";
 /* K8 v25: the network factory trio, mirroring the original
  * uBootKit failsafe defaults (network.c CONFIG_IPADDR fallbacks). */
 if (name && !strcmp(name, "ipaddr")) return "192.168.1.1";
 if (name && !strcmp(name, "netmask")) return "255.255.255.0";
 if (name && !strcmp(name, "serverip")) return "192.168.1.2";
 return NULL;
}
void net_init(void) { }
int net_pa220_callbacks_idle(void) { return 1; }
int pa220_octeon_mgt_rx(void) { return 0; }
void eth_halt(void) { eth_halt_count++; }
void eth_set_current(void) { }
struct eth_device *eth_get_dev(void) { return &device; }
struct eth_device *eth_get_dev_by_name(const char *name)
{
 return mgt_registered && !strcmp(name,"octrgmii0") ? &device : NULL;
}
int NetSetEther(uchar *pkt, uchar *ether, uint prot)
{
 (void)pkt; (void)ether; (void)prot;
 return 14;
}
int NetSendUDPPacket(uchar *ether, IPaddr_t dest, int dport, int sport,
                     int payload_len)
{
 (void)ether; (void)dest; (void)dport; (void)sport; (void)payload_len;
 return 0;
}
rxhand_f *net_get_udp_handler(void) { return NULL; }
void net_set_udp_handler(rxhand_f *handler) { (void)handler; }
int eth_init(struct bd_info *bd) { (void)bd; eth_init_count++; return 0; }
u32 get_timer(u32 base) { (void)base; return fake_time++; }
void net_set_tcp_handler(void (*handler)(const uchar *,unsigned,IPaddr_t,
                                         IPaddr_t,const uchar [6]))
{
 rx_handler=handler;
 handler_register_count++;
}
int ctrlc(void) { return service_complete; }

static void inject(u32 seq,u32 ack,u8 flags,const u8 *payload,u16 payload_len)
{
 u8 segment[TCP_CORE_WIRE_MAX];
 u16 len;
 if(!rx_handler) { fprintf(stderr,"RX handler unexpectedly NULL\n"); exit(2); }
 len=build_segment(segment,seq,ack,flags,payload,payload_len);
 rx_handler(segment,len,ip_value(peer_ip),ip_value(local_ip),peer_mac);
}

static u32 server_ack_base;

void eth_rx(void)
{
 u32 ack;
 if(rx_events==0) {
  inject(5000,0,TCP_FLAG_SYN,NULL,0);
 } else if(rx_events==1) {
  ack=last_server_end();
  inject(5001,ack,TCP_FLAG_ACK,NULL,0);
 } else if(rx_events==2) {
  ack=last_server_end();
  /* K8 burst accounting: the ACK we inject is cumulative, so the
   * acked byte count comes from the ack value itself, not from the
   * last emitted segment's payload (a service tick can emit a burst). */
  server_ack_base=ack;
  inject(5001,ack,TCP_FLAG_ACK|TCP_FLAG_PSH|TCP_FLAG_FIN,
         (const u8 *)request_text_ptr,
         (u16)strlen(request_text_ptr));
 } else {
  u8 flags=last_output_len>=20?last_output[13]:0;
  ack=last_server_end();
  if(flags&TCP_FLAG_PSH)
   response_bytes_acked=ack-server_ack_base-
                        ((flags&TCP_FLAG_FIN)?1u:0u);
  if(flags&TCP_FLAG_FIN) fin_acked=1;
  inject(5001+(u32)strlen(request_text_ptr)+1,ack,
         TCP_FLAG_ACK,NULL,0);
  if(flags&TCP_FLAG_FIN) service_complete=1;
 }
 rx_events++;
}

static void reset_exchange(const char *req)
{
 request_text_ptr=req;
 response_capture_len=0;
 response_bytes_sent=0;
 response_bytes_acked=0;
 response_bytes_acked_at_fin=0;
 output_count=0;
 psh_segments=0;
 rx_events=0;
 watchdog_resets=0;
 synack_seen=0; fin_seen=0; fin_acked=0;
 service_complete=0;
}

static const struct pa220_fsdata_asset *asset_by_uri(const char *uri)
{
 u16 n=0;
 while(uri[n]) n++;
 return pa220_fsdata_find(uri,n);
}

static u16 build_expected_header(char *buf,size_t cap,const char *status,
 const struct pa220_fsdata_asset *a,int with_gzip)
{
 snprintf(buf,cap,
  "HTTP/1.1 %s\r\nContent-Type: %s\r\n%sContent-Length: %u\r\n"
  "Cache-Control: no-store\r\n"
  "Connection: close\r\n\r\n",
  status,a->content_type,with_gzip?"Content-Encoding: gzip\r\n":"",
  a->length);
 return (u16)strlen(buf);
}

/* Drive one full request/response lifecycle and verify generic invariants. */
static int run_exchange(const char *req,const char *label)
{
 unsigned init0=eth_init_count,halt0=eth_halt_count,reg0=handler_register_count;
 unsigned rx0=rx_events,wd0=watchdog_resets;
 int rc;

 reset_exchange(req);
 rc=do_pa220_web(NULL,0,2,service_argv);
 if(rc!=0) {
  fprintf(stderr,"%s: foreground command returned %d\n",label,rc);
  return -1;
 }
 if(!synack_seen||!response_bytes_sent||!fin_seen||!fin_acked) {
  fprintf(stderr,"%s: missing lifecycle event: synack=%d response=%u "
          "fin=%d fin_ack=%d\n",label,synack_seen,response_bytes_sent,
          fin_seen,fin_acked);
  return -1;
 }
 if(response_bytes_acked!=response_bytes_sent ||
    response_bytes_acked_at_fin!=response_bytes_sent) {
  fprintf(stderr,"%s: FIN before full ACK: sent=%u acked=%u at_fin=%u\n",
          label,response_bytes_sent,response_bytes_acked,
          response_bytes_acked_at_fin);
  return -1;
 }
 if(rx_handler||eth_init_count!=init0+1||eth_halt_count!=halt0+2||
    handler_register_count!=reg0+2) {
  fprintf(stderr,"%s: per-service cleanup invariant failed\n",label);
  return -1;
 }
 (void)rx0; (void)wd0;
 if(!rx_events||watchdog_resets!=rx_events) {
  fprintf(stderr,"%s: expected one watchdog reset per RX poll: "
          "wd=%u rx=%u\n",label,watchdog_resets,rx_events);
  return -1;
 }
 return 0;
}

int main(void)
{
 char *mgt_check_argv[]={"pa220","web","mgt-check"};
 int rc;
 memcpy(&NetOurIP,local_ip,4);
 memset(&device,0,sizeof(device));
 strcpy(device.name,"eth0");
 memcpy(device.enetaddr,(u8[]){0x02,0xaa,0xbb,0xcc,0xdd,0xee},6);
 device.state=ETH_STATE_ACTIVE;
 strcpy(device.name,"octrgmii0");
 mgt_registered=1;
 rc=do_pa220_web(NULL,0,3,mgt_check_argv);
 if(rc!=CMD_RET_SUCCESS || eth_init_count || eth_halt_count ||
    handler_register_count) {
  fprintf(stderr,"read-only MGT check should pass without starting network\n");
  return 1;
 }
 device.enetaddr[0]=0x01; /* multicast MAC must fail closed */
 rc=do_pa220_web(NULL,0,3,mgt_check_argv);
 if(rc!=CMD_RET_FAILURE || eth_init_count || eth_halt_count ||
    handler_register_count) {
  fprintf(stderr,"read-only MGT check should reject multicast MAC\n");
  return 1;
 }
 device.enetaddr[0]=0x02;
 mgt_registered=0;
 rc=do_pa220_web(NULL,0,3,mgt_check_argv);
 if(rc!=CMD_RET_FAILURE || eth_init_count || eth_halt_count ||
    handler_register_count) {
  fprintf(stderr,"read-only MGT check should fail closed without side effects\n");
  return 1;
 }
 mgt_registered=1;
 strcpy(device.name,"eth0");
 board_data.bi_memstart=0;
 board_data.bi_memsize=1024ULL*1024ULL*1024ULL;
 global_data_storage.bd=&board_data;
 global_data_storage.cpu_clk=800000000ULL;

 service_argv[0]="pa220"; service_argv[1]="web"; service_argv[2]=NULL;

 /* K2 asset rounds. */
 {
  const struct pa220_fsdata_asset *a=asset_by_uri("/style.css");
  char exp[HTTP_HANDLER_HEADER_CAPACITY];
  u16 exp_len;
  if(!a) { fprintf(stderr,"style.css asset missing\n"); return 1; }
  exp_len=build_expected_header(exp,sizeof(exp),"200 OK",a,1);
  if(run_exchange(
      "GET /style.css HTTP/1.1\r\nHost: h\r\n\r\n","style.css")) return 1;
  if(response_capture_len!=(u32)(exp_len+a->length)||
     memcmp(response_capture,exp,exp_len)||
     memcmp(response_capture+exp_len,a->data,a->length)) {
   fprintf(stderr,"style.css response bytes mismatch (len=%u exp=%u)\n",
           response_capture_len,exp_len+a->length);
   return 1;
  }
 }
 {
  const struct pa220_fsdata_asset *a=asset_by_uri("/");
  char exp[HTTP_HANDLER_HEADER_CAPACITY];
  u16 exp_len;
  if(!a) { fprintf(stderr,"index asset missing\n"); return 1; }
  exp_len=build_expected_header(exp,sizeof(exp),"200 OK",a,1);
  if(run_exchange("GET / HTTP/1.1\r\nHost: h\r\n\r\n","index")) return 1;
  /* 536-byte default MSS: header+body must span several segments
   * (reset_exchange zeroed the counter for this round). */
  if(psh_segments<2) {
   fprintf(stderr,"index response not multi-segment: "
           "psh=%u bytes=%u len=%u\n",
           psh_segments,response_bytes_sent,
           response_capture_len);
   return 1;
  }
  if(response_capture_len!=(u32)(exp_len+a->length)||
     memcmp(response_capture,exp,exp_len)||
     memcmp(response_capture+exp_len,a->data,a->length)) {
   fprintf(stderr,"index response bytes mismatch (len=%u exp=%u)\n",
           response_capture_len,exp_len+a->length);
   return 1;
  }
 }
 {
  const struct pa220_fsdata_asset *a=asset_by_uri("/404.html");
  char exp[HTTP_HANDLER_HEADER_CAPACITY];
  u16 exp_len;
  if(!a) { fprintf(stderr,"404 asset missing\n"); return 1; }
  exp_len=build_expected_header(exp,sizeof(exp),"404 Not Found",a,1);
  if(run_exchange(
      "GET /definitely-missing HTTP/1.1\r\nHost: h\r\n\r\n","404")) return 1;
  if(response_capture_len!=(u32)(exp_len+a->length)||
     memcmp(response_capture,exp,exp_len)||
     memcmp(response_capture+exp_len,a->data,a->length)) {
   fprintf(stderr,"404 response bytes mismatch (len=%u exp=%u)\n",
           response_capture_len,exp_len+a->length);
   return 1;
  }
 }
 {
  const struct pa220_fsdata_asset *a=asset_by_uri("/style.css");
  char exp[HTTP_HANDLER_HEADER_CAPACITY];
  u16 exp_len;
  if(!a) { fprintf(stderr,"style.css asset missing\n"); return 1; }
  exp_len=build_expected_header(exp,sizeof(exp),"200 OK",a,1);
  if(run_exchange("HEAD /style.css HTTP/1.1\r\nHost: h\r\n\r\n","head"))
   return 1;
  if(response_capture_len!=exp_len||memcmp(response_capture,exp,exp_len)) {
   fprintf(stderr,"HEAD response must be header-only (len=%u exp=%u)\n",
           response_capture_len,exp_len);
   return 1;
  }
 }
 /* K3: the real main.js gz (~57KB) streams in dozens of MSS segments;
  * byte-compare the entire header+body capture. */
 {
  const struct pa220_fsdata_asset *a=asset_by_uri("/main.js");
  char exp[HTTP_HANDLER_HEADER_CAPACITY];
  u16 exp_len;
  if(!a) { fprintf(stderr,"main.js asset missing\n"); return 1; }
  exp_len=build_expected_header(exp,sizeof(exp),"200 OK",a,1);
  if(run_exchange("GET /main.js HTTP/1.1\r\nHost: h\r\n\r\n","main.js"))
   return 1;
  if(psh_segments<64) {
   fprintf(stderr,"main.js not multi-segment: psh=%u bytes=%u\n",
           psh_segments,response_bytes_sent);
   return 1;
  }
  if(response_capture_len!=(u32)(exp_len+a->length)||
     memcmp(response_capture,exp,exp_len)||
     memcmp(response_capture+exp_len,a->data,a->length)) {
   fprintf(stderr,"main.js response bytes mismatch (len=%u exp=%u)\n",
           response_capture_len,(u32)(exp_len+a->length));
   return 1;
  }
 }
  /* POST to an asset URI: the dynamic handler owns the method surface
  * and returns 404 for unknown URIs before any method check; assets
  * must never be served for non-GET/HEAD. */
 if(run_exchange("POST /style.css HTTP/1.1\r\nHost: h\r\n\r\n",
                 "post-asset-404"))
  return 1;
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 404 Not Found")||
    contains_bytes(response_capture,response_capture_len,
                   "Content-Encoding: gzip")) {
  fprintf(stderr,"POST to asset URI must yield text 404 without asset\n");
  return 1;
 }
 /* POST to a known dynamic route keeps 405 semantics. */
 if(run_exchange("POST /api/status HTTP/1.1\r\nHost: h\r\n\r\n",
                 "post-api-405"))
  return 1;
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 405 Method Not Allowed")||
    !contains_bytes(response_capture,response_capture_len,
                    "Allow: GET, HEAD")) {
  fprintf(stderr,"dynamic route must keep 405 semantics\n");
  return 1;
 }

 /* K3 dynamic resources: uBootKit-shaped read endpoints. */
 if(run_exchange("GET /version HTTP/1.1\r\nHost: h\r\n\r\n","k3-version"))
  return 1;
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 200 OK")||
    !contains_bytes(response_capture,response_capture_len,
                    "Content-Type: text/plain")||
    !contains_bytes(response_capture,response_capture_len,
                    "U-Boot 2016.11-pa220")) {
  fprintf(stderr,"/version must be 200 text with the U-Boot banner\n");
  return 1;
 }
 if(run_exchange("GET /sysinfo HTTP/1.1\r\nHost: h\r\n\r\n","k3-sysinfo"))
  return 1;
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 200 OK")||
    !contains_bytes(response_capture,response_capture_len,
                    "\"board\":{\"model\":\"Palo Alto Networks PA-220\"")||
    !contains_bytes(response_capture,response_capture_len,
                    "\"uboot_version\":\"U-Boot 2016.11-pa220 (host fixture)\"")) {
  fprintf(stderr,"/sysinfo must carry the board model and banner\n");
  fprintf(stderr,"captured (%u bytes): %.*s\n",
          response_capture_len,
          response_capture_len<400?(int)response_capture_len:400,
          (const char *)response_capture);
  return 1;
 }
 if(run_exchange("GET /network/info HTTP/1.1\r\nHost: h\r\n\r\n",
                 "k3-netinfo"))
  return 1;
 /* The uBootKit network page consumes exactly these keys; values track
  * whatever net state the earlier rounds left behind (never invented). */
 if(!contains_bytes(response_capture,response_capture_len,
                    "\"ipaddr\":")||
    !contains_bytes(response_capture,response_capture_len,
                    "\"netmask\":")||
    !contains_bytes(response_capture,response_capture_len,
                    "\"serverip\":")) {
  fprintf(stderr,"/network/info must carry the uBootKit key set\n");
  return 1;
 }
 if(run_exchange("GET /syslog/poll HTTP/1.1\r\nHost: h\r\n\r\n",
                 "k3-syslog-1"))
  return 1;
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 200 OK")||
    !contains_bytes(response_capture,response_capture_len,
                    "GET /main.js -> 200")) {
  fprintf(stderr,"first syslog poll must deliver the request log\n");
  return 1;
 }
 if(run_exchange("GET /syslog/poll HTTP/1.1\r\nHost: h\r\n\r\n",
                 "k3-syslog-2"))
  return 1;
 /* Incremental semantics: this exchange's own listener-start event is
  * the only new ring content -- the drained request log must NOT repeat. */
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 200 OK")||
    !contains_bytes(response_capture,response_capture_len,
                    "TCP listener ready")||
    contains_bytes(response_capture,response_capture_len,
                   "GET /main.js -> 200")) {
  fprintf(stderr,"second syslog poll must deliver only new events\n");
  return 1;
 }
 /* K8 v25: POST /network/set is routed now; an empty form fails
  * closed as an honest validation error (no values are invented). */
 if(run_exchange("POST /network/set HTTP/1.1\r\nHost: h\r\n\r\n",
                 "k3-netset-empty"))
  return 1;
 if(!contains_bytes(response_capture,response_capture_len,
                    "HTTP/1.1 400 Bad Request")||
    !contains_bytes(response_capture,response_capture_len,
                    "invalid ipaddr")) {
  fprintf(stderr,"POST /network/set with an empty form must fail "
          "closed with invalid ipaddr\n");
  return 1;
 }

 /* Original dynamic round (counter deltas after the asset rounds). */
 if(run_exchange(request_text,"api-board")) return 1;
 if(!contains_bytes(response_capture,response_capture_len,"HTTP/1.1 200 OK")) {
  fprintf(stderr,"HTTP 200 response missing\n"); return 1;
 }
 if(!contains_bytes(response_capture,response_capture_len,"PA-220")) {
  fprintf(stderr,"device response body missing\n"); return 1;
 }
 if(rx_events<=0) { fprintf(stderr,"no polls\n"); return 1; }
 /* A second start with Ctrl-C already pending must not poll at all. */
 {
  unsigned old_rx=rx_events, old_watchdog=watchdog_resets;
  unsigned old_reg=handler_register_count;
  unsigned old_init=eth_init_count, old_halt=eth_halt_count;
  int rc;
  rc=do_pa220_web(NULL,0,2,service_argv);
  if(rc!=0 || rx_events!=old_rx || watchdog_resets!=old_watchdog ||
     rx_handler || handler_register_count!=old_reg+2 ||
     eth_init_count!=old_init+1 || eth_halt_count!=old_halt+2) {
   fprintf(stderr,"immediate stop or repeated foreground cleanup failed\n");
   return 1;
  }
 }
 printf("FOREGROUND HOST: PASS; rx_events=%u outputs=%u response_bytes=%u; "
        "asset streaming (gzip, multi-segment, 404/HEAD/405) verified\n",
        rx_events,output_count,response_bytes_sent);
 return 0;
}
