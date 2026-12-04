# PA-220 P5-2C Host Harness

Run from the repository root:

```sh
bash tests/host/http_lifecycle/run.sh
```

The runner executes the following production-code checks:

1. Host syntax compilation of the production foreground command (`u-boot/common/cmd_pa220_web.c`) and U-Boot device-information adapter (`u-boot/net/http_handler_uboot.c`) against narrow U-Boot API shims.
2. Native compilation and execution of the production TCP core, HTTP request parser, and read-only URI response builder. The suite reports 29 named scenarios and 161 assertions.
3. An end-to-end host simulation that links and executes the real `do_pa220_web()` foreground command with the production TCP core, parser, URI handler, and U-Boot information adapter. A deterministic fake Ethernet RX/TX boundary drives SYN/SYN-ACK/ACK, a complete HTTP request carried with FIN, the HTTP response, response ACKs, server FIN, final ACK, and command cleanup. It asserts that FIN is not sent until all response bytes have been ACKed, each RX poll resets the watchdog, and a repeated start with Ctrl-C already pending performs no RX poll and still cleans up.

4. A lifecycle test compiles the production command and experimental controller into the fixture and checks MGT absence, invalid MAC, oversized saved environment, injected environment/Ethernet startup failures, double start, polling, cleanup and repeated stop. It covers the temporary no-rotation setting, post-init interface/MAC rejection, ownership-aware environment restoration, conflicts, failed cleanup and mocked ethact repopulation/normalization. For all four environment setter failures, with and without mutation before failure, a simulated destructive first `net_init()` confirms cleanup does not call it or reselect Ethernet and preserves pre-existing handlers. Controller tests cover nested pause/resume, deferred enable, disable while paused, sticky startup/cleanup failure, unbalanced end and overflow, and rejection of takeover from a foreground service. The fixture uses mocked networking and environment, not a target driver.

For the lifecycle fixture with AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
bash tests/host/http_lifecycle/run-service-sanitized.sh
```

The lifecycle fixture also checks the controller rejects non-serial or missing console routes. Its normal run uses a simple stdio shim; the sanitizer runner defines `CONFIG_CONSOLE_MUX` and checks actual mux entries, including mixed serial/netconsole routes. These shims do not exercise U-Boot's real console or prove exclusion from NetLoop.

The separate `python3 tests/host/pa220-network-idle/run.py` compiles the admission predicate extracted from the net.c integration patch with and without `CONFIG_CMD_TFTPPUT`; it tests callback and pending-ARP cases, not real NetLoop or device ownership. The controller fixture mocks that predicate and checks rejection before startup and after a command.

The runner additionally characterizes the individual TCP core TIME_WAIT slot and exercises the real Web dispatcher with mocked Ethernet: retired four-tuples, distinct-client SYN and HTTP response, old FIN retransmission/ACK and timer refresh, MAC/RST rejection, bounded table exhaustion, expiry/wrap and cleanup. `bash tests/host/http_lifecycle/run-timewait-sanitized.sh` repeats these under ASan/UBSan. The Web quarantine has 64 entries and falls back to retaining TIME_WAIT in the active slot when full; it does not permit concurrent live HTTP connections. Stopping or pausing the service clears all TCP and quarantine state.

These Host tests do not exercise real P4-7 automatic startup or CLI timing, full shared network-handler ownership, or the actual U-Boot environment/driver.

The foreground simulation stubs the low-level `tcp_ipv4_tx` Ethernet transmitter; it does not replace the TCP/HTTP production code. The native Ethernet transmitter has separate P5-1D regression and target-build coverage. Physical PA-220 wire-level validation remains a separate hardware acceptance step.
