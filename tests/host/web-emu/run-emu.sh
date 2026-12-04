#!/usr/bin/env bash
# Build and run the PA-220 web emulator (real backend behind a real socket).
#   bash tests/host/web-emu/run-emu.sh [port]
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd)
T="$ROOT/tests/host/http_lifecycle"
E="$ROOT/tests/host/web-emu"
OUT=${EMU_BIN:-${TMPDIR:-/tmp}/pa220-web-emu}
CC=${CC:-cc}
"$CC" -std=gnu99 -O2 -Wall -Wextra -c "$E/emu_sock.c" -o "$OUT.sock.o"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST \
  -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$T/include" -I"$ROOT/u-boot/include" \
  "$E/emu.c" \
  "$ROOT/u-boot/net/tcp.c" \
  "$ROOT/u-boot/net/http_request.c" \
  "$ROOT/u-boot/net/http_handler.c" \
  "$ROOT/u-boot/net/http_handler_uboot.c" \
  "$ROOT/u-boot/net/pa220_dhcpd_core.c" \
  "$ROOT/u-boot/net/pa220_dhcpd_adapter.c" \
  "$ROOT/u-boot/net/pa220_fsdata.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_image.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_partition.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_install_plan.c" \
  "$OUT.sock.o" \
  -o "$OUT"
[ "${EMU_BUILD_ONLY:-0}" = 1 ] && { echo "built $OUT"; exit 0; }
exec "$OUT" "${1:-8080}"
