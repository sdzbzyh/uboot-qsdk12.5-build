#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CC="${CC:-cc}"
"$CC" -DPA220_DHCPD_HOST_TEST -std=c99 -Wall -Wextra -Werror -pedantic \
  -I"$ROOT/u-boot/include" \
  "$ROOT/u-boot/net/pa220_dhcpd_adapter.c" \
  "$ROOT/tests/host/pa220_dhcpd_adapter/test.c" -o "$TMP/test"
"$TMP/test"
