# PA-220 P4-6 DHCP Server isolated device test

Status: **software gates PASS; device test not yet run** (2026-11-29).

## Canonical RAM-only Stage3

- Full U-Boot build: Actions `46238207905`, commit `bda1c7e4`, SUCCESS.
- Binary: 1,410,760 bytes.
- SHA-256: `14c3422c7244ee70eff2e4727a8d5b87684b27348dac16aa094a9f562ade0b28`.
- Build timestamp: Nov 29 2026, 07:29:42.
- Artifact: `15301295186`.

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

Expected: `octmgmt0 REGISTERED MAC=...` and explicit notice that link state is not verified.

Stop if it reports NOT_REGISTERED, invalid identity, or a multicast MAC. The preflight must not initialize Ethernet, change environment, or start DHCP.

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

Expected banner: DHCP enabled on MGT `octmgmt0`; pool .100-.107, lease 3600s. Default management address is `192.168.1.1/24` if no existing runtime address/netmask is set.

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
