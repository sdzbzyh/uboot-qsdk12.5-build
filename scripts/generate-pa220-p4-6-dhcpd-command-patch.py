#!/usr/bin/env python3
"""Generate the P4-6 PA-220 MGT DHCP command-dispatch patch from pinned source."""
import argparse
import hashlib
import pathlib
import subprocess
import sys

PIN = "801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8"
BOARD = pathlib.Path("u-boot/board/octeon/pa220/pa220_board.c")


def run(root, *args):
    return subprocess.run(["git", "-C", str(root), *args], check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True).stdout.strip()


def replace_once(path, old, new):
    data = path.read_text()
    if new in data:
        return
    if data.count(old) != 1:
        raise RuntimeError(f"{path}: expected exactly one anchor {old!r}")
    path.write_text(data.replace(old, new, 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-root", required=True)
    ap.add_argument("--output", required=True)
    args = ap.parse_args()
    root = pathlib.Path(args.source_root).resolve()
    if run(root, "rev-parse", "HEAD") != PIN:
        raise RuntimeError("source checkout is not the fixed PA-220 commit")
    board = root / BOARD
    if not board.is_file():
        raise RuntimeError("P5-2C board command patch must be applied first")
    replace_once(
        board,
        'if (argc == 2 && !strcmp(argv[1], "web"))',
        'if ((argc == 2 || (argc == 3 &&\\n'
        '    (!strcmp(argv[2], "dhcpd") || !strcmp(argv[2], "mgt-check")))) &&\\n'
        '    !strcmp(argv[1], "web"))'
    )
    replace_once(board, 'U_BOOT_CMD(pa220, 2, 1, do_pa220,',
                 'U_BOOT_CMD(pa220, 3, 1, do_pa220,')
    replace_once(
        board,
        '#define PA220_WEB_HELP "\\npa220 web     - run the foreground TCP/Web lifecycle"',
        '#define PA220_WEB_HELP "\\npa220 web [dhcpd|mgt-check] - HTTP service; dhcpd enables MGT DHCP, mgt-check is read-only"'
    )
    patch = run(root, "diff", "--no-ext-diff", "--no-renames", "--binary",
                "--", str(BOARD))
    if not patch:
        raise RuntimeError("generated command-dispatch patch is unexpectedly empty")
    output = pathlib.Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(patch + "\\n")
    for required in ("U_BOOT_CMD(pa220, 3",
                     '!strcmp(argv[2], "dhcpd")',
                     '!strcmp(argv[2], "mgt-check")',
                     "PA220_WEB_HELP"):
        if required not in patch:
            raise RuntimeError(f"generated patch omitted {required}")
    print(f"PIN={PIN}")
    print(f"PATCH={output}")
    print(f"PATCH_SHA256={hashlib.sha256(output.read_bytes()).hexdigest()}")
    print("COMMANDS=pa220 web; pa220 web dhcpd; pa220 web mgt-check")
    print("DIFF_GENERATED_BY=git diff --binary")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print(f"DHCP command patch generation failed: {exc}", file=sys.stderr)
        sys.exit(1)
