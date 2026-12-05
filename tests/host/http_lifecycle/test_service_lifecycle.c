/* Exercise the actual, still foreground-only lifecycle with controlled mocks. */
#include "../../../u-boot/common/cmd_pa220_web.c"

/* K7.5: host stub for the POST /reboot reset path (this harness includes
 * cmd_pa220_web.c directly, so it cannot share the foreground stub). */
int do_reset_stub_count;
int do_reset(cmd_tbl_t *cmdtp, int flag, int argc, char * const argv[])
{
 (void)cmdtp; (void)flag; (void)argc; (void)argv;
 do_reset_stub_count++;
 return 0;
}
#include <stdio.h>

static unsigned checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
 fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); } } while (0)

struct env_entry { const char *name; char value[80]; int present; };
static struct env_entry envs[] = {{"ethact", "", 0}, {"ipaddr", "", 0},
                                  {"netmask", "", 0}, {"ethrotate", "", 0}};
static const char *fail_env_name;
static int fail_env_once, fail_env_mutates, fail_restore_on_ctrlc;
static unsigned env_writes, init_calls, halt_calls, rx_calls, watchdog_calls;
static unsigned tcp_sets, udp_sets, unprotected_init, net_init_calls, select_calls;
static int fail_eth_init, registered = 1, force_other_device, invalidate_mac;
static int mock_first_net_init;
static int repopulate_ethact, normalize_invalid_ethact, callbacks_busy;
static struct eth_device device = { "octrgmii0", {2, 1, 2, 3, 4, 5}, 0 };
static struct eth_device other = { "eth-other", {2, 6, 7, 8, 9, 10}, 0 };
static struct eth_device *current_device = &device;
static struct bd_info bd;
static struct global_data gd_storage;
struct global_data *gd = &gd_storage;
static struct stdio_dev serial_dev = { "serial" }, nc_dev = { "nc" };
struct stdio_dev *stdio_devices[MAX_FILES];
#ifdef CONFIG_CONSOLE_MUX
static struct stdio_dev *console_entries[MAX_FILES][2];
struct stdio_dev **console_devices[MAX_FILES];
int cd_count[MAX_FILES];
#endif
IPaddr_t NetOurIP, NetOurSubnetMask;
/* /version source banner (http_handler_uboot.c reads this). */
const char version_string[] = "U-Boot 2016.11-pa220 (host fixture)";
/* K7.5(B): host fixture keeps the legacy /sysinfo schema (no storage
 * snapshot).  Device builds get the real one from net/pa220_storage_uboot.c. */
void http_handler_storage_fill(struct http_handler_storage *storage)
{
 (void)storage;
}
static uchar packet[PKTSIZE];
uchar *NetTxPacket = packet;
uchar NetBcastAddr[6] = {255,255,255,255,255,255};
static void (*tcp_handler)(const uchar *, unsigned, IPaddr_t, IPaddr_t,
                           const uchar [6]);
static rxhand_f *udp_handler;

static struct env_entry *entry(const char *name)
{
 unsigned i;
 for (i=0; i<ARRAY_SIZE(envs); i++)
  if (!strcmp(name, envs[i].name)) return &envs[i];
 return NULL;
}
char *pa220_host_getenv(const char *name)
{
 struct env_entry *e=entry(name);
 return e && e->present ? e->value : NULL;
}
int pa220_host_setenv(const char *name, const char *value)
{
 struct env_entry *e=entry(name);
 env_writes++;
 if (fail_env_once && fail_env_name && !strcmp(name, fail_env_name)) {
  fail_env_once=0;
  if (fail_env_mutates && e && value && strlen(value)<sizeof(e->value)) {
   strcpy(e->value,value); e->present=1;
  }
  return 1;
 }
 if (!e) return 1;
 if (!value) { if (!e->present) return 1; e->present=0; return 0; }
 if (strlen(value)>=sizeof(e->value)) return 1;
 strcpy(e->value,value); e->present=1;
 return 0;
}
int pa220_host_saveenv(void) { return 0; }
char *pa220_host_getenv_default(const char *name)
{ (void)name; return NULL; }
static void set_initial(const char *name,const char *value)
{
 struct env_entry *e=entry(name);
 if (!e || (value && strlen(value)>=sizeof(e->value))) {
  fprintf(stderr,"invalid fixture environment value\n");
  abort();
 }
 if (value) { strcpy(e->value,value); e->present=1; }
 else e->present=0;
}
void pa220_host_watchdog_reset(void) { watchdog_calls++; }
int net_pa220_callbacks_idle(void)
{ return !callbacks_busy && !tcp_handler && !udp_handler; }
void net_init(void)
{
 net_init_calls++;
 if (mock_first_net_init) {
  /* The fixed U-Boot net_init() first call clears callbacks and ARP. */
  mock_first_net_init=0; udp_handler=NULL; tcp_handler=NULL;
 }
 NetOurIP=pa220_host_getenv("ipaddr") ? 0xc0a80101U : 0;
 NetOurSubnetMask=pa220_host_getenv("netmask") ? 0xffffff00U : 0;
}
void eth_halt(void) { halt_calls++; }
void eth_set_current(void)
{
 const char *act=pa220_host_getenv("ethact");
 select_calls++;
 if ((repopulate_ethact && !act) ||
     (normalize_invalid_ethact && act && strcmp(act,"octrgmii0") &&
      strcmp(act,"eth-old") && strcmp(act,"eth-other")))
  (void)pa220_host_setenv("ethact", current_device->name);
}
struct eth_device *eth_get_dev(void) { return current_device; }
struct eth_device *eth_get_dev_by_name(const char *name)
{ return registered && !strcmp(name,"octrgmii0") ? &device : NULL; }
int eth_init(struct bd_info *b)
{
 (void)b; init_calls++;
 if (!pa220_host_getenv("ethrotate") ||
     strcmp(pa220_host_getenv("ethrotate"),"no")) unprotected_init++;
 if (fail_eth_init) return -1;
 if (force_other_device) {
  current_device=&other;
  set_initial("ethact",other.name); /* Simulate eth_current_changed(). */
 }
 if (invalidate_mac) device.enetaddr[0]=1;
 return 0;
}
void eth_rx(void) { rx_calls++; }
/* v33: rx_queue frames are "received" before the queue reports empty;
 * rx_flood makes every call report a frame (budget test). */
static int rx_queue, rx_flood;
int pa220_octeon_mgt_rx(void)
{
 rx_calls++;
 if (rx_flood) return 60;
 if (rx_queue > 0) { rx_queue--; return 60; }
 return 0;
}
u32 get_timer(u32 base) { (void)base; return 100; }
int ctrlc(void)
{
 if (fail_restore_on_ctrlc) {
  fail_env_name="ethact"; fail_env_once=1; fail_restore_on_ctrlc=0;
 }
 return 1;
}
void net_set_tcp_handler(void (*f)(const uchar *, unsigned, IPaddr_t,
                                   IPaddr_t, const uchar [6]))
{ tcp_handler=f; tcp_sets++; }
rxhand_f *net_get_udp_handler(void) { return udp_handler; }
void net_set_udp_handler(rxhand_f *f) { udp_handler=f; udp_sets++; }
int NetSetEther(uchar *pkt, uchar *ether, uint prot)
{ (void)pkt; (void)ether; (void)prot; return 14; }
int NetSendUDPPacket(uchar *ether, IPaddr_t dest, int dport, int sport, int len)
{ (void)ether; (void)dest; (void)dport; (void)sport; (void)len; return 0; }
void tcp_ipv4_tx_clear(struct tcp_ipv4_tx_peer *p) { memset(p,0,sizeof(*p)); }
int tcp_ipv4_tx_learn_peer(struct tcp_ipv4_tx_peer *p,const u8 ip[4],const u8 mac[6])
{ (void)p; (void)ip; (void)mac; return -1; }
int tcp_ipv4_tx_peer_matches(const struct tcp_ipv4_tx_peer *p,const u8 ip[4],const u8 mac[6])
{ (void)p; (void)ip; (void)mac; return 0; }
int tcp_ipv4_tx_emit(void *p,const u8 src[4],const u8 dst[4],const u8 *s,u16 len)
{ (void)p; (void)src; (void)dst; (void)s; (void)len; return 0; }
static void old_udp(uchar *p,unsigned d,IPaddr_t s,unsigned sport,unsigned n)
{ (void)p; (void)d; (void)s; (void)sport; (void)n; }
static void old_tcp(const uchar *p,unsigned n,IPaddr_t s,IPaddr_t d,const uchar m[6])
{ (void)p; (void)n; (void)s; (void)d; (void)m; }

static void maintenance_fixture_reset(void)
{
 unsigned i;
 /* Fixture-only reset models a reboot, not a production recovery API. */
 memset(&pa220_maintenance,0,sizeof(pa220_maintenance));
 for (i=0; i<MAX_FILES; i++) {
  stdio_devices[i]=&serial_dev;
#ifdef CONFIG_CONSOLE_MUX
  console_devices[i]=console_entries[i];
  console_entries[i][0]=&serial_dev;
  console_entries[i][1]=NULL;
  cd_count[i]=1;
#endif
 }
 set_initial("ethact","eth-old");
 set_initial("ipaddr",NULL); set_initial("netmask",NULL);
 set_initial("ethrotate",NULL);
 current_device=&device; device.enetaddr[0]=2; udp_handler=NULL;
 tcp_handler=NULL; callbacks_busy=0;
 fail_env_once=0; fail_env_mutates=0; fail_eth_init=0;
}

static void test_maintenance_controller(void)
{
 unsigned before, old_init, i;
 /* All actual console routes must be serial; do not trust just the env. */
 for (i=0; i<MAX_FILES; i++) {
  maintenance_fixture_reset();
#ifdef CONFIG_CONSOLE_MUX
  console_entries[i][0]=&nc_dev;
#else
  stdio_devices[i]=&nc_dev;
#endif
  before=env_writes; old_init=halt_calls;
  CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE);
  CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
  CHECK(env_writes==before && halt_calls==old_init);
 }
 maintenance_fixture_reset();
#ifdef CONFIG_CONSOLE_MUX
 cd_count[0]=2; console_entries[0][1]=&nc_dev;
 CHECK(!pa220_maintenance_serial_console_only());
 cd_count[0]=1; console_devices[0]=NULL;
 CHECK(!pa220_maintenance_serial_console_only());
#else
 stdio_devices[0]=NULL;
 CHECK(!pa220_maintenance_serial_console_only());
#endif
 maintenance_fixture_reset();
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_OFF);
 before=rx_calls; pa220_maintenance_poll();
 CHECK(rx_calls==before);
 CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 before=rx_calls; pa220_maintenance_poll();
 CHECK(rx_calls==before+1);
 /* v33: queued frames are drained in one idle call (and counted, so the
  * CLI hook skips its 1 ms sleep); an empty queue returns 0; a flood is
  * bounded by the per-call budget. */
 rx_queue=5; before=rx_calls;
 CHECK(pa220_maintenance_poll()==5 && rx_calls==before+6 && !rx_queue);
 before=rx_calls;
 CHECK(pa220_maintenance_poll()==0 && rx_calls==before+1);
 rx_flood=1; before=rx_calls;
 CHECK(pa220_maintenance_poll()==PA220_WEB_POLL_BUDGET &&
       rx_calls==before+PA220_WEB_POLL_BUDGET);
 rx_flood=0;
 old_init=init_calls;
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS && init_calls==old_init);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_PAUSED);
 CHECK(!tcp_handler && !udp_handler);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 before=rx_calls; pa220_maintenance_poll();
 CHECK(rx_calls==before);
 /* Changes made by a command while paused become the next snapshot. */
 set_initial("ipaddr","192.168.1.25");
 set_initial("netmask","255.255.255.0");
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS && init_calls==old_init);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_PAUSED);
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS && init_calls==old_init+1);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_OFF);
 CHECK(!strcmp(pa220_host_getenv("ipaddr"),"192.168.1.25"));

 /* Disable during a command must not cause an implicit restart. */
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);
 old_init=init_calls;
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS && init_calls==old_init);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_OFF);
 /* Explicit enable during a command is deferred to the outermost end. */
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS && init_calls==old_init);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_PAUSED);
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS && init_calls==old_init+1);
 CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);

 /* v31: a command run by the web terminal from inside a request handler
  * must not stop/restart the service (that killed the reply). */
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 old_init=init_calls;
 pa220_web_webterm_inline=1;
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 CHECK(tcp_handler!=NULL);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS && init_calls==old_init);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 CHECK(pa220_maintenance.command_depth==0);
 pa220_web_webterm_inline=0;
 before=rx_calls; pa220_maintenance_poll();
 CHECK(rx_calls==before+1);
 CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);

 /* Cleanup failure latches fault; nested exit cannot restart the service. */
 maintenance_fixture_reset();
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 fail_env_name="ethact"; fail_env_once=1;
 CHECK(pa220_maintenance_command_begin()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(pa220_maintenance.command_depth==0);
 old_init=init_calls; before=rx_calls;
 CHECK(pa220_maintenance_command_begin()==CMD_RET_FAILURE &&
       pa220_maintenance.command_depth==0);
 CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE);
 pa220_maintenance_poll();
 CHECK(init_calls==old_init && rx_calls==before && !tcp_handler && !udp_handler);

 /* A failed explicit disable is sticky too, rather than a retryable stop. */
 maintenance_fixture_reset();
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 fail_env_name="ethact"; fail_env_once=1;
 CHECK(pa220_maintenance_disable()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 old_init=init_calls;
 CHECK(pa220_maintenance_disable()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE && init_calls==old_init);

 /* Refuse busy callbacks before any startup, environment write or halt. */
 maintenance_fixture_reset(); udp_handler=old_udp;
 before=env_writes; old_init=halt_calls;
 CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(env_writes==before && halt_calls==old_init && udp_handler==old_udp);
 udp_handler=NULL;
 CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE);

 /* Check again after a command, not only on initial start. */
 maintenance_fixture_reset();
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 callbacks_busy=1; before=env_writes; old_init=init_calls;
 CHECK(pa220_maintenance_command_end()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(env_writes==before && init_calls==old_init && !tcp_handler);

 /* A failed startup with complete rollback leaves the CLI usable, but
  * does not silently restart the maintenance service. */
 maintenance_fixture_reset(); fail_eth_init=1;
 CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(!pa220_maintenance.unsafe_cleanup);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS);
 before=rx_calls; pa220_maintenance_poll(); CHECK(rx_calls==before);
 maintenance_fixture_reset();
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
 fail_eth_init=1;
 CHECK(pa220_maintenance_command_end()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(!tcp_handler && !udp_handler);

 /* Unbalanced exit and counter overflow also fail closed. */
 maintenance_fixture_reset();
 CHECK(pa220_maintenance_enable()==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_command_end()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED && !tcp_handler);
 maintenance_fixture_reset();
 pa220_maintenance.command_depth=~0U;
 CHECK(pa220_maintenance_command_begin()==CMD_RET_FAILURE);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);

 /* CLI entry starts the service; command-based stop cancels resume and
  * start is deferred until command end.  Status never starts networking. */
 {
  char *status[]={"pa220","web","status"};
  char *start[]={"pa220","web","start"};
  char *stop[]={"pa220","web","stop"};
  maintenance_fixture_reset();
  CHECK(do_pa220_web(NULL,0,3,start)==CMD_RET_FAILURE);
  pa220_maintenance_enter_cli();
  CHECK(pa220_maintenance_in_cli());
  CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
  CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
  CHECK(do_pa220_web(NULL,0,3,status)==CMD_RET_SUCCESS);
  CHECK(do_pa220_web(NULL,0,3,stop)==CMD_RET_SUCCESS);
  CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS);
  CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_OFF);
  CHECK(pa220_maintenance_command_begin()==CMD_RET_SUCCESS);
  old_init=init_calls;
  CHECK(do_pa220_web(NULL,0,3,start)==CMD_RET_SUCCESS && init_calls==old_init);
  CHECK(pa220_maintenance_command_end()==CMD_RET_SUCCESS);
  CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
  CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);
 }

 /* Do not take over a separate foreground service. */
 maintenance_fixture_reset();
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_enable()==CMD_RET_FAILURE);
 CHECK(pa220_web_runtime.active && tcp_handler==pa220_web_tcp_rx);
 CHECK(pa220_web_stop()==CMD_RET_SUCCESS);
}

int main(void)
{
 unsigned before;
 gd->bd=&bd;
 set_initial("ethact","eth-old");
 set_initial("ipaddr",NULL);
 set_initial("netmask",NULL);
 udp_handler=old_udp;

 /* MGT absence and oversized snapshots must fail without changing globals. */
 registered=0; before=env_writes;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 CHECK(env_writes==before && udp_handler==old_udp && !tcp_sets);
 registered=1;
 set_initial("ipaddr","1234567890123456"); before=env_writes;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 CHECK(env_writes==before && !strcmp(pa220_host_getenv("ethact"),"eth-old"));
 set_initial("ipaddr",NULL);

 /* Each failed environment write must roll back any earlier writes. */
 {
  const char *names[] = {"ethrotate", "ethact", "ipaddr", "netmask"};
  unsigned i, mutates;
  for (i=0; i<ARRAY_SIZE(names); i++) {
   for (mutates=0; mutates<2; mutates++) {
    unsigned before_net=net_init_calls, before_select=select_calls;
    fail_env_name=names[i]; fail_env_once=1; fail_env_mutates=mutates;
    tcp_handler=old_tcp; udp_handler=old_udp; before=tcp_sets;
    mock_first_net_init=1;
    CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
    CHECK(net_init_calls==before_net && select_calls==before_select);
    CHECK(mock_first_net_init==1);
    CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-old"));
    CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));
    CHECK(!pa220_host_getenv("ethrotate"));
    CHECK(tcp_handler==old_tcp && tcp_sets==before && udp_handler==old_udp);
    mock_first_net_init=0; fail_env_mutates=0;
   }
  }
 }

 /* A registered multicast MAC must not acquire a TCP/UDP handler. */
 device.enetaddr[0]=1; before=tcp_sets;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 CHECK(tcp_sets==before && tcp_handler==old_tcp && udp_handler==old_udp);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-old"));
 CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));
 device.enetaddr[0]=2;

 /* Failed Ethernet init must halt it and preserve handlers and environment. */
 fail_eth_init=1; before=halt_calls;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 CHECK(halt_calls==before+2 && tcp_handler==old_tcp && udp_handler==old_udp);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-old"));
 CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));
 fail_eth_init=0;

 /* Reject unexpected device/MAC changes made inside eth_init(). */
 force_other_device=1; before=tcp_sets;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 CHECK(tcp_sets==before && tcp_handler==old_tcp && udp_handler==old_udp);
 CHECK(!pa220_host_getenv("ethrotate"));
 CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-other"));
 force_other_device=0; current_device=&device;
 set_initial("ethact","eth-old");
 invalidate_mac=1; before=tcp_sets;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 CHECK(tcp_sets==before && tcp_handler==old_tcp && udp_handler==old_udp);
 CHECK(!pa220_host_getenv("ethrotate"));
 invalidate_mac=0; device.enetaddr[0]=2;

 /* Success, guarded double start, poll and idempotent stop. */
 tcp_handler=NULL;
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 CHECK(pa220_web_runtime.active && pa220_web_dhcpd_enabled);
 CHECK(udp_handler==pa220_web_dhcpd_udp_rx && tcp_handler==pa220_web_tcp_rx);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"octrgmii0"));
 CHECK(!strcmp(pa220_host_getenv("ethrotate"),"no"));
 CHECK(unprotected_init==0);
 before=init_calls;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE && init_calls==before);
 before=rx_calls; pa220_web_poll_once(0);
 CHECK(rx_calls==before+1 && watchdog_calls==1);
 pa220_web_stop();
 CHECK(!pa220_web_runtime.active && !pa220_web_dhcpd_enabled);
 CHECK(!tcp_handler && udp_handler==old_udp);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-old"));
 CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));
 CHECK(!pa220_host_getenv("ethrotate"));
 before=env_writes; pa220_web_stop();
 CHECK(env_writes==before && udp_handler==old_udp && !tcp_handler);

 /* Existing network configuration is preserved on a complete lifecycle. */
 set_initial("ipaddr","192.168.1.1");
 set_initial("netmask","255.255.255.0");
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 pa220_web_stop();
 CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-old"));
 CHECK(!strcmp(pa220_host_getenv("ipaddr"),"192.168.1.1"));
 CHECK(!strcmp(pa220_host_getenv("netmask"),"255.255.255.0"));
 CHECK(udp_handler==old_udp && !tcp_handler);

 /* Preserve both an existing rotation policy and the already-disabled case. */
 set_initial("ethrotate","yes");
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 CHECK(!strcmp(pa220_host_getenv("ethrotate"),"no"));
 CHECK(pa220_web_stop()==CMD_RET_SUCCESS);
 CHECK(!strcmp(pa220_host_getenv("ethrotate"),"yes"));
 set_initial("ethrotate","no");
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 CHECK(pa220_web_stop()==CMD_RET_SUCCESS);
 CHECK(!strcmp(pa220_host_getenv("ethrotate"),"no"));
 set_initial("ethrotate",NULL);

 /* A failed restore is reported but must not skip the remaining cleanup. */
 set_initial("ipaddr",NULL); set_initial("netmask",NULL);
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 fail_env_name="ethact"; fail_env_once=1;
 CHECK(pa220_web_stop()==CMD_RET_FAILURE);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"octrgmii0"));
 CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));
 CHECK(udp_handler==old_udp && !tcp_handler && !pa220_web_runtime.active);

 /* Failed setter that changed a value still rolls back the owned value. */
 set_initial("ethact","eth-old");
 fail_env_name="ipaddr"; fail_env_once=1; fail_env_mutates=1;
 CHECK(pa220_web_start(1)==CMD_RET_FAILURE);
 fail_env_mutates=0;
 CHECK(!strcmp(pa220_host_getenv("ethact"),"eth-old"));
 CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));

 /* A changed owned value is a conflict, never overwrite it. */
 {
  const char *names[]={"ethact", "ipaddr", "netmask", "ethrotate"};
  const char *values[]={"eth-other", "192.168.42.1", "255.255.0.0", "yes"};
  unsigned i;
  for (i=0; i<ARRAY_SIZE(names); i++) {
   set_initial("ethact","eth-old");
   set_initial("ipaddr",NULL); set_initial("netmask",NULL);
   set_initial("ethrotate",NULL);
   CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
   set_initial(names[i],values[i]);
   CHECK(pa220_web_stop()==CMD_RET_FAILURE);
   CHECK(!strcmp(pa220_host_getenv(names[i]),values[i]));
   CHECK(udp_handler==old_udp && !tcp_handler);
  }
 }
 /* Never let eth_set_current() normalize an externally changed ethact. */
 set_initial("ethact","eth-old");
 set_initial("ipaddr",NULL); set_initial("netmask",NULL);
 set_initial("ethrotate",NULL);
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 set_initial("ethact","not-registered");
 normalize_invalid_ethact=1; before=select_calls;
 CHECK(pa220_web_stop()==CMD_RET_FAILURE);
 CHECK(select_calls==before);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"not-registered"));
 normalize_invalid_ethact=0;

 /* The same safeguard applies when ethact was not modified at startup. */
 set_initial("ethact","octrgmii0");
 set_initial("ipaddr",NULL); set_initial("netmask",NULL);
 set_initial("ethrotate",NULL);
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 set_initial("ethact","not-registered");
 normalize_invalid_ethact=1; before=select_calls;
 CHECK(pa220_web_stop()==CMD_RET_FAILURE);
 CHECK(select_calls==before);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"not-registered"));
 normalize_invalid_ethact=0;

 /* An input value not modified by the service must remain user-owned. */
 set_initial("ethact","eth-old");
 set_initial("ipaddr","192.168.1.1");
 set_initial("netmask","255.255.255.0");
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 set_initial("ipaddr","192.168.2.2");
 CHECK(pa220_web_stop()==CMD_RET_SUCCESS);
 CHECK(!strcmp(pa220_host_getenv("ipaddr"),"192.168.2.2"));

 /* A stack that repopulates an absent ethact cannot claim restoration. */
 set_initial("ethact",NULL); set_initial("ipaddr",NULL);
 set_initial("netmask",NULL); set_initial("ethrotate",NULL);
 CHECK(pa220_web_start(1)==CMD_RET_SUCCESS);
 repopulate_ethact=1;
 CHECK(pa220_web_stop()==CMD_RET_FAILURE);
 CHECK(!strcmp(pa220_host_getenv("ethact"),"octrgmii0"));
 repopulate_ethact=0;

 /* The foreground command must not report success after cleanup failure. */
 {
  char *argv[]={"pa220","web","dhcpd"};
  set_initial("ethact","eth-old");
  set_initial("ipaddr",NULL); set_initial("netmask",NULL);
  fail_restore_on_ctrlc=1;
  CHECK(do_pa220_web(NULL,0,3,argv)==CMD_RET_FAILURE);
  CHECK(!strcmp(pa220_host_getenv("ethact"),"octrgmii0"));
  CHECK(!pa220_host_getenv("ipaddr") && !pa220_host_getenv("netmask"));
 }
 test_maintenance_controller();
 printf("FOREGROUND SERVICE AND P4-7 CONTROLLER: %u checks, %u failures\n",checks,failures);
 return failures ? 1 : 0;
}
