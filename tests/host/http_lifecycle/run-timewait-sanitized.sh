#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd)
TEST_DIR="$ROOT/tests/host/http_lifecycle"
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/pa220-timewait-sanitizer.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT
CC=${CC:-cc}
common=("$ROOT/u-boot/net/tcp.c" "$ROOT/u-boot/net/http_request.c" "$ROOT/u-boot/net/http_handler.c")
flags=(-std=gnu99 -g -O1 -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie
       -I"$TEST_DIR/include" -I"$ROOT/u-boot/include")
"$CC" "${flags[@]}" "$TEST_DIR/test_timewait_slot.c" "${common[@]}" -o "$BUILD_DIR/core"
"$CC" "${flags[@]}" "$TEST_DIR/test_timewait_web.c" "${common[@]}" \
  "$ROOT/u-boot/net/http_handler_uboot.c" "$ROOT/u-boot/net/pa220_dhcpd_core.c" \
  "$ROOT/u-boot/net/pa220_dhcpd_adapter.c" "$ROOT/u-boot/net/pa220_fsdata.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_image.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_partition.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_install_plan.c" -o "$BUILD_DIR/web"
"$BUILD_DIR/core"
"$BUILD_DIR/web"
