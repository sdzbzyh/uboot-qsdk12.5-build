# PA-220 P4-6 DHCP Server UDP adapter implementation

- Date: 2026-11-29
- Branch: `feature/pa220-ubootkit-web`
- Fixed PA-220 source: `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`
- Current integration checkpoint before this report update: `38e87a30a6e93effbc5a99bf1aff6cee09bba62b`
- Result: **Host core + adapter tests PASS; Cavium object + N32 link PASS; full U-Boot integration build PASS after volatile environment cleanup and network-global refresh. DHCP remains opt-in and has not been activated on the device.**

## Defect found during adapter review

The DHCP packet/lease core produced OFFER/ACK payloads, but the production callback passed the reply length to `NetSendUDPPacket()` without first copying the reply bytes into the expected `NetTxPacket` payload area. The UDP sender builds Ethernet/IP/UDP headers in the global TX buffer; it does not copy the caller's separate DHCP reply buffer. This would send incorrect payload data.

## Implemented

- `u-boot/net/pa220_dhcpd_adapter.c` and header:
  - Host-testable bounded TX payload copy helper.
  - UDP port dispatcher: client 68 -> server 67 invokes the DHCP core; packets involving DHCP ports are owned and suppressed from the previous handler when not client requests, including upstream OFFER/ACK; unrelated UDP is returned to the previous handler.
- `cmd_pa220_web.c`:
  - DHCP replies are copied to `NetTxPacket` after the Ethernet header length returned by `NetSetEther()` plus `IP_UDP_HDR_SIZE`, then transmitted through the native UDP sender.
  - DHCP mode remains explicitly opt-in as `pa220 web dhcpd`, on `octrgmii0` only; no fallback to front ports.
  - Runtime `ethact`, `ipaddr`, and `netmask` are captured/restored on cleanup. Missing original variables are removed again (volatile `setenv(name,NULL)`); no `saveenv`.
  - After restoring the selected interface/environment, `net_init()` refreshes the volatile network globals.
- Build integration stages adapter source/header; Makefile generator adds adapter object; full-build workflow checks its object, N32 link, final symbol, and stack-usage report.
- Added `pa220 web mgt-check`: read-only, does not select/init the interface or start DHCP. It verifies named `octrgmii0` registration and a nonzero/nonbroadcast/unicast MAC, and explicitly does **not** claim link-state proof.

## Host test

GitHub Actions `46237602933`:

- Existing DHCP core fixture: 71 assertions, 0 failures.
- Adapter fixture: 22 assertions, 0 failures.
- Adapter fixture executed in regular and ASan/UBSan builds, both PASS.
- Covered: valid DISCOVER produces OFFER with expected pool address; DHCP server/client port routing; upstream server traffic filtered; malformed client packet suppressed; unrelated UDP not handled; payload copy exact-fit; boundary failure leaves TX frame unchanged; null/zero-length rejection.

## OCTEON object gate

GitHub Actions `46237578995`:

- Cavium SDK 5.1.0 / GCC 4.7.0.
- Core and adapter compile as target objects.
- N32 relocatable link PASS.
- Allocation-symbol audit PASS.
- Artifact SHA-256: `de017d8b715c270a40e40b4f4a79c5c530bfabb6caf278117d45cb63ba61aaed`.

Earlier target gate `46237059750` also passed before UDP dispatch was factored into the adapter; it is historical and not used to claim the current adapter implementation's acceptance.

## Full integration

- Full U-Boot build at commit `17d80d27` passed with UDP dispatch and environment-restoration changes, Actions `46237564739`.
- Final full build after volatile environment restoration and network-global refresh at commit `d9a7fdd5` PASS, Actions `46237579012`.
- Final build artifact ZIP `15300104907`; ZIP SHA-256 `624a9523169b7c347d7dad42bec9a886812000662686fe2829edcc9e3a32b907`.
- Stage3 BIN size 1,410,280 bytes; SHA-256 `d35bee416d673f077324ec07cd6d91930682009231e58c9e516027a9b25a9447`.
- Final U-Boot ELF SHA-256 `d94392e71abb80fc3a36e618013bc96bd06aac1d7676570a89e4f4facfc9a1f4`; map SHA-256 `f9ee0b59ebd6262b80c15134a76795cfda4de2369c94b1f0a062450e2daf50f3`; System.map SHA-256 `3e0736a183b895ec032d1ba894ef04cd553bf2e32a657d462df1b8f45beab318`.
- The full build compiles `cmd_pa220_web.o`, `pa220_dhcpd_core.o`, `pa220_dhcpd_adapter.o`, HTTP modules, TCP modules, performs the N32 relocatable link, verifies 11 required symbols and links the final U-Boot image.

## Remaining gates

1. Confirm final full integration build after MGT preflight and multicast-MAC fail-closed check.
2. Run `pa220 web mgt-check` from RAM-loaded U-Boot; this is read-only registration/MAC proof only. Runtime link and physical cable remain unverified.
3. Prepare direct-cable isolated MGT test, with host DHCP client and packet capture. Never connect this test port to an upstream DHCP-enabled network.
4. Run only after device interface proof; stop service with Ctrl-C, verify volatile environment restoration, then power off. No saveenv or persistent writes.
5. DHCP lease/options are intentionally minimal: current server provides IP lease, subnet mask, server ID, and lease duration. Router/DNS options are not yet advertised.

No physical DHCP service test, PAN-OS boot, storage write, flash write, or environment persistence was performed.


## Read-only MGT preflight addition (2026-11-29)

- `pa220 web mgt-check` checks that the named `octrgmii0` device is registered and its MAC is nonzero, nonbroadcast, and unicast. It does not select the device, initialize Ethernet, start Web, or start DHCP. It explicitly reports that link state is not verified.
- Host lifecycle run `46238215087` PASS: registered valid device accepted; missing device and multicast MAC rejected; no service/Ethernet init side effects. P4-6 Host+target run `46238207901` PASS on commit `bda1c7e4` (core/adapter Host tests and Cavium object/N32 link gate).
- Full U-Boot integration build after this preflight/multicast guard is pending at run `46238207905`; earlier full integration after UDP dispatch and environment cleanup at `46237579012` remains PASS.


## Latest integrated build and read-only preflight acceptance

- P4-6 core/adapter target gate run `46238207901` PASS; target artifact `15301295113`.
- P5-2C full U-Boot build after MGT preflight/multicast guard run `46238207905` PASS, producing the canonical RAM-only Stage3 image above.
- P5-1D integration workflow `46238207902` also PASS on the same source commit. Its Stage3 differs from the P5-2C image in 9 bytes; build-time strings differ by four seconds and `System.map` SHA-256 is identical. Do not claim the binaries are byte-identical; use the P5-2C artifact/hash as the canonical test image.
- Read-only MGT preflight Host run `46238215087` PASS: registered valid MAC accepted, absent interface and multicast MAC rejected; the preflight does not initialize the interface or start DHCP.
- Physical DHCP/HTTP lease test is the next gate and has not yet been performed. RAM load this Stage3, run `pa220 web mgt-check` first, then test only via direct MGT-to-PC cable with host set to DHCP and no upstream DHCP network. Start with `pa220 web dhcpd`, capture DORA/lease and HTTP, Ctrl-C, compare volatile environment before/after, and never `saveenv`.

## Command-dispatch regression found during physical preflight (2026-11-29)

- Device attempted `pa220 web mgt-check` and printed the outer PA220 Usage instead of entering the read-only preflight. Root cause: board-level `do_pa220` only dispatched `pa220 web` and `pa220 web dhcpd`; `mgt-check` was implemented in `do_pa220_web` but blocked by the outer condition and the two-argument `U_BOOT_CMD` maxargs.
- Corrected generator `scripts/generate-pa220-p4-6-dhcpd-command-patch.py`: allow both web subcommands, set maxargs=3, document both in help, and assert generated patch includes both subcommand tokens.
- Host regressions: P5-2C Host workflow `46239828179` SUCCESS; P4-6 Host/target workflow `46239828172` SUCCESS. Existing core 71 + adapter 22 assertions and target/N32 gates remain PASS.
- Final dispatcher-validated full U-Boot build: Actions `46239915880` SUCCESS (Host dispatcher regression + pinned SDK full build + final link); artifact `15301492977`; Stage3 1,410,792 bytes, SHA-256 `1f205c4cd4907f4177810ac9c7238fa9b9a10c76c161f51086215136f2cbae67`. Artifact ZIP SHA-256 `6e8caecf076ba5d417beb90ddc833befbc08b51129bcb9f0bb41f61ef41361a3`.
- This closes the software dispatcher fix. Physical preflight must be repeated with the corrected RAM-only Stage3 image. DHCP is still not activated; no physical DORA/HTTP test is claimed.


## Interface correction 2026-11-29

The earlier implementation and report assumed the dedicated `octrgmii0` device was the PA-220 physical MGT port. Live device evidence and the pinned board configuration corrected this mapping: the board MGT path is AGL `octrgmii0`; `octrgmii0` is not registered on the current build. Production command source has been corrected to bind DHCP and read-only preflight to `octrgmii0` (commit `3523d125216017ee9e842f7a5c562706209d2e38`). The current physical PHY reports ID `0x01410DD1` and repeated BMSR `0x796d` (link up/autoneg complete). This still does not prove packet RX/TX; the corrected Stage3 full build and direct-cable device test remain pending.
