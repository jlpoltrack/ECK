#!/usr/bin/env python3
"""cppcheck and clang-tidy on ECK's own STM32 sources (not vendor/ or the FreeRTOS port).

Usage: static_analysis.py [VARIANT ...]   (default: every build/<variant> with a compile database)
Build the variants first (./build.sh): each run uses build/<variant>/compile_commands.json and
its generated vial_definition.h. Needs cppcheck on PATH; clang-tidy defaults to the pinned
PyPI build through uvx, override with CLANG_TIDY. Checks: .clang-tidy; exit 1 on any finding.
"""
import concurrent.futures
import json
import os
import pathlib
import shlex
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
CLANG_TIDY = shlex.split(os.environ.get("CLANG_TIDY", "uvx --from clang-tidy==23.1.6 clang-tidy"))
SKIP = ("/vendor/", "/freertos_port/")
JOBS = os.cpu_count() or 4
TIMEOUT = 600
# cppcheck doesn't know GCC's predefined macros; CMSIS and TinyUSB stop with #error without them
CPPCHECK_DEFS = ["-D__GNUC__=15", "-D__GNUC_MINOR__=3", "-D__arm__", "-D__thumb__",
                 "-D__ARM_ARCH_6M__", "-D__ARM_ARCH=6"]


def own_entries(variant):
    db = json.loads((ROOT / "build" / variant / "compile_commands.json").read_text())
    return [e for e in db if not any(s in e["file"] for s in SKIP)]


def gcc_includes(entry):
    """GCC's newlib and built-in header folders, so clang parses the same headers."""
    gcc = shlex.split(entry["command"])[0]
    out = lambda *a: subprocess.run([gcc, *a], capture_output=True, text=True, check=True, timeout=60).stdout.strip()
    return [f"-isystem{out('-print-sysroot')}/include", f"-isystem{out('-print-file-name=include')}"]


def cppcheck(db_dir):
    cmd = ["cppcheck", f"--project={db_dir}/compile_commands.json", f"-j{JOBS}", "--quiet",
           "--enable=warning,style,performance,portability", "--inline-suppr", "--error-exitcode=1",
           "--platform=arm32-wchar_t4", "--suppress=missingIncludeSystem", "--suppress=unusedFunction",
           "--suppress=*:*/vendor/*", "--suppress=*:*/freertos_port/*",
           "--template={file}:{line}: cppcheck {severity}/{id}: {message}", *CPPCHECK_DEFS]
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=TIMEOUT)
    return p.returncode, (p.stdout + p.stderr).strip()


def clang_tidy(db_dir, files, includes):
    extra = ["--extra-arg=--target=arm-none-eabi", "--extra-arg=-nostdinc",
             "--extra-arg=-Wno-unknown-warning-option"] + [f"--extra-arg={i}" for i in includes]

    def one(f):
        p = subprocess.run([*CLANG_TIDY, "-p", str(db_dir), "--quiet", *extra, f],
                           capture_output=True, text=True, timeout=TIMEOUT)
        return p.returncode, p.stdout.strip()

    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        results = list(pool.map(one, files))
    return max(r for r, _ in results), "\n".join(o for _, o in results if o)


def main(variants):
    if not variants:
        variants = sorted(p.parent.name for p in (ROOT / "build").glob("*/compile_commands.json"))
    if not variants:
        sys.exit("no build/<variant>/compile_commands.json: run ./build.sh <variant> first")
    failed = False
    for v in variants:
        entries = own_entries(v)
        db_dir = ROOT / "build" / v / "analysis"
        db_dir.mkdir(exist_ok=True)
        (db_dir / "compile_commands.json").write_text(json.dumps(entries, indent=1))
        for name, run in (("cppcheck", lambda: cppcheck(db_dir)),
                          ("clang-tidy", lambda: clang_tidy(db_dir, [e["file"] for e in entries], gcc_includes(entries[0])))):
            t = time.time()
            code, out = run()
            print(f"{v} {name}: {len(entries)} files, {time.time() - t:.1f} s, {'FAIL' if code else 'ok'}", flush=True)
            if code:
                failed = True
                print(out, flush=True)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main(sys.argv[1:])
