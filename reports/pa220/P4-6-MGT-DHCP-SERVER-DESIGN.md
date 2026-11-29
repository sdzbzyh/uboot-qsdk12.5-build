# PA-220 P4-6 MGT DHCP Server design baseline

Date: 2026-11-29
Status: HOST CORE + OCTEON OBJECT/N32 PASS — 71 ASSERTIONS / 0 FAILURES; NETWORK INTEGRATION NOT STARTED

## Goal

Provide automatic IPv4 assignment to a directly connected maintenance PC on the dedicated PA-220 MGT interface. The service is opt-in and RAM-only. It may share the existing foreground HTTP service event loop, but it must not start by default.

## Source-derived facts

- The pinned uBootKit DHCP server uses `dhcpd.c`, a global UDP handler and an 8-slot lease table. The static audit identified an inconsistent 101-address pool, no internal lease expiration, possible duplicate allocation on exhaustion, a fallback pool that can mismatch the configured subnet, and no DECLINE/RELEASE processing. Do not copy this allocator unchanged.
- The pinned PA-220 U-Boot 2013.07 source already has UDP receive/dispatch and send primitives: `NetReceive()`, `net_get_udp_handler()`, `net_set_udp_handler()`, `NetSendUDPPacket()`, and `NetSetTimeout()`.
- `pa220 web` runs a foreground `eth_rx()` loop and installs a separate TCP handler. The current TCP transmitter uses its own static aligned frame rather than `NetTxPacket`, so the TCP/UDP transmit buffers are separate.
- The earlier integration design incorrectly assumed a separately registered `octmgmt0` device. The fixed PA-220 board configuration identifies the physical management jack as AGL `octrgmii0`. The fixed PA-220 board config identifies the MGT port as AGL `octrgmii0`; the dedicated `octmgmt0` device is not the physical MGT path for this board. Read-only live evidence on 2026-11-29: `octrgmii0` active/primary, PHY `mdio-octeon1` address 1 identifies Marvell 88E1518, BMSR repeated `0x796d` reports link UP and autoneg complete. This does not yet verify Ethernet packet RX/TX through the U-Boot network stack.

## Design decisions

1. Opt-in only: `pa220 web dhcpd`; normal `pa220 web` does not enable DHCP.
2. Bind only to the verified dedicated MGT interface. If the current device is not `octrgmii0`, fail closed.
3. Use the existing `eth_rx()`/NetReceive event loop; do not create a competing NetLoop or replace the TCP handler. Install a bounded UDP handler and restore the previous handler on service exit.
4. Do not use the global `NetSetTimeout()` for leases; expire leases from the foreground poll using wrap-safe timer arithmetic.
5. First version supports up to eight active clients and eight unique addresses. It tracks lease expiration and supports renewal/release/decline. A client-reported DECLINE quarantines the offered address for one lease interval. There is no active ARP probe/static-address conflict detector yet; the pool must be reserved outside known static assignments. Exhaustion returns a failure/NAK; it never reuses a live lease.
6. Validate DHCP packet shape and options strictly: UDP 67/68, BOOTREQUEST, Ethernet htype/hlen, magic cookie, bounded TLVs, server identifier, requested address, and giaddr policy. Ignore OFFER/ACK packets and non-client messages. The current core identifies clients by Ethernet chaddr; DHCP option 61 is not yet interpreted.
7. Provisional network: server `192.168.1.1/24`, pool `192.168.1.100–192.168.1.107`, 3600-second lease. Do not freeze this default until MGT interface/link mapping is verified. Do not advertise gateway/DNS/bootfile unless those services actually exist.
8. Keep all lease/configuration state in RAM. Never call `saveenv` or write persistent storage.
9. External DHCP isolation is a Layer-2 topology requirement. U-Boot can ignore upstream OFFER/ACK in its server handler, but it cannot stop a switch from forwarding another server's broadcast OFFER directly to the PC. First deployment must use a direct PC-to-MGT cable or an externally isolated VLAN/switch port.

## Acceptance gates

- Host fixtures for DORA, ACK/NAK, invalid/malformed options, wrong server-id/requested IP, relay rejection, renewal, release, decline, lease expiry, duplicate MAC, pool exhaustion, timer wrap, and non-DHCP packet pass-through.
- Cavium SDK 5.1.0 object compilation, N32 relocatable link and complete U-Boot link pass.
- Device read-only check proves `octrgmii0` registration/MAC; link evidence is read-only MDIO and packet path requires DHCP/HTTP test.
- RAM-only direct-cable test proves the PC receives an address, renews a lease, and regains normal network state after service exit.
- No PAN-OS boot, `saveenv`, or SPI/eMMC/NAND/EEPROM/CPLD write.

## Initial implementation and Host evidence

The pure packet/lease core is now present in:
- `u-boot/include/net/pa220_dhcpd_core.h`
- `u-boot/net/pa220_dhcpd_core.c`
- `tests/host/pa220_dhcpd_core/test.c`

Host workflow [46235348245](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46235348245) passed **71 assertions with zero failures**. Covered behavior includes config validation, DISCOVER/OFFER, REQUEST/ACK, wrong server-id ignore, conflict/out-of-pool NAK, RELEASE, DECLINE quarantine, lease expiry across timer wrap, pool exhaustion, malformed options, wrong ports, relay rejection and output-capacity guard.

Pinned Cavium SDK 5.1.0 target job [46235348245](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46235348245) passed object compilation and N32 relocatable link. Artifact: [15299478204](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46235348245/artifacts/15299478204). Run SHA `b3edfc3ae3c78ac109a852f08f13dca9c2967a3d`; artifact ZIP SHA-256 `7d5bed41f95cfa9f5c4a4b723821a34d77c8c1ad747ede30218488eb04698458`.

- Stack evidence from downloaded artifact: maximum individual frame `pa220_dhcpd_process` 128 bytes; nested process → make_reply → put_option totals 240 bytes.

- Target object: 3216 bytes text, zero data/BSS; SHA-256 `420b9eeddc69fa4b58c40ebfc60252c1f1a93397caa3503febb5c12237bb9db3`.
- N32 relocatable object SHA-256: `cfbf6f211e842e8014c5c41524b0945320de1a05e922731495c494dc7e7a1730`.
- ELF: ELF32, big-endian, ABI2, Octeon, MIPS64r2.
- Undefined symbols are limited to `memcmp`, `memcpy`, `memset`; no malloc/calloc/realloc/free dependency.
- Largest individual frame is `pa220_dhcpd_process` 128 bytes; nested `process → make_reply → put_option` is 128+80+32 = **240 bytes**. See archived `14-stack-usage.su`.

Even after target object validation, this module is not yet in the firmware Makefile or foreground service loop. Do not claim runtime DHCP service until those integration steps and MGT-only device checks pass.

## Evidence and limitations

Source evidence is based on `doc/pa220/audit/P1-A3-BOOTP-DHCP.md`, `doc/pa220/audit/P1-A3-ETH-NET-ABORT.md`, and the pinned PA-220 source commit `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`. No DHCP Server code, build, or device test is claimed by this design report.
