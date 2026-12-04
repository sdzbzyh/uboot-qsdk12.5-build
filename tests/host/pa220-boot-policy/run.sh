#!/usr/bin/env bash
# Run only on the disposable pinned source checkout after integration patches.
set -euo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd)
U=${PA220_UBOOT_DIR:-"$ROOT/external/pa220-openwrt/u-boot"}
PIN=801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8
[ "$(git -C "$U" rev-parse HEAD)" = "$PIN" ]
# The RAM-test undefs must be present in the board header.  A source-level
# grep (not a patch reverse-check) is used on purpose: later integration
# patches (0011, 0012) legitimately extend the same header region, which
# makes a git-apply reverse-check of 0008 context-fragile.  The macro checks
# below remain the semantic gate: they prove the undefs win over both the
# board defaults and command-line-predefined values.
for name in CONFIG_BOOTDELAY CONFIG_PREBOOT CONFIG_UPDATE_TFTP CONFIG_NETCONSOLE; do
  grep -q "^#undef $name\\b" "$U/include/configs/octeon_pa220.h" || {
    echo "FAIL: RAM-test undef missing for $name" >&2
    exit 1
  }
done
# Caller must already have configured the disposable source for octeon_pa220.
[ -f "$U/include/config.h" ] || { echo 'configure octeon_pa220 first' >&2; exit 1; }
MACROS=$(mktemp "${TMPDIR:-/tmp}/pa220-config-macros.XXXXXX")
trap 'rm -f "$MACROS"' EXIT
for mode in normal predefined; do
  flags=()
  if [ "$mode" = predefined ]; then
    flags=(-DCONFIG_BOOTDELAY=0 -DCONFIG_PREBOOT=1 -DCONFIG_UPDATE_TFTP=1 -DCONFIG_NETCONSOLE=1)
  fi
  ${CC:-cc} -w -dM -E -x c "${flags[@]}" -I"$U/include" -include "$U/include/config.h" /dev/null > "$MACROS"
  for name in CONFIG_BOOTDELAY CONFIG_PREBOOT CONFIG_UPDATE_TFTP CONFIG_NETCONSOLE; do
    if grep -q "^#define $name\\b" "$MACROS"; then
      echo "FAIL: $name remains enabled ($mode)" >&2
      exit 1
    fi
  done
  for name in CONFIG_ENV_IS_IN_SPI_FLASH CONFIG_CONSOLE_MUX CONFIG_OCTEON_PA220; do
    if ! grep -q "^#define $name\\b" "$MACROS"; then
      echo "FAIL: expected fixed target config $name ($mode)" >&2
      exit 1
    fi
  done
done
echo 'PA220 RAM-test configuration policy: PASS (not target compilation or device validation)'
