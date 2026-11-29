# PA-220 P4-6 DHCP Server UDP adapter implementation

- Date: 2026-11-29
- Branch: `feature/pa220-ubootkit-web`
- Fixed PA-220 source: `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`
- Current integration checkpoint: `2c1b2098b89640debd1ef8170089e789e9279c45`
- Result: **Host core + adapter tests PASS; Cavium object + N32 link PASS; full U-Boot integration build is being rechecked after environment-cleanup change. DHCP remains opt-in and has not been activated on the device.**

## Defect found during adapter review

The DHCP packet/lease core produced OFFER/ACK payloads, but the production callback passed the reply length to `NetSendUDPPacket()` without first copying the reply bytes into the expected `NetTxPacket` payload area. The UDP sender builds Ethernet/IP/UDP headers in the global TX buffer; it does not copy the caller's separate DHCP reply buffer. This would send incorrect payload data.

## Implemented

- `u-boot/net/pa220_dhcpd_adapter.c` and header:
  - Host-testable bounded TX payload copy helper.
  - UDP port dispatcher: client 68 -> server 67 invokes the DHCP core; packets involving DHCP ports are owned and suppressed from the previous handler when not client requests, including upstream OFFER/ACK; unrelated UDP is returned to the previous handler.
- `cmd_pa220_web.c`:
  - DHCP replies are copied to `NetTxPacket` after the Ethernet header length returned by `NetSetEther()` plus `IP_UDP_HDR_SIZE`, then transmitted through the native UDP sender.
  - DHCP mode remains explicitly opt-in as `pa220 web dhcpd`, on `octmgmt0` only; no fallback to front ports.
  - Runtime `ethact`, `ipaddr`, and `netmask` are captured/restored on cleanup. Missing original variables are removed again (volatile `setenv(name,NULL)`); no `saveenv`.
  - After restoring the selected interface/environment, `net_init()` refreshes the volatile network globals.
- Build integration stages adapter source/header; Makefile generator adds adapter object; full-build workflow checks its object, N32 link, final symbol, and stack-usage report.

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
- A final full build is running for the follow-up network-global refresh change (commit `d9a7fdd5`, Actions `46237579012`); its result will be appended when complete.
- The full build compiles `cmd_pa220_web.o`, `pa220_dhcpd_core.o`, `pa220_dhcpd_adapter.o`, HTTP modules, TCP modules, performs the N32 relocatable link, verifies 11 required symbols and links the final U-Boot image.

## Remaining gates

1. Confirm final full integration build after cleanup/network-global refresh.
2. Read-only device inventory of registered Ethernet devices and runtime MGT link/interface identity; no network service activation yet.
3. Prepare direct-cable isolated MGT test, with host DHCP client and packet capture. Never connect this test port to an upstream DHCP-enabled network.
4. Run only after device interface proof; stop service with Ctrl-C, verify volatile environment restoration, then power off. No saveenv or persistent writes.
5. DHCP lease/options are intentionally minimal: current server provides IP lease, subnet mask, server ID, and lease duration. Router/DNS options are not yet advertised.

No physical DHCP service test, PAN-OS boot, storage write, flash write, or environment persistence was performed.
