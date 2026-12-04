# P4-7 HTTP during serial input: capture analysis

## Provenance

- Original [`p4-7-http-cli.pcapng`](p4-7-http-cli.pcapng), supplied by the user on the current session branch in commit `29169da9c79a1008c5f859ec874502da46e4f176`.
- Size **17,052 bytes**; SHA-256 **`28f7a0910a0f2a732cc4c3350a8a7c0422dcc49d414bec8953005d72c6cd768d`**. The checkout and GitHub API bytes have the same digest.
- Parsed as Ethernet pcapng using `dpkt` 1.9.8. The file contains 85 captured frames: 84 TCP frames in six HTTP connections and one unrelated ARP request. Capture filter and PC observation point limit what can be inferred about unseen traffic or device internals.

## Comparison round

The user reports the first three requests at an empty serial prompt (A), the next three with `help` typed but not submitted (B), then submitting `help`. The recorded PowerShell results were:

| Phase | Client port in capture | HTTP result | User-reported elapsed |
|---|---:|---|---:|
| A | 3015 | 200 | 244 ms |
| A | 3016 | 200 | 104 ms |
| A | 3017 | 200 | 107 ms |
| B | 3025 | 200 | 106 ms |
| B | 3026 | 200 | 109 ms |
| B | 3027 | 200 | 108 ms |

All six captured flows contain a TCP handshake, a `GET /` request, `HTTP/1.1 200 OK`, a complete 1,229-byte response body matching its `Content-Length`, and a FIN/ACK close exchange. In each of these six flows, **the client sent FIN before the server's FIN**; no TCP RST or repeated sequence/payload was observed in these captured flows. The reported timings include application overhead and are not a worst-case latency guarantee. The capture does not by itself verify exactly when serial characters were typed or when the command was submitted; those phases are based on the user's report. After the command, the user reported the automatic-service startup banner; this capture includes no subsequent HTTP request to validate post-command access in this round.

## Significance and remaining failure

This comparison round did **not** reproduce the earlier report of HTTP 200, timeout, HTTP 200 during partial serial input. It supports six successful sequential requests, including three during reported unsubmitted input, but does not explain or eliminate the earlier timeout. In particular, these six client-initiated closes follow the server's CLOSE_WAIT/LAST_ACK path, so this capture does not test the server-active-close/TIME_WAIT hypothesis.

A separate Host characterization (`tests/host/http_lifecycle/test_timewait_slot.c`) uses the production TCP core with mock networking. It confirms that after server-active close reaches TIME_WAIT, that individual core slot ignores a SYN from a distinct source port until expiry; this characterizes the core, not the complete Web dispatcher. There was no capture of the earlier failed request, so this remains only a candidate explanation for that particular failure.

A subsequent controlled active-close device test reproduced the limitation; its separate capture is analyzed in [HTTP active-close capture analysis](HTTP-ACTIVE-CLOSE-ANALYSIS.md). An experimental Web-layer quarantine fix has since been implemented and tested on Host; the earlier capture in this file predates it and does not validate it on device.
