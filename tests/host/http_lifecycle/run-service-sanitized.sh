#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd)
TEST_DIR="$ROOT/tests/host/http_lifecycle"
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/pa220-service-sanitizer.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT
CC=${CC:-cc}
"$CC" -std=gnu99 -g -O1 -Wall -Wextra -DCONFIG_CONSOLE_MUX -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_service_lifecycle.c" \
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
  -o "$BUILD_DIR/test_service_lifecycle"
"$CC" -std=gnu99 -g -O1 -Wall -Wextra -DCONFIG_CONSOLE_MUX -DPA220_WEB_HOST_TEST \
  -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_upload.c" \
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
  -o "$BUILD_DIR/test_upload"
"$BUILD_DIR/test_service_lifecycle"
"$BUILD_DIR/test_upload"
