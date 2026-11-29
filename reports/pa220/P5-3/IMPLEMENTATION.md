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

## Validation status

- Host test additions check dashboard structure, read-only label, snapshot fields, responsive CSS, theme/refresh controls, escaping and unavailable fields.
- The existing `.github/workflows/pa220-p5-2b.yml` automatically runs the Host response-byte suite and pinned Cavium SDK 5.1.0 object/N32 compile when these files change.
- This report is an implementation record only. Do not mark P5-3 accepted until the workflow passes and target stack/memory reports are reviewed.
- Physical desktop/mobile browser validation remains pending and must use the RAM-loaded U-Boot; do not boot PAN-OS.
