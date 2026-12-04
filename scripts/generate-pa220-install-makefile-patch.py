#!/usr/bin/env python3
"""Generate the PA-220 K5 install-planner Makefile patch from the pinned source.

0014 (always applied): compiles the P7 read-only install planning library
(board/octeon/pa220/pa220_image.c, pa220_partition.c, pa220_install_plan.c)
into the board object so the web install layer (K5) can call it.  The anchor
is the pristine board COBJS line; the K5 web code in cmd_pa220_web.c
references these symbols, so 0014 must apply before the final link.

The unified diff is emitted by Git itself against a throwaway index so the
patch contains only this delta.  When the object list is already present the
script verifies the state instead of failing (build-pa220.sh calls it after
the patch loop).
"""
import argparse
import hashlib
import os
import pathlib
import subprocess
import sys
import tempfile

PIN = "801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8"
MAKEFILE = pathlib.Path("u-boot/board/octeon/pa220/Makefile")

MAKEFILE_ANCHOR = "COBJS\t= $(BOARD)_board.o\n"
MAKEFILE_NEW = ("COBJS\t= $(BOARD)_board.o pa220_image.o "
                "pa220_partition.o pa220_install_plan.o\n")


def run(root, *args, env=None):
    return subprocess.run(["git", "-C", str(root), *args], check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, env=env).stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-root", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    root = pathlib.Path(args.source_root).resolve()
    if run(root, "rev-parse", "HEAD").strip() != PIN:
        raise RuntimeError("source checkout is not the fixed PA-220 commit")
    output = pathlib.Path(args.output)
    makefile = root / MAKEFILE
    text = makefile.read_text()

    if "pa220_install_plan.o" in text:
        if MAKEFILE_NEW not in text:
            raise RuntimeError("board Makefile install entries are unexpected")
        print("K5_INSTALL_MAKEFILE_ALREADY_GENERATED=verified")
        return 0

    if MAKEFILE_ANCHOR not in text:
        raise RuntimeError("board Makefile COBJS anchor not found")

    with tempfile.TemporaryDirectory(prefix="pa220-k5-index-") as td:
        index_env = dict(os.environ)
        index_env["GIT_INDEX_FILE"] = str(pathlib.Path(td) / "index")
        run(root, "read-tree", "HEAD", env=index_env)
        run(root, "add", "--", str(MAKEFILE), env=index_env)

        makefile.write_text(text.replace(MAKEFILE_ANCHOR, MAKEFILE_NEW, 1))
        patch = run(root, "diff", "--no-ext-diff", "--no-renames",
                    "--binary", "--", str(MAKEFILE), env=index_env)
        if "pa220_install_plan.o" not in patch:
            raise RuntimeError("generated 0014 patch is incomplete")
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(patch + "\n")
        run(root, "apply", "-R", str(output))
        if "pa220_install_plan.o" in makefile.read_text():
            raise RuntimeError("reverse apply left the install objects behind")
        run(root, "apply", str(output))
        if "pa220_install_plan.o" not in makefile.read_text():
            raise RuntimeError("forward apply of 0014 failed")
        run(root, "apply", "-R", str(output))
    print("PA220_SOURCE_PIN=" + PIN)
    print("PATCH=" + str(output))
    print("PATCH_SHA256=" + hashlib.sha256(output.read_bytes()).hexdigest())
    print("INSTALL_MAKEFILE_APPLY_REVERSE_FORWARD=PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print("install makefile patch generation failed: " + str(exc),
              file=sys.stderr)
        sys.exit(1)
