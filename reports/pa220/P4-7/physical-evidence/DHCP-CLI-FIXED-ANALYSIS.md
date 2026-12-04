# P4-7 fixed-image DHCP while serial input is pending

## Evidence and scope

- User-supplied [`p4-7-dhcp-cli-fixed.pcapng`](p4-7-dhcp-cli-fixed.pcapng), uploaded in commit `eaf51f64a62de50424b2f7ba5b0f4729b9d4f7bd`; 2,348 bytes, SHA-256 `c2294c17efcc4b6ed3ad0e6bda87c2cabaa65f837b59eb9e844fe0e130f2a685`. Checkout and GitHub API bytes have the same digest.
- The user reports testing the rebuilt RAM image whose PC-side BIN SHA-256 was `8e17b51da5b4400404c1e776cace0a21700a2e782fc3998284dc74a0e94d6d58`; with `help` typed but not submitted, the PC released and renewed on the isolated MGT interface. The user reports the PC obtained `192.168.1.100` and the web page opened both before and after executing `help`; the command then printed the maintenance DHCP startup banner.
- Capture filter was UDP ports 67/68 on the isolated PC interface. Parsed as Ethernet pcapng with `dpkt` 1.9.8. PC clock timestamps and the serial-input ordering come from the capture and the user's report, respectively; there is no synchronized serial capture in this file.

## DHCP packets

| Frame | Type | Transaction ID | Details |
|---|---|---|---|
| 1 | RELEASE | `0xc7e2eeaa` | client `192.168.1.100` → server `192.168.1.1` |
| 2 | DISCOVER | `0xae776309` | requests `192.168.1.100` |
| 3 | OFFER | `0xae776309` | `192.168.1.1` offers `192.168.1.100`, mask `255.255.255.0`, lease 3600 s |
| 4 | REQUEST | `0xae776309` | requests `192.168.1.100`, server identifier `192.168.1.1` |
| 5 | ACK | `0xae776309` | `192.168.1.1` assigns `192.168.1.100`, mask `255.255.255.0`, lease 3600 s |

The DORA packets use client MAC `3c:97:0e:d4:e1:0e`; the OFFER/ACK source MAC is `08:30:6b:e1:be:08`, consistent with prior MGT evidence. This is a release plus complete DORA, not just a cached lease. The PC and server observations agree on address and server identifier.

## Limits

The capture supports one fresh DHCP exchange while serial input was reportedly pending, and the user reports HTTP availability and command-end resume. It is not an HTTP capture and does not prove a latency bound, more than one active TCP client, all error paths, cold-start DORA on the fixed image, isolation against other hardware consumers or shared POW ownership. The earlier uncaptured intermittent HTTP timeout remains unexplained; the controlled active-close problem has its own separate before/after capture.
