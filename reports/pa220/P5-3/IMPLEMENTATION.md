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

- P5-2B workflow run: [46229470111](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46229470111), triggering commit `4a96ed43aa84f4542e6da4ef16a3109149c9cc11`.
- Host suite: **33 scenarios, 153 assertions, 0 failures**.
- Pinned Cavium SDK 5.1.0 target object compilation and N32 relocatable link: **PASS**. Artifact: [15296823062](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46229470111/artifacts/15296823062).
- Target stack usage: `http_handler_build` 1424 bytes plus nested `build_response` 288 bytes = **1712 bytes maximum nested handler path**; snapshot provider 32 bytes.
- Target response buffer: 1460 bytes; U-Boot snapshot structure: 184 bytes.
- Latest PA-220 U-Boot integration build: **PASS**, workflow run [46230855000](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46230855000), artifact [15297659006](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46230855000/artifacts/15297659006). Image size 1,404,616 bytes; SHA-256 `80634e53de57b4c999808994de965f19f3cd943bf3836d5f1e57dc0d0feb2696`. The exact binary was downloaded and verified in the working container; it contains the embedded `UBOOTKIT / READ ONLY` dashboard HTML.
- P5-2C Host lifecycle validation also passed on the same commit: run [46229470126](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46229470126).
- P5-1D integrated TCP/IPv4 build/acceptance workflow passed on the same commit: run [46229470131](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46229470131).

## Remaining acceptance

- Physical desktop/mobile browser layout, theme toggle and automatic refresh verification remain pending; procedure: `reports/pa220/P5-3/PHYSICAL-TEST-PLAN.md`.
- Physical verification must use RAM-loaded U-Boot. Do not boot PAN-OS.
- P5-3 is not physically accepted until the user verifies the browser rendering.