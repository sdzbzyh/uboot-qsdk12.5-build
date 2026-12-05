# PA-220 web emulator + UI audit tools (dev tool, not part of CI)

Runs the **real** web backend (`u-boot/common/cmd_pa220_web.c` + the
generated `u-boot/net/pa220_fsdata.c`) behind a normal TCP socket so the
uBootKit pages can be driven by a real browser, end to end, without a
device.  Each HTTP connection is replayed through the same fake NIC the
host tests use (`tests/host/http_lifecycle/test_foreground.c`).

Fakes: sparse 27.56 GiB eMMC holding the REAL factory MBR + EBR chain (p1 16/3952,
p2 3968/8000064, p3 8004032/8000064, p4 extended 16004096/41798656, logical
p5 16004112/24000048, p6 40004176/8000048, p7 48004240/3952 swap,
p8 48008208/9794544), parsed by the real `pa220_partition_scan` -- so a
`/repart/apply` changes what every page sees; erase snaps to whole 1024-sector
groups like the card (P3).  p3 carries an ext4 superblock labelled
"openwrt"; on partitions with that label the ext reader (`pa220_host_ext_read`)
serves a fake `/boot/vmlinux.oct3-mp` whose `CMDLINE:-root=/dev/mmcblk0p<d>`
digit comes from `EMU_KERNEL_ROOT` (default 3), so `/api/systems`, the boot
page (`/boot.html`) and `/boot/plan` + `/boot/apply` work (v34).  Restart the emulator for a fresh factory disk.  16 MiB SPI (writes outside
the U-Boot window 0x250000+0x200000 are logged as warnings), env, MAC
EEPROM (10 addresses), 8 GiB RAM.  `do_reset` and the initramfs
`bootoctlinux` are logged, not executed.  The command table is empty, so
the web terminal answers "unknown command" here (device: real table).

## Run

    bash tests/host/web-emu/run-emu.sh 8080        # build + serve
    EMU_BUILD_ONLY=1 bash tests/host/web-emu/run-emu.sh

Log lines: `[emu]` (requests, eMMC writes, resets) and the backend's own
`[web]` serial lines.  Rebuild after regenerating fsdata.

Emulator-only debug route (not in the device build): `GET /__emu/mmc-crc?lba=<n>&count=<n>`
returns the CRC32 of those emulated eMMC sectors.  Host-build `/backup`
streams a synthetic pattern, so use this to verify what a write flow left.

## Audit scripts (`audit/`, need puppeteer-core + a Chromium)

Point `PPTR` at `puppeteer-core` and either `CHROME` at a Chromium
binary or `SPARTICUZ` at `@sparticuz/chromium`.

| script | what it does |
|---|---|
| `upstream-server.js <fsdata> [port] [emu]` | serves the upstream uBootKit fsdata (upload pages as the generated `appInit` shell) and proxies all API calls to the emulator -- the original design, side by side |
| `shot.js <base> <outdir> <lang> <pages…>` | full-page screenshots + report: console/page errors, HTTP >= 400, elements outside `#m`, overflow, raw i18n keys |
| `flow.js <base> <page> <file> <continue\|reboot\|none> <outdir> [lang]` | upload page end to end: select -> Upload -> Update / Update & Reboot, a screenshot and the visible state (title, hint, visible area, circle %) at every change, plus the request sequence |
| `buttons.js <base> <lang> <pages…>` | clicks every visible button/select (fresh load each) and reports what it did; `ACCEPT=1` accepts confirm dialogs |
| `repart.js <base> <file> <outdir> [lang] [region] [sizes] [continue\|reboot\|none]` | P3 firmware install options end to end: upload -> repartition (plan, compare, confirm, apply) -> target follows the new partition -> Update -> done state with the bootcmd line; checks nothing renders outside the card. `sizes` is a comma list, an empty item = rest (e.g. `1024,`) |
| `restore.js <base> <outdir> [lang]` | R stage full-image restore on the backup page: builds a 40 MiB MBR image (one all-zero segment), pick -> tick -> start -> stop -> pick again (resume) -> done table; then compares the card with `GET /__emu/mmc-crc` |
| `steps.js <base> <lang> <scenario…>` | multi-step scenarios: `env-edit env-add env-delete mac-save webterm-help initramfs-boot:<file>` |
