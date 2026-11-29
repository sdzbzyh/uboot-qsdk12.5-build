#!/usr/bin/env python3
"""Exercise the actual admission function embedded in the integration patch.

The upstream net.c is not vendored: build a small harness from patch additions.
This tests the predicate only, not real NetLoop, net_init or Ethernet ownership.
"""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
patch = (root / 'patches/pa220/0007-pa220-network-idle-observation.patch').read_text()
lines = patch.splitlines()
start = lines.index('+int net_pa220_callbacks_idle(void)')
body = []
for line in lines[start:]:
    if line.startswith('+'):
        body.append(line[1:])
    elif line == ' }':
        body.append('}')
        break
    else:
        raise ValueError('unexpected patch layout inside admission function: ' + line)
else:
    raise ValueError('admission function end not found')
assert body[-2:] == ['\treturn 1;', '}']
assert '+extern int net_pa220_callbacks_idle(void);' in lines

source = r'''
#include <stdio.h>
#include <stdlib.h>
typedef void rxhand_f(void);
typedef void tcp_rxhand_f(void);
typedef void thand_f(void);
static void dummy_handler(void) {}
static void foreign_handler(void) {}
static rxhand_f *udp_packet_handler, *arp_packet_handler;
static tcp_rxhand_f *tcp_packet_handler;
static thand_f *timeHandler;
static unsigned NetArpWaitPacketIP;
#ifdef CONFIG_CMD_TFTPPUT
static void (*packet_icmp_handler)(void);
#endif
''' + '\n'.join(body) + r'''
static unsigned checks;
#define CHECK(c) do { checks++; if (!(c)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #c); return 1; \
} } while (0)
int main(void)
{
    CHECK(net_pa220_callbacks_idle()); /* Before first net_init. */
    udp_packet_handler=dummy_handler; arp_packet_handler=dummy_handler;
    CHECK(net_pa220_callbacks_idle()); /* Normal cleared handlers. */
    udp_packet_handler=foreign_handler;
    CHECK(!net_pa220_callbacks_idle() && udp_packet_handler==foreign_handler);
    udp_packet_handler=dummy_handler; arp_packet_handler=foreign_handler;
    CHECK(!net_pa220_callbacks_idle() && arp_packet_handler==foreign_handler);
    arp_packet_handler=dummy_handler; tcp_packet_handler=foreign_handler;
    CHECK(!net_pa220_callbacks_idle() && tcp_packet_handler==foreign_handler);
    tcp_packet_handler=NULL; timeHandler=foreign_handler;
    CHECK(!net_pa220_callbacks_idle() && timeHandler==foreign_handler);
    timeHandler=NULL; NetArpWaitPacketIP=1;
    CHECK(!net_pa220_callbacks_idle() && NetArpWaitPacketIP==1);
    NetArpWaitPacketIP=0;
#ifdef CONFIG_CMD_TFTPPUT
    packet_icmp_handler=foreign_handler;
    CHECK(!net_pa220_callbacks_idle() && packet_icmp_handler==foreign_handler);
    packet_icmp_handler=NULL;
#endif
    CHECK(net_pa220_callbacks_idle());
    printf("network callback/ARP admission: %u checks, 0 failures\n", checks);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='pa220-net-idle-') as d:
    c = Path(d) / 'test.c'
    c.write_text(source)
    for config in (False, True):
        exe = str(Path(d) / ('test-icmp' if config else 'test'))
        cmd = [os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror']
        if config:
            cmd.append('-DCONFIG_CMD_TFTPPUT')
        subprocess.run(cmd + [str(c), '-o', exe], check=True)
        subprocess.run([exe], check=True)
