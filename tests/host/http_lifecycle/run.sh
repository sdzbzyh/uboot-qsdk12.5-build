#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd)
TEST_DIR="$ROOT/tests/host/http_lifecycle"
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/pa220-p5-2c-host.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT
CC=${CC:-cc}
"$CC" -std=gnu99 -Wall -Wextra -fsyntax-only -DPA220_WEB_HOST_TEST \
  -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$ROOT/u-boot/common/cmd_pa220_web.c" \
  "$ROOT/u-boot/net/http_handler_uboot.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_image.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_partition.c" \
  "$ROOT/u-boot/board/octeon/pa220/pa220_install_plan.c"
"$CC" --version | head -n 1
"$CC" -std=c99 -O2 -g -Wall -Wextra \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_http_lifecycle.c" \
  "$ROOT/u-boot/net/tcp.c" \
  "$ROOT/u-boot/net/http_request.c" \
  "$ROOT/u-boot/net/http_handler.c" \
  -o "$BUILD_DIR/test_http_lifecycle"

"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST  \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_foreground.c" \
  "$ROOT/u-boot/common/cmd_pa220_web.c" \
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
  -o "$BUILD_DIR/test_foreground"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST  \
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
"$CC" -std=c99 -O2 -g -Wall -Wextra \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_timewait_slot.c" \
  "$ROOT/u-boot/net/tcp.c" \
  "$ROOT/u-boot/net/http_request.c" \
  "$ROOT/u-boot/net/http_handler.c" \
  -o "$BUILD_DIR/test_timewait_slot"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST  \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_timewait_web.c" \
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
  -o "$BUILD_DIR/test_timewait_web"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_webenv.c" \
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
  -o "$BUILD_DIR/test_webenv"
"$BUILD_DIR/test_webenv"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_webterm_mac.c" \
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
  -o "$BUILD_DIR/test_webterm_mac"
"$BUILD_DIR/test_webterm_mac"
"$CC" -std=c99 -O2 -g -Wall -Wextra \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_fsdata.c" \
  "$ROOT/u-boot/net/http_handler.c" \
  "$ROOT/u-boot/net/pa220_fsdata.c" \
  -o "$BUILD_DIR/test_fsdata"
"$BUILD_DIR/test_foreground"
"$BUILD_DIR/test_service_lifecycle"
"$BUILD_DIR/test_http_lifecycle"
"$BUILD_DIR/test_timewait_slot"
"$BUILD_DIR/test_timewait_web"
"$BUILD_DIR/test_fsdata"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_backup.c" \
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
  -o "$BUILD_DIR/test_backup"
"$BUILD_DIR/test_backup"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_uboot.c" \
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
  -o "$BUILD_DIR/test_uboot"
"$BUILD_DIR/test_uboot"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_initramfs.c" \
  "$TEST_DIR/initramfs_cmd_stub.c" \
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
  -o "$BUILD_DIR/test_initramfs"
"$BUILD_DIR/test_initramfs"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_ptable_reject.c" \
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
  -o "$BUILD_DIR/test_ptable_reject"
"$BUILD_DIR/test_ptable_reject"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_repart.c" \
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
  -o "$BUILD_DIR/test_repart"
"$BUILD_DIR/test_repart"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_restore.c" \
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
  -o "$BUILD_DIR/test_restore"
"$BUILD_DIR/test_restore"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST -DPA220_WEB_HOST_TEST \
  -I"$TEST_DIR/include" -I"$ROOT/u-boot/include" \
  "$TEST_DIR/test_emmc.c" \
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
  -o "$BUILD_DIR/test_emmc"
"$BUILD_DIR/test_emmc"
"$CC" -std=gnu99 -O2 -g -Wall -Wextra -DPA220_IMAGE_HOST_TEST -DPA220_PARTITION_HOST_TEST -DPA220_INSTALL_PLAN_HOST_TEST  -DPA220_WEB_HOST_TEST \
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
"$BUILD_DIR/test_upload"
python3 "$ROOT/tests/host/pa220-network-idle/run.py"
