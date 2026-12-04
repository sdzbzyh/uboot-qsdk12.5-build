#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CC="${CC:-cc}"
SOURCES="$ROOT/u-boot/net/pa220_dhcpd_core.c $ROOT/u-boot/net/pa220_dhcpd_adapter.c $ROOT/tests/host/pa220_dhcpd_adapter/test.c"
# Word-split the controlled source list above intentionally.
$CC -DPA220_DHCPD_HOST_TEST -std=c99 -Wall -Wextra -Werror -pedantic \
  -I"$ROOT/u-boot/include" $SOURCES -o "$TMP/test"
"$TMP/test"
$CC -DPA220_DHCPD_HOST_TEST -std=c99 -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$ROOT/u-boot/include" $SOURCES -o "$TMP/test-sanitize"
"$TMP/test-sanitize"
