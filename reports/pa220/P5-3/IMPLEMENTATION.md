# PA-220 P5-3 first read-only dashboard

Date: 2026-11-29
Branch: `feature/pa220-ubootkit-web`

## Scope and implementation

- Root `/` renders a self-contained dashboard from the existing read-only U-Boot snapshot: board/type, CPU/clock, uptime, installed DRAM, Ethernet interface/state/IP/MAC.
- Embedded CSS provides a responsive auto-fit card grid, dark default theme and light-theme toggle. Snapshot refreshes automatically every 30 seconds.
- No separate CSS/JS/API requests are issued; the foreground server remains one peer and one request per connection.
- Dynamic board, CPU and interface strings are HTML-escaped. Missing memory/network fields are explicit.
- No new backend route, command execution, environment mutation, upload, install, reboot or persistent-write operation is introduced.
- The original 1460-byte response cap, 1268-byte body workspace and 192-byte header workspace are retained to avoid increasing stack pressure.

## Cloud validation

- P5-2B workflow run: [46228583330](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228583330), triggering commit `095aced588c9766e627de08bc978ab43e3b9811c`.
- Host suite: **33 scenarios, 153 assertions, 0 failures**.
- Pinned Cavium SDK 5.1.0 target object compilation and N32 relocatable link: **PASS**. Artifact: [15297321643](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228583330/artifacts/15297321643).
- Target stack usage: `http_handler_build` 1424 bytes plus nested `build_response` 288 bytes = **1712 bytes maximum nested handler path**; snapshot provider 32 bytes.
- Target response buffer: 1460 bytes; U-Boot snapshot structure: 184 bytes.
- Full PA-220 U-Boot integration build on the preceding production-code commit: **PASS**, workflow run [46228323831](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228323831), artifact [15296691783](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46228323831/artifacts/15296691783). Image size 1,405,256 bytes; SHA-256 `9d86316bc5c2bf7be0ff81c2e01067565cb5c4d15e16db4818a56ab8714b251b`.
- The later compact-response revision retains the original 1460-byte ceiling and is being re-run through Host/target/full integration workflows.

## Remaining acceptance

- Physical desktop/mobile browser layout, theme toggle and automatic refresh verification remain pending.
- Physical verification must use RAM-loaded U-Boot. Do not boot PAN-OS.
- P5-3 is not physically accepted until the user verifies the browser rendering.