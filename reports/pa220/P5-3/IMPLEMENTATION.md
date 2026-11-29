# PA-220 P5-3 first read-only dashboard

Date: 2026-11-29
Branch: `feature/pa220-ubootkit-web`

## Scope

Replace the temporary link-list home page with a compact Argon-inspired PA-220 dashboard using only the already verified read-only snapshot fields. Keep the existing five API routes and GET/HEAD allowlist unchanged.

## Implementation

- Root `/` now renders board identity/type, CPU/clock, uptime, installed DRAM and Ethernet interface/state/IP/MAC.
- CSS and the theme/refresh script are embedded in the root response. The browser does not fetch separate assets or issue parallel API requests; this matches the current single-peer, one-request-per-connection HTTP lifecycle.
- Responsive auto-fit cards provide desktop and narrow-screen layouts; dark is default, a light-theme toggle is present, and Refresh reloads the snapshot.
- Dynamic board, CPU and interface strings pass through the existing bounded HTML escaper. Missing memory/network fields are explicit.
- No new backend route, command execution, environment change, upload, install, reboot or persistent-write operation is introduced.
- `HTTP_HANDLER_TX_CAPACITY` is increased from 1460 to 2304 bytes. The body workspace is 2112 bytes; the target stack-usage report is a required acceptance artifact.

## Cloud validation

- P5-2B workflow run: [46228583330](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228583330), triggering commit `095aced588c9766e627de08bc978ab43e3b9811c`.
- Host suite: **33 scenarios, 153 assertions, 0 failures**. Dashboard tests cover root response, read-only label, snapshot fields, responsive CSS, theme/refresh controls, HTML escaping and unavailable values.
- Pinned Cavium SDK 5.1.0 target object compilation and N32 relocatable link: **PASS**. Artifact: [15297321643](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228583330/artifacts/15297321643).
- Target response buffer: 2304 bytes (`0x900`); U-Boot snapshot structure: 184 bytes (`0xb8`).
- Target stack usage: `http_handler_build` frame 2256 bytes plus nested `build_response` frame 288 bytes = **2544 bytes maximum nested handler path**; snapshot provider 32 bytes. Exact `.su` evidence is in `reports/pa220/P5-2B/33-http_handler-stack-usage.su`.
- `http_handler.o` text size: 8228 bytes; linked handler/parser/provider object: 11856 bytes.
- Full PA-220 U-Boot integration build: **PASS**, workflow run [46228323831](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228323831), artifact [15296691783](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228323831/artifacts/15296691783). Image size 1,405,256 bytes; SHA-256 `9d86316bc5c2bf7be0ff81c2e01067565cb5c4d15e16db4818a56ab8714b251b`.
- P5-2C Host lifecycle validation also passed on the same production code commit.

## Remaining acceptance

- Cloud implementation, Host response tests, pinned OCTEON object/N32 validation and full integration build have passed.
- Physical browser layout/interaction verification remains pending. It must use the RAM-loaded U-Boot and must not boot PAN-OS.
- Do not expose any new write/command interface. P5-3 is not physically accepted until the user verifies desktop/mobile rendering and theme/refresh behavior.
