#ifndef PA220_HOST_NET_H
#define PA220_HOST_NET_H
#include <common.h>
typedef u32 IPaddr_t;
typedef void rxhand_f(uchar *pkt, unsigned dport, IPaddr_t sip, unsigned sport, unsigned len);
struct bd_info;
struct eth_device {
 char name[16];
 u8 enetaddr[6];
 int state;
};
#define ETH_STATE_ACTIVE 2
#define ETH_STATE_PASSIVE 1
extern IPaddr_t NetOurIP;
extern IPaddr_t NetOurSubnetMask;
extern uchar *NetTxPacket;
extern uchar NetBcastAddr[6];
#define PKTSIZE 1518
#define IP_UDP_HDR_SIZE 28
#define PROT_IP 0x0800
void net_init(void);
int net_pa220_callbacks_idle(void);
void eth_halt(void);
void eth_set_current(void);
struct eth_device *eth_get_dev(void);
struct eth_device *eth_get_dev_by_name(const char *name);
int NetSetEther(uchar *pkt, uchar *ether, uint prot);
int NetSendUDPPacket(uchar *ether, IPaddr_t dest, int dport, int sport, int payload_len);
rxhand_f *net_get_udp_handler(void);
void net_set_udp_handler(rxhand_f *handler);
int eth_init(struct bd_info *bd);
void eth_rx(void);
void net_set_tcp_handler(void (*handler)(const uchar *, unsigned,
 IPaddr_t, IPaddr_t, const uchar [6]));
int ctrlc(void);
u32 get_timer(u32 base);
#endif
