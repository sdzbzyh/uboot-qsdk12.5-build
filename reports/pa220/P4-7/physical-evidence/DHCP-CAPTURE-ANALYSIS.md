# P4-7 DHCP release/reacquisition capture analysis

## Evidence and scope

- User-supplied original capture: [`p4-7-dhcp.pcapng`](p4-7-dhcp.pcapng), 2,348 bytes, SHA-256 `a1f20b3c95912cb1d22f39745750dd880c0ae14e7d78dc29db551e2f3a093bc1`. GitHub API bytes and the checked-out file produce the same SHA-256.
- User reports running `ipconfig /release` and `/renew` on the isolated MGT-connected interface; the web page remained accessible after reacquisition. The separate console output of those commands has not been supplied.
- User's Windows preflight identified the DHCP-enabled Realtek interface, ifIndex 16, client `192.168.1.100/24`, DHCP server `192.168.1.1`. Its interface GUID matched the dumpcap adapter selected for this capture. `dumpcap` reported 5 packets and 0 drops.
- Parsed the original pcapng with Python `dpkt` 1.9.8. Link type is Ethernet. Capture timestamps depend on the PC clock and are not treated as independently verified wall-clock time.

## Decoded DHCP frames

| Frame | DHCP message | Transaction ID | Source → destination | Key fields |
|---|---|---|---|---|
| 1 | RELEASE | `0x36cdd81a` | `192.168.1.100:68` → `192.168.1.1:67` | client address `192.168.1.100`, server identifier `192.168.1.1` |
| 2 | DISCOVER | `0x98aa3fdb` | `0.0.0.0:68` → `255.255.255.255:67` | requested address `192.168.1.100` |
| 3 | OFFER | `0x98aa3fdb` | `192.168.1.1:67` → `255.255.255.255:68` | offered address `192.168.1.100`, server identifier `192.168.1.1`, mask `255.255.255.0`, lease 3600 seconds |
| 4 | REQUEST | `0x98aa3fdb` | `0.0.0.0:68` → `255.255.255.255:67` | requested address `192.168.1.100`, server identifier `192.168.1.1` |
| 5 | ACK | `0x98aa3fdb` | `192.168.1.1:67` → `255.255.255.255:68` | assigned address `192.168.1.100`, server identifier `192.168.1.1`, mask `255.255.255.0`, lease 3600 seconds |

Client Ethernet/BOOTP MAC is `3c:97:0e:d4:e1:0e`. The OFFER and ACK Ethernet source is `08:30:6b:e1:be:08`, consistent with the previously observed physical MGT MAC. The four DORA messages share transaction ID and client hardware address, and the OFFER/ACK address and server identifier agree with the REQUEST. Router and DNS options are absent from the OFFER and ACK.

## Conclusions and limits

The capture supports a full DHCP RELEASE followed by DISCOVER/OFFER/REQUEST/ACK on the selected isolated MGT link. Together with the user's report that the web page opened afterwards, it supports one release/reacquisition + HTTP success path. This capture was taken after explicit service stop/start testing; it is not a packet capture of the initial automatic startup. It does not establish simultaneous long-running CLI/web responsiveness, strict resource ownership, foreign-port isolation, bounded poll latency, or correctness in all failure/reconnection scenarios. No storage or environment persistence operation is part of this evidence.
