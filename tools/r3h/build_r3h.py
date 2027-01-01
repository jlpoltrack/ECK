#!/usr/bin/env python3
"""Build helper for ECK R3HD11 firmware and the anti-brick dfu_jump probe image."""
from __future__ import annotations

import argparse
import glob
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Final

ROOT: Final[Path] = Path(__file__).resolve().parents[2]
TC_ROOT: Final[Path] = ROOT / ".cache" / "toolchain"


def find_exe(name: str, search_sub: str) -> str:
    matches = glob.glob(str(TC_ROOT / search_sub / "**" / name), recursive=True)
    return matches[0] if matches else name


def toolchain_env() -> tuple[str, str, str, dict[str, str]]:
    cmake = find_exe("cmake.exe", "cmake")
    ninja = find_exe("ninja.exe", "ninja")
    gcc = find_exe("arm-none-eabi-gcc.exe", "arm-gcc")
    if not os.path.isfile(gcc):
        sys.exit(f"arm-none-eabi-gcc not found under {TC_ROOT}")
    env = os.environ.copy()
    env["PATH"] = os.path.dirname(gcc) + os.pathsep + os.path.dirname(ninja) + os.pathsep + env.get("PATH", "")
    return cmake, ninja, gcc, env


def build_dfu_jump(gcc: str, env: dict[str, str], stock_rfb: Path) -> None:
    objcopy = str(Path(gcc).with_name("arm-none-eabi-objcopy.exe"))
    size_exe = str(Path(gcc).with_name("arm-none-eabi-size.exe"))
    st_dir = ROOT / "stm32" / "vendor" / "st"
    r3h_tools = ROOT / "tools" / "r3h"
    out_dir = ROOT / "build" / "r3h"
    out_dir.mkdir(parents=True, exist_ok=True)
    elf = out_dir / "dfu_jump.elf"
    raw_bin = out_dir / "dfu_jump.bin"
    out_rfb = out_dir / "dfu_jump_r3h.rfb"

    cmd = [
        gcc,
        "-mcpu=cortex-m0plus",
        "-mthumb",
        "-Os",
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-ffreestanding",
        "-ffunction-sections",
        "-DSTM32L072xx",
        f"-I{ROOT / 'stm32' / 'hybrid'}",
        f"-I{st_dir / 'cmsis_device_l0' / 'Include'}",
        f"-I{st_dir / 'cmsis_core' / 'Include'}",
        "-nostdlib",
        "-Wl,--gc-sections",
        "-T",
        str(r3h_tools / "dfu_jump.ld"),
        str(r3h_tools / "dfu_jump.c"),
        "-o",
        str(elf),
    ]
    subprocess.run(cmd, env=env, check=True)
    subprocess.run([objcopy, "-O", "binary", str(elf), str(raw_bin)], env=env, check=True)
    subprocess.run([size_exe, str(elf)], env=env, check=True)

    sys.path.insert(0, str(ROOT / "tools"))
    from make_hfb import wrap_r3h_from_stock  # noqa: E402

    rfb = wrap_r3h_from_stock(raw_bin.read_bytes(), str(stock_rfb))
    out_rfb.write_bytes(rfb)
    print(f"Generated {out_rfb}: {len(rfb)} bytes (dfu_jump raw={raw_bin.stat().st_size} B)")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--variant", default="r3h", choices=["r3h", "r3s", "classic", "hybrid"])
    ap.add_argument("--extra", default="")
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--dfu-jump", action="store_true", help="Also build build/r3h/dfu_jump_r3h.rfb")
    ap.add_argument(
        "--stock",
        default=str(ROOT / "backups" / "R3HD_verA017.rfb"),
        help="Stock R3HD .rfb used to wrap dfu_jump_r3h.rfb",
    )
    args = ap.parse_args()

    cmake, _ninja, gcc, env = toolchain_env()
    if args.dfu_jump:
        build_dfu_jump(gcc, env, Path(args.stock))
        return

    build_dir = ROOT / "build" / args.variant
    if args.clean and build_dir.is_dir():
        shutil.rmtree(build_dir)

    cfg = [
        cmake,
        "-G",
        "Ninja",
        "-S",
        str(ROOT / "stm32"),
        "-B",
        str(build_dir),
        "-DCMAKE_BUILD_TYPE=MinSizeRel",
        f"-DECK_VARIANT={args.variant}",
        f"-DECK_EXTRA_DEFINES={args.extra}",
        f"-DECK_PYTHON={sys.executable}",
    ]
    subprocess.run(cfg, env=env, check=True)
    subprocess.run([cmake, "--build", str(build_dir)], env=env, check=True)


if __name__ == "__main__":
    main()
