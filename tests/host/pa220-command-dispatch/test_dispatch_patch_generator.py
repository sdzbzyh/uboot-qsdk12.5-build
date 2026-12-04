#!/usr/bin/env python3
"""Regression test for the generated PA-220 command dispatcher gate."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
GEN = ROOT / "scripts/generate-pa220-p4-6-dhcpd-command-patch.py"
text = GEN.read_text()

# The board forwards the third token; do_pa220_web validates all subcommands.
assert '(argc == 2 || argc == 3) && !strcmp(argv[1], "web")' in text
assert 'U_BOOT_CMD(pa220, 3, 1, do_pa220,' in text
assert 'pa220 web [dhcpd|mgt-check|status|start|stop]' in text
print("PA220 command dispatcher generator: PASS (three-token web forwarding)")
