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

A separate experimental code change moves retired TIME_WAIT four-tuples into a bounded Web-layer quarantine so a distinct connection can use the active slot while old-tuple FIN retransmissions are acknowledged. The original capture predates that change. The user subsequently uploaded a post-fix capture described below.

## Post-fix physical comparison

- The user reports running the rebuilt RAM image whose PC-side BIN SHA-256 was `8e17b51da5b4400404c1e776cace0a21700a2e782fc3998284dc74a0e94d6d58`, and reports the initial server-closed request received 1,327 bytes, followed by immediate HTTP 200 and another HTTP 200 after 65 seconds.
- Original [`p4-7-http-activeclose-fixed.pcapng`](p4-7-http-activeclose-fixed.pcapng), uploaded in commit `16229088d50e7f36ef80f4c8ca59721abf0ee0b0`, is 8,916 bytes; SHA-256 `00c2fedb78b5a7a7b65762b8ce996bc0133678243bb103916f6a2ac2ca73895d`. GitHub API bytes and checkout bytes match. Decoded using `dpkt` 1.9.8.
- First flow, client port **5748**, returns HTTP 200 with a complete 1,227-byte body matching Content-Length; the server sends FIN first (frame 14), followed by client ACK, client FIN, and server ACK (frames 15–17). The 1,327-byte user count includes the HTTP header and body.
- About **1.60 seconds** after the final ACK, a new SYN from client port **5750** (frame 18) receives SYN-ACK (frame 19) and the connection returns HTTP 200 with the complete 1,227-byte body. The later port **5765** also completes HTTP 200 after the wait. The capture has 43 TCP packets in these three flows and two ARP packets; timestamps are PC-clock observations.

This post-fix capture supports one successful new connection before the original 60-second TIME_WAIT expires, contrasting with the earlier unanswered SYNs, and a later successful connection. It does not prove that all conditions or the earlier unrecorded intermittent timeout are resolved. Old-tuple duplicate FIN, MAC mismatch, table-full behavior, and timer wrap were tested only by Host fixtures; shared POW ownership, bounded CLI latency, multiple live clients, and all failure/restart paths remain unproven on hardware. See `../WORK-STATUS.md` for scope and build evidence.
