# P4-7 physical device evidence

This directory holds user-supplied evidence from the isolated PA-220 MGT and
serial-console tests. The P4-7 work status is recorded in
[`../WORK-STATUS.md`](../WORK-STATUS.md).

## Requested DHCP capture

- Intended path: `reports/pa220/P4-7/physical-evidence/p4-7-dhcp.pcapng`
- User reported capturing on Windows Ethernet, interface index 16, Realtek
  PCIe GbE; interface GUID matched the selected Npcap adapter.
- User reported `dumpcap` captured 5 packets with 0 reported drops using
  filter `udp port 67 or udp port 68`.
- Original capture uploaded and decoded: [DHCP capture analysis](DHCP-CAPTURE-ANALYSIS.md).
  The five packets are RELEASE followed by a complete DORA exchange; this was
  captured after explicit stop/start, not during initial automatic startup.
- The rebuilt image's `p4-7-dhcp-cli-fixed.pcapng` records RELEASE plus DORA
  while serial input was reportedly pending; see
  [fixed-image DHCP / CLI analysis](DHCP-CLI-FIXED-ANALYSIS.md).
- Captures can contain MAC addresses, hostnames and other network metadata;
  upload only with the user's knowledge and consent.

## HTTP / serial input comparison

The user uploaded `p4-7-http-cli.pcapng`. See
[HTTP-CLI capture analysis](HTTP-CLI-CAPTURE-ANALYSIS.md). The observed round
had six successful sequential requests and did not reproduce the earlier timeout.

The separate `p4-7-http-activeclose.pcapng` demonstrates a controlled
server-active-close followed by repeated unanswered SYNs and later recovery.
`p4-7-http-activeclose-fixed.pcapng` records a successful immediate connection
on the experimental fix; see [active-close analysis](HTTP-ACTIVE-CLOSE-ANALYSIS.md).

## NetLoop ping and maintenance resume

`p4-7-netloop-ping-fixed.pcapng` records one successful MGT ARP exchange and
ICMP echo request/reply. The user reports the maintenance service banner after
`ping` and a working webpage. See [ping analysis](NETLOOP-PING-FIXED-ANALYSIS.md)
for the temporary RAM setup, scope, and outstanding environment restoration.
