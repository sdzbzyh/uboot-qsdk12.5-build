# P4-7 fixed-image NetLoop ping and maintenance resume

## Evidence and setup

- User-supplied [`p4-7-netloop-ping-fixed.pcapng`](p4-7-netloop-ping-fixed.pcapng), upload commit `8f961acc3508c58874c73a18ec5c977162793ce2`: 840 bytes, SHA-256 `412f15c53a5305c4b0370702263cf464cfd8fee7cb1c59ee4a1b1812874c2c43`. Checkout bytes and GitHub API content at that commit match.
- The user reports testing the experimental RAM image whose PC-side BIN SHA-256 is `8e17b51da5b4400404c1e776cace0a21700a2e782fc3998284dc74a0e94d6d58` on an isolated MGT link. After `pa220 web stop`, `printenv ethact ipaddr netmask ethrotate` showed `ethact=octrgmii0` and the other three variables undefined. The user temporarily set `ipaddr=192.168.1.1`, `netmask=255.255.255.0`, `ethrotate=no`, then started the service.
- Serial output from `ping 192.168.1.100` was `Using octrgmii0 device`, `host 192.168.1.100 is alive`, followed by the RAM-only MGT DHCP service enabled banner. The user reports the webpage can be opened after the ping.
- The user subsequently ran `pa220 web stop`, cleared `ipaddr`, `netmask` and `ethrotate` with `setenv` and checked all four variables: `ethact=octrgmii0`, the other three undefined, matching the pre-test stop snapshot. `pa220 web start` then printed the RAM-only DHCP enabled banner; the user subsequently reported that the webpage was available after this final restart. These are serial/user observations; no persistent environment save was reported.
- Decoded as Ethernet pcapng with `dpkt` 1.9.8. Packet timestamps use the capture PC clock; capture and serial logs are not synchronized independently.

## Captured packets

| Frame | Relative time | Packet |
|---|---:|---|
| 1 | 0 µs | ARP request: `192.168.1.1` (`08:30:6b:e1:be:08`) asks for `192.168.1.100` |
| 2 | 43 µs | ARP reply: `192.168.1.100` (`3c:97:0e:d4:e1:0e`) is at that MAC |
| 3 | 169 µs | ICMP echo request: `192.168.1.1` → `192.168.1.100`, ID 0, sequence 0 |
| 4 | 295 µs | ICMP echo reply: `192.168.1.100` → `192.168.1.1`, ID 0, sequence 0 |

Relative times are from capture timestamps and do not measure whole-command or serial latency. The four frames are consistent with the user-reported successful `ping` on MGT; the source and peer MACs agree with earlier evidence. The serial banner and the user's webpage observation support successful service resumption after this command. This ARP/ICMP capture does not independently record the service pause, the banner or HTTP; the serial and browser observations are user reports.

## Limits

This is one successful ARP and ICMP reply path, not a timeout, Ctrl-C, retry, device-rotation, concurrency or cleanup-failure test. In particular it does not resolve the audited possibility of stale `NetArpWaitPacketIP` on an unanswered ARP timeout. It does not prove general exclusive ownership of shared POW/network resources, other consumers' isolation, or a worst-case CLI latency. No persistent environment or storage write is authorized by this test. P4-7 overall remains under evaluation.
