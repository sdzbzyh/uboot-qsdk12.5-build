#!/usr/bin/env bash
# Host regression for the PA-220 P9-1 ubootenter listener (native + sanitizers).
# Every scenario runs in its own process twice: a disabled listener is latched
# for one boot by design, so processes never share module statics.
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd)
TEST_DIR="$ROOT/tests/host/pa220-ubootenter"
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/pa220-ubootenter.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT
CC=${CC:-cc}
"$CC" --version | head -n 1

FLAGS="-std=gnu99 -O2 -g -Wall -Wextra -Werror -I$TEST_DIR/include -I$ROOT/u-boot/include"
SCENARIOS="core missing-iface init-fail iface-switch long-ethact rx-mismatch setenv-fail"

run_bin() {
    local bin=$1
    "$bin" core
    "$bin" core
    for scenario in missing-iface init-fail iface-switch long-ethact rx-mismatch setenv-fail; do
        "$bin" "$scenario"
    done
}

"$CC" $FLAGS -DPA220_UBOOTENTER_HOST_TEST \
    "$TEST_DIR/test.c" "$ROOT/u-boot/net/pa220_ubootenter.c" \
    -o "$BUILD_DIR/test_enabled"
run_bin "$BUILD_DIR/test_enabled"

"$CC" $FLAGS -DPA220_UBOOTENTER_HOST_TEST -DPA220_UBOOTENTER_HOST_NOOP \
    "$TEST_DIR/test.c" "$ROOT/u-boot/net/pa220_ubootenter.c" \
    -o "$BUILD_DIR/test_noop"
"$BUILD_DIR/test_noop"
"$BUILD_DIR/test_noop"
echo "native pass"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
"$CC" $FLAGS $SAN -DPA220_UBOOTENTER_HOST_TEST \
    "$TEST_DIR/test.c" "$ROOT/u-boot/net/pa220_ubootenter.c" \
    -o "$BUILD_DIR/test_san"
run_bin "$BUILD_DIR/test_san"
"$CC" $FLAGS $SAN -DPA220_UBOOTENTER_HOST_TEST -DPA220_UBOOTENTER_HOST_NOOP \
    "$TEST_DIR/test.c" "$ROOT/u-boot/net/pa220_ubootenter.c" \
    -o "$BUILD_DIR/test_san_noop"
"$BUILD_DIR/test_san_noop"
"$BUILD_DIR/test_san_noop"
echo "sanitizer pass"
