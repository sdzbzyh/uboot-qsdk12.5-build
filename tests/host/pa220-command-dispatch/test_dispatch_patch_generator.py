#!/usr/bin/env python3
"""Regression test for the generated PA-220 command dispatcher gate."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
GEN = ROOT / "scripts/generate-pa220-p4-6-dhcpd-command-patch.py"
text = GEN.read_text()

# The board dispatcher must pass both web subcommands to do_pa220_web().
assert '!strcmp(argv[2], "dhcpd")' in text, (
    "dispatcher replacement must accept dhcpd")
assert '!strcmp(argv[2], "mgt-check")' in text, (
    "dispatcher replacement must accept mgt-check")
assert 'U_BOOT_CMD(pa220, 3, 1, do_pa220,' in text, (
    "command maxargs must permit three-token PA220 commands")
assert '"pa220 web [dhcpd|mgt-check]' in text, (
    "help text must document the read-only preflight")
assert '!strcmp(argv[2], "mgt-check")' in text, (
    "generated patch assertions must cover mgt-check")
print("PA220 command dispatcher generator: PASS (web, dhcpd, mgt-check)")
