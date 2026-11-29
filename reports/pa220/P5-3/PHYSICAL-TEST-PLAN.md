# PA-220 P5-3 browser dashboard physical test plan

Date: 2026-11-29
Scope: RAM-only verification of the embedded read-only dashboard. This is not a new HTTP/TCP protocol acceptance round; P5-2C already has physical HTTP/TCP evidence.

## Exact build under test

- Artifact: [P5-2C full build 15297659006](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46230855000/artifacts/15297659006)
- Binary: `u-boot-octeon_pa220.bin`
- Size: 1,404,616 bytes
- SHA-256: `80634e53de57b4c999808994de965f19f3cd943bf3836d5f1e57dc0d0feb2696`
- The binary was extracted and hashed locally; embedded string `UBOOTKIT / READ ONLY` was verified.
- This is a PA-220 Stage-3 image for RAM execution through the OEM Kingfisher path. **Do not flash it to SPI/eMMC.**

## Safety and preconditions

1. Do not boot PAN-OS. This test is entirely RAM-resident.
2. Confirm the current serial prompt before issuing commands. Do not interrupt an active foreground service or issue another `go` if the custom U-Boot is already running.
3. Use the already verified isolated wired link: Windows TFTP/HTTP peer `192.168.2.10/24`; PA-220 test address `192.168.2.2/24`; interface `octrgmii0`. Reconfirm link and current environment.
4. Place the exact binary in the Windows TFTP root as `u-boot-octeon_pa220.bin`.
5. No `saveenv`, reset, SPI/eMMC/NAND write, erase, update, Factory Reset, Bootstrap or original Linux boot command is part of this test.

## Phase A — only if the current prompt is Kingfisher RAM

At `Kingfisher(ram) (mp)#` (or the corresponding Kingfisher RAM prompt), and only after confirming no other service is running:

```text
setenv ipaddr 192.168.2.2
setenv serverip 192.168.2.10
setenv ethact octrgmii0
printenv ipaddr serverip ethact
ping 192.168.2.10
tftpboot 0x81000000 u-boot-octeon_pa220.bin
printenv fileaddr filesize
```

Verify the transfer reports 1,404,616 bytes and the load address is `0x81000000`. Then:

```text
inv_icache
go 0x81000000
```

Do not repeat this phase if the custom `pa-220#` prompt is already active. If the prompt is anything else, stop and capture the serial output rather than guessing a boot command.

## Phase B — custom U-Boot dashboard

At the custom `pa-220#` prompt:

```text
setenv ipaddr 192.168.2.2
setenv netmask 255.255.255.0
setenv ethact octrgmii0
printenv ipaddr netmask ethact
ping 192.168.2.10
pa220 web
```

This is runtime environment only; do not call `saveenv`.

From the Windows browser, open:

`http://192.168.2.2/`

## Acceptance checklist

- [ ] Page loads with heading PA-220 and `UBOOTKIT / READ ONLY`.
- [ ] Four cards show U-Boot online/uptime, board/type/CPU/clock, DRAM, and network interface/state/IP/MAC.
- [ ] Desktop layout is readable and cards fit the viewport.
- [ ] Narrow/mobile viewport collapses the card grid without horizontal overflow.
- [ ] Theme button toggles between dark and light presentation without issuing another network request.
- [ ] Page refreshes automatically after 30 seconds and continues to show current snapshot values.
- [ ] Browser Network panel shows only the root document request and its 30-second reload; no external assets or concurrent API calls.
- [ ] Serial console remains in the custom U-Boot foreground web service; no PAN-OS kernel or userspace starts.

After recording browser/serial evidence, use Ctrl-C to exit the foreground `pa220 web` service and confirm the `pa-220#` prompt returns. Do not reboot afterward for this test.

## Evidence to retain

- Current prompt and `version` output.
- TFTP transfer size and `filesize`/load address.
- `pa220 web` startup banner.
- Desktop and narrow viewport screenshots.
- Theme toggle and 30-second refresh observation.
- Final console prompt after service exit.

If any step fails, stop and report the exact output. Do not attempt a PAN-OS boot or storage modification as a workaround.
