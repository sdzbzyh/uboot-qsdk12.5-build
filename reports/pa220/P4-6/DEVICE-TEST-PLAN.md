# PA-220 P4-6 DHCP Server isolated device test

Status: **explicit-start MGT DHCP + HTTP physical success path PASS; exact environment restoration comparison and boot-time automatic startup remain pending** (2026-11-29).

## Canonical RAM-only Stage3

- Corrected physical MGT interface full U-Boot build: Actions `46242195763`, commit `3523d125216017ee9e842f7a5c562706209d2e38`, SUCCESS. Host dispatcher regression, pinned SDK full build, final link and artifact upload all PASS.
- Stage3 BIN: 1,410,792 bytes; SHA-256 `e15a3b3519b3ae2726f1f7160b0486fc92e2be18a20dc5225dd2556e607d0030`.
- Artifact: `15302054741`; artifact ZIP SHA-256 `3490eeeb0f1742101a2b7e3957b25804c8fdfa2bf9a69165cba738c965cdd79`.
- Artifact run: https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46242195763 (download ZIP, extract `u-boot-octeon_pa220.bin` for the RAM-only TFTP step).
- Build includes the corrected outer `pa220` dispatcher, three-token argument limit, and help text for `mgt-check`.

## 1. RAM-load only

At the confirmed Kingfisher RAM prompt (do not infer prompt from earlier sessions):

```
setenv ipaddr 192.168.2.2
setenv serverip 192.168.2.10
setenv ethact octrgmii0
tftpboot 0x81000000 u-boot-octeon_pa220.bin
go 0x81000000
```

Do not call `saveenv`; do not write SPI or storage.

## 2. Read-only MGT preflight

At the PA-220 U-Boot prompt:

```
printenv ethact ipaddr netmask
pa220 web mgt-check
```

Expected: `octrgmii0 REGISTERED MAC=...` and explicit notice that link state is not verified by this command. Live MDIO on `mdio-octeon1` PHY1 already reports BMSR `0x796d` twice (link UP/autoneg complete); this is separate evidence, not a packet-path test.

Stop if it reports NOT_REGISTERED, invalid identity, or a multicast MAC. The preflight must not initialize Ethernet, change environment, or start DHCP.

The earlier现场 `pa220 web mgt-check` attempt printed the outer `pa220` Usage because the board dispatcher only allowed `web` and `web dhcpd`. This was a command-dispatch bug, not an MGT hardware failure. The generator now explicitly passes both `dhcpd` and `mgt-check`, sets `U_BOOT_CMD(pa220, 3, ...)`, and updates help. Do not proceed with DHCP until the corrected RAM-loaded image returns a successful preflight.

## 3. Isolated DHCP + HTTP

- Direct cable from the PA-220 physical MGT port to one maintenance PC Ethernet NIC.
- PC NIC set to DHCP client/automatic address.
- No switch uplink, upstream router, Internet connection, or other DHCP server on this test segment.
- Capture on the direct-connected NIC (Wireshark display filter `bootp`).
- Record volatile `ethact/ipaddr/netmask` before starting.

Start the server:

```
pa220 web dhcpd
```

Expected banner: DHCP enabled on MGT `octrgmii0`; pool .100-.107, lease 3600s. The device currently has volatile `ipaddr=192.168.2.2`, `netmask=255.255.255.0`; the pool should be `.100-.107` on this subnet. The code's fallback is `192.168.1.1/24` only if these variables are missing.

Expected host behavior:
- DHCP Discover -> Offer -> Request -> ACK.
- Client receives `192.168.1.100` through `192.168.1.107`, subnet mask `255.255.255.0`.
- Browser can open `http://192.168.1.1/` (or the configured server address) and load the read-only dashboard.
- DHCP server currently does not advertise router/DNS options; the direct-link test does not require them.

## 4. Cleanup and acceptance

Press Ctrl-C in U-Boot. Expected foreground stop message.

Run:

```
printenv ethact ipaddr netmask
```

Compare with the pre-test values exactly. Missing original variables should be absent again. If restoration is not exact, record output and stop further tests. Never call `saveenv`.

Acceptance requires: correct DORA sequence/lease, HTTP dashboard response on MGT, Ctrl-C cleanup, volatile environment restored, no persistence writes. After the round, power off.

## Safety stop conditions

- MGT preflight fails -> do not start server.
- No direct isolated PC link -> do not start server.
- Any upstream DHCP/network present -> do not start server.
- Any unexpected interface selection, env restoration failure, or persistent-write request -> stop and report.
- No PAN-OS/Linux boot, SPI/eMMC/NAND/EEPROM/CPLD writes, installation, erase, or saveenv in this test.


## Actual device result — explicit-start DORA + Web (2026-11-29)

The user supplied the following physical capture and serial evidence:

- Physical MGT interface: `octrgmii0`; MAC `08:30:6b:e1:be:08`.
- PC MAC: `3c:97:0e:d4:e1:0e`.
- DORA capture:
  - Frame 2: Discover, PC -> broadcast.
  - Frame 3: Offer, PA-220 `192.168.1.1` -> broadcast, yiaddr `192.168.1.100`.
  - Frame 4: Request, PC -> broadcast.
  - Frame 5: ACK, PA-220, yiaddr `192.168.1.100`.
- PC obtained lease `192.168.1.100`; browser successfully opened the Web page.
- Service was started explicitly from the U-Boot CLI; Ctrl-C printed `pa220 web: foreground service stopped by user`.
- Post-stop serial snapshot: `ethact=octrgmii0`; `ipaddr` and `netmask` were undefined.
- This accepts the explicit-start DHCP+HTTP success path on the physical MGT port. It does not prove boot-time automatic service startup, simultaneous serial CLI usability during service, disconnect/reconnect lease behavior, or exact before/after environment equality (the exact pre-start snapshot for this run is not available in the archived evidence).
- Do not repeat this successful explicit-start DORA/Web test. The next physical round must test the new P4-7 automatic-start image after Host and OCTEON target/full-link gates pass.

## Acceptance split

| Gate | Result |
|---|---|
| MGT device selection / packet path | PASS |
| DHCP DORA / lease 192.168.1.100 | PASS |
| Browser Web access | PASS |
| Ctrl-C service stop | PASS |
| Exact environment restoration comparison | NOT PROVEN (pre-start snapshot missing) |
| Automatic startup after normal U-Boot entry | NOT IMPLEMENTED |
| Serial CLI remains usable while automatic service is active | NOT IMPLEMENTED |
