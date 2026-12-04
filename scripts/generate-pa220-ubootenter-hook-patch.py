#!/usr/bin/env python3
"""Generate the PA-220 P9-1 ubootenter abort-hook patch from the pinned source.

0011 (always applied): abortboot hooks in main.c + CONFIG_PA220_UBOOTENTER.
0012 (PA220_PRODUCT_BUILD=1 only): restores a bounded autoboot window.

The unified diff is emitted by Git itself; hunk counts are never authored.
Run against a checkout of the pinned PA-220 commit with patches 0001-0010
applied (build-pa220.sh order).  A throwaway index stages the already-patched
files first, so the emitted diff contains only this generator's delta.  When
the hook is already applied the script verifies the state and reports success
instead of failing.
"""
import argparse
import hashlib
import os
import pathlib
import subprocess
import sys
import tempfile

PIN = "801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8"
MAIN = pathlib.Path("u-boot/common/main.c")
CONFIG = pathlib.Path("u-boot/include/configs/octeon_pa220.h")
NET_MAKEFILE = pathlib.Path("u-boot/net/Makefile")

MAIN_INCLUDE_ANCHOR = """#ifdef CONFIG_OCTEON_PA220
#include <net/pa220_maintenance.h>
#endif
"""
MAIN_INCLUDE_NEW = """#ifdef CONFIG_OCTEON_PA220
#include <net/pa220_maintenance.h>
#endif
#ifdef CONFIG_OCTEON_PA220
#include <net/pa220_ubootenter.h>
#endif
"""
MAIN_LOOP_ANCHOR = """\t\t\tudelay(10000);
\t\t} while (!abort && get_timer(ts) < 1000);
"""
MAIN_LOOP_NEW = """#ifdef CONFIG_OCTEON_PA220
\t\t\tif (pa220_ubootenter_poll()) {
\t\t\t\tabort = 1;
\t\t\t\tbootdelay = 0;
\t\t\t\tbreak;
\t\t\t}
#endif
\t\t\tudelay(10000);
\t\t} while (!abort && get_timer(ts) < 1000);
"""
MAIN_DISPATCH_ANCHOR = """static int abortboot(int bootdelay)
{
#ifdef CONFIG_AUTOBOOT_KEYED
\treturn abortboot_keyed(bootdelay);
#else
\treturn abortboot_normal(bootdelay);
#endif
}
"""
MAIN_DISPATCH_NEW = """static int abortboot(int bootdelay)
{
\tint abort;
#ifdef CONFIG_AUTOBOOT_KEYED
\tabort = abortboot_keyed(bootdelay);
#else
\tabort = abortboot_normal(bootdelay);
#endif
#ifdef CONFIG_OCTEON_PA220
\tpa220_ubootenter_window_end(abort);
#endif
\treturn abort;
}
"""
CONFIG_ANCHOR = "#undef CONFIG_NETCONSOLE\n"
CONFIG_NEW = """#undef CONFIG_NETCONSOLE
/*
 * P9-1: uBootEnter-compatible network abort listener (patch 0011).
 * The listener and the abortboot hooks stay inert unless autoboot is
 * compiled in: RAM-test builds (patch 0008) undefine CONFIG_BOOTDELAY so
 * the module falls back to stubs; the product build (patch 0012, applied
 * only with PA220_PRODUCT_BUILD=1) restores a bounded autoboot window.
 */
#define CONFIG_PA220_UBOOTENTER 1
"""
# Anchor is the tcp_ipv4_tx.o entry added by patch 0005; present in both the
# RAM-test and product patch chains when 0011 is applied.
NET_MAKEFILE_ANCHOR = "COBJS-$(CONFIG_CMD_NET)  += tcp_ipv4_tx.o\n"
NET_MAKEFILE_NEW = ("COBJS-$(CONFIG_CMD_NET)  += tcp_ipv4_tx.o\n"
                    "COBJS-$(CONFIG_CMD_NET)  += pa220_ubootenter.o\n")

PRODUCT_ANCHOR = "#define CONFIG_PA220_UBOOTENTER 1\n"
PRODUCT_NEW = """#define CONFIG_PA220_UBOOTENTER 1
/*
 * P9-1 product build (patch 0012, applied only with PA220_PRODUCT_BUILD=1).
 * Restore the bounded autoboot window that the uBootEnter listener can
 * interrupt: the pinned board delay is 2 seconds; 5 seconds leaves the
 * maintenance PC tool enough retry attempts after Ethernet link-up while
 * keeping power-on boot acceptably fast.  0008's other removals (PREBOOT,
 * UPDATE_TFTP, NETCONSOLE) stay removed in the product build.
 */
#define CONFIG_BOOTDELAY 5
"""


def run(root, *args, env=None):
    return subprocess.run(["git", "-C", str(root), *args], check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, env=env).stdout


def replace_once(text, old, new, label):
    if text.count(old) != 1:
        raise RuntimeError("%s anchor count=%d" % (label, text.count(old)))
    return text.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-root", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--product-output",
                        help="also write the product autoboot-window patch")
    args = parser.parse_args()
    root = pathlib.Path(args.source_root).resolve()
    if run(root, "rev-parse", "HEAD").strip() != PIN:
        raise RuntimeError("source checkout is not the fixed PA-220 commit")
    main_path = root / MAIN
    config_path = root / CONFIG
    main_text = main_path.read_text()
    config_text = config_path.read_text()
    output = pathlib.Path(args.output)
    product_output = (pathlib.Path(args.product_output)
                      if args.product_output else None)

    with tempfile.TemporaryDirectory(prefix="pa220-p9-index-") as td:
        index_env = dict(os.environ)
        index_env["GIT_INDEX_FILE"] = str(pathlib.Path(td) / "index")

        def git(*cmd):
            return run(root, *cmd, env=index_env)

        # Stage the current content of the two files so later git diff calls
        # emit only this generator's delta, never the 0001-0010 hunks that
        # build-pa220.sh applied before calling us.
        git("read-tree", "HEAD")
        git("add", "--", str(MAIN), str(CONFIG), str(NET_MAKEFILE))

        def diff_files():
            return run(root, "diff", "--no-ext-diff", "--no-renames",
                       "--binary", "--", str(MAIN), str(CONFIG),
                       str(NET_MAKEFILE), env=index_env)

        if "pa220_ubootenter_poll" in main_text:
            # The committed 0011 is already applied; verify instead of regenerate.
            for marker in ("pa220_ubootenter_window_end", "pa220_ubootenter.h"):
                if marker not in main_text:
                    raise RuntimeError("main.c hook is incomplete: missing "
                                       + marker)
            if "CONFIG_PA220_UBOOTENTER" not in config_text:
                raise RuntimeError("CONFIG_PA220_UBOOTENTER define missing")
            print("P9_1_HOOK_ALREADY_GENERATED=verified")
        else:
            main_text = replace_once(main_text, MAIN_INCLUDE_ANCHOR,
                                     MAIN_INCLUDE_NEW, "main include")
            main_text = replace_once(main_text, MAIN_LOOP_ANCHOR,
                                     MAIN_LOOP_NEW, "abortboot poll")
            main_text = replace_once(main_text, MAIN_DISPATCH_ANCHOR,
                                     MAIN_DISPATCH_NEW, "abortboot dispatch")
            config_text = replace_once(config_text, CONFIG_ANCHOR, CONFIG_NEW,
                                       "ubootenter define")
            net_mk_text = (root / NET_MAKEFILE).read_text()
            net_mk_text = replace_once(net_mk_text, NET_MAKEFILE_ANCHOR,
                                       NET_MAKEFILE_NEW, "net makefile object")
            main_path.write_text(main_text)
            config_path.write_text(config_text)
            (root / NET_MAKEFILE).write_text(net_mk_text)
            patch = diff_files()
            for required in ("pa220_ubootenter_poll",
                             "pa220_ubootenter_window_end",
                             "CONFIG_PA220_UBOOTENTER", "pa220_ubootenter.h",
                             "pa220_ubootenter.o"):
                if required not in patch:
                    raise RuntimeError("generated 0011 patch omitted "
                                       + required)
            if "saveenv" in patch:
                raise RuntimeError("0011 must not touch persistent state")
            output.parent.mkdir(parents=True, exist_ok=True)
            output.write_text(patch + "\n")
            # Prove the committed patch round-trips against this exact tree.
            run(root, "apply", "-R", str(output))
            if "pa220_ubootenter_poll" in main_path.read_text() or \
                    "pa220_ubootenter.o" in (root / NET_MAKEFILE).read_text():
                raise RuntimeError("reverse apply left hook code behind")
            run(root, "apply", str(output))
            if "pa220_ubootenter_poll" not in main_path.read_text():
                raise RuntimeError("forward apply of 0011 failed")
            print("PA220_SOURCE_PIN=" + PIN)
            print("PATCH=" + str(output))
            print("PATCH_SHA256=" +
                  hashlib.sha256(output.read_bytes()).hexdigest())
            print("HOOK_APPLY_REVERSE_FORWARD=PASS")
            # Re-stage the post-0011 files so the product diff stays clean.
            git("add", "--", str(MAIN), str(CONFIG), str(NET_MAKEFILE))

        config_text = config_path.read_text()
        if "CONFIG_BOOTDELAY 5" in config_text:
            if not product_output:
                raise RuntimeError("--product-output is required: the product "
                                   "patch exists in the source tree")
            existing = pathlib.Path(product_output)
            if not existing.is_file() or \
                    "CONFIG_BOOTDELAY 5" not in existing.read_text():
                raise RuntimeError("product autoboot window is applied but "
                                   "0012 content does not match")
            print("P9_1_PRODUCT_PATCH_ALREADY_GENERATED=verified")
        elif "CONFIG_PA220_UBOOTENTER 1" not in config_text:
            raise RuntimeError("0011 must be applied before generating 0012")
        else:
            if not product_output:
                raise RuntimeError("--product-output is required to emit 0012")
            config_text = replace_once(config_text, PRODUCT_ANCHOR,
                                       PRODUCT_NEW, "product bootdelay")
            config_path.write_text(config_text)
            product_patch = diff_files()
            if "CONFIG_BOOTDELAY 5" not in product_patch or \
                    "CONFIG_PA220_UBOOTENTER" not in product_patch:
                raise RuntimeError("generated 0012 patch is incomplete")
            product_output.parent.mkdir(parents=True, exist_ok=True)
            product_output.write_text(product_patch + "\n")
            run(root, "apply", "-R", str(product_output))
            run(root, "apply", str(product_output))
            run(root, "apply", "-R", str(product_output))
            print("PRODUCT_PATCH=" + str(product_output))
            print("PRODUCT_PATCH_SHA256=" +
                  hashlib.sha256(product_output.read_bytes()).hexdigest())
            print("PRODUCT_APPLY_REVERSE_FORWARD=PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print("ubootenter hook patch generation failed: " + str(exc),
              file=sys.stderr)
        sys.exit(1)
