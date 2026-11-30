# P4-7 HTTP active-close timeout: physical capture

## Evidence

- Original [`p4-7-http-activeclose.pcapng`](p4-7-http-activeclose.pcapng), uploaded by the user in commit `1406d7c8b93bd0fb2da05370c0a7c15a2f1a85de`, 6,576 bytes, SHA-256 `830dcd6470fbd79f3658d3856af17552665816bb5e9c02811046eb5130d4b33a`. Checkout bytes and GitHub API bytes produce the same digest.
- User reports a raw HTTP request read through server EOF (1,329 total bytes), an immediate request timing out, and another request after a 65-second wait returning HTTP 200. Capture is TCP/ARP on the isolated PC interface, decoded with `dpkt` 1.9.8.

## Observed packet sequence

1. Client port **3121** connects, requests `/`, and receives HTTP 200. After the last response bytes were acknowledged, the server sends FIN (frame 12). The client ACKs, sends its own FIN, and receives the server ACK (frames 13–15). Thus this connection is server-active-close.
2. Client port **3122** sends a fresh SYN approximately 2.0 seconds after the preceding close. Four SYN transmissions appear over about 7.0 seconds (frames 16–19); no server SYN-ACK is present for this tuple in the capture. The user reports a timeout.
3. After the wait, client port **3139** completes a handshake and HTTP 200 response (frames 22–35). Approximately 77 seconds separate the first close ACK and this successful new SYN in the capture; capture timestamps are PC-clock observations, not independently calibrated elapsed-time guarantees.

## Interpretation

The physical sequence is consistent with the previously characterized core behavior: its only connection slot remains occupied during the 60-second server-side TIME_WAIT. This controlled test directly reproduced the resulting immediate-request failure. It does not prove that the different, earlier intermittent request failure had the same cause, since that earlier failed request was not captured.

A separate experimental code change moves retired TIME_WAIT four-tuples into a bounded Web-layer quarantine so a distinct connection can use the active slot while old-tuple FIN retransmissions are acknowledged. The capture predates that change and **does not validate the fix on hardware**. See `../WORK-STATUS.md` for implementation, host checks, limitations, and target-build status.
