#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CC="${CC:-cc}"
"$CC" -std=c99 -Wall -Wextra -Werror -pedantic -I"$ROOT/u-boot/include/net" \
  "$ROOT/u-boot/net/pa220_dhcpd_core.c" \
  "$ROOT/tests/host/pa220_dhcpd_core/test.c" -o "$TMP/test"
"$TMP/test"
