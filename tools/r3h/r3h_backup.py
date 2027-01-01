#!/usr/bin/env python3
"""Backup, wrap, verify, and flash helper for REALFORCE R3 Hybrid US TKL (R3HD11).

Supports 282,672-byte R3 Hybrid .rfb containers (STM32 Bank 2 + nRF52 S132/app + R3HD#### trailer).
Never modifies Bank 1 (Topre's updater) or writes to an HHKB in ST DFU mode (checks Topre Bank 1).
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time
from enum import StrEnum
from pathlib import Path
from typing import Final, Protocol, TypedDict, assert_never

ROOT: Final[Path] = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from make_hfb import compute_crc16_mcrf4xx as crc16  # noqa: E402
from make_hfb import wrap_r3h_from_stock  # noqa: E402

TOPRE_VID: Final[int] = 0x0853
R3HD_PID: Final[int] = 0x0303
R3H_RFB_SIZE: Final[int] = 282672
SECTION: Final[int] = 0x10000
NRF_OFFSET: Final[int] = 0x10020
NRF_END: Final[int] = 0x45020
TAG_WORD: Final[int] = 0x080817E0
DFU_ID: Final[str] = "0483:df11"
HYBRID_SETTLE_SEC: Final[int] = 15
READS: Final[tuple[tuple[str, int, int, int], ...]] = (
    ("eeprom.bin", 2, 0x08080000, 0x1800),
    ("bank1.bin", 0, 0x08000000, SECTION),
    ("bank2.bin", 0, 0x08010000, SECTION),
)


class HidDeviceInfo(TypedDict, total=False):
    path: bytes
    vendor_id: int
    product_id: int
    usage_page: int
    usage: int
    product_string: str


class ReportTransport(Protocol):
    def send_report(self, data: bytes) -> int: ...
    def read_report(self, timeout_ms: int = 5000) -> bytes: ...


class Command(StrEnum):
    VERIFY = "verify"
    WRAP = "wrap"
    INSTALL = "install"
    READ = "read"
    RESTORE = "restore"
    FLASH = "flash"


def find_dfu_util() -> str:
    cached = ROOT / ".cache" / "toolchain" / "dfu-util" / "dfu-util.exe"
    if cached.is_file():
        return str(cached)
    found = shutil.which("dfu-util")
    if found:
        return found
    sys.exit("dfu-util not found in .cache/toolchain/dfu-util/ or PATH")


def ensure_dfu_on_path() -> str:
    exe = find_dfu_util()
    exe_dir = str(Path(exe).parent)
    if exe_dir not in os.environ.get("PATH", ""):
        os.environ["PATH"] = exe_dir + os.pathsep + os.environ.get("PATH", "")
    return exe


def check_r3h_rfb(data: bytes) -> str:
    if len(data) != R3H_RFB_SIZE:
        sys.exit(f"expected a {R3H_RFB_SIZE}-byte R3H .rfb, got {len(data)} bytes")
    if int.from_bytes(data[0:2], "little") != crc16(data[2:]):
        sys.exit("outer CRC-16 mismatch")
    if int.from_bytes(data[2:4], "little") != crc16(data[4 : 4 + SECTION]):
        sys.exit("STM32 Bank 2 inner CRC-16 mismatch")
    nrf = data[NRF_OFFSET:NRF_END]
    if data[0x10010:0x10020] != hashlib.md5(nrf).digest():
        sys.exit("nRF52 MD5 mismatch")
    sp, reset = (int.from_bytes(data[4 + i : 8 + i], "little") for i in (0, 4))
    if not (0x20000000 <= sp <= 0x20005000 and 0x08010000 <= reset < 0x08020000 and (reset & 1)):
        sys.exit(f"bad STM32 vectors: SP={sp:#010x}, reset={reset:#010x}")
    model = data[NRF_END : NRF_END + 8].decode("ascii", errors="replace")
    if not model.startswith("R3HD"):
        sys.exit(f"unexpected model tag {model!r} (expected R3HD####)")
    return model


def verify(path: str) -> None:
    data = Path(path).read_bytes()
    model = check_r3h_rfb(data)
    ver = data[NRF_END + 8 : NRF_END + 12].hex()
    print(f"OK: {path}")
    print(f"  size={len(data)} B, model={model!r}, version_bcd={ver}")
    print(
        f"  outer_crc=0x{int.from_bytes(data[0:2], 'little'):04x}, "
        f"stm32_crc=0x{int.from_bytes(data[2:4], 'little'):04x}"
    )
    print(f"  nrf_md5={data[0x10010:0x10020].hex()}")


def wrap(stock_path: str, image_path: str, out_path: str) -> None:
    raw_bin = Path(image_path).read_bytes()
    out = wrap_r3h_from_stock(raw_bin, stock_path)
    check_r3h_rfb(out)
    Path(out_path).write_bytes(out)
    verify(out_path)


def find_r3h_stock(product_id: int | None = None) -> HidDeviceInfo | None:
    import hid

    for d in hid.enumerate(TOPRE_VID):
        if product_id is not None and d["product_id"] != product_id:
            continue
        if d.get("usage_page") == 0xFF00:
            return d
    return None


def find_r3h_eck() -> HidDeviceInfo | None:
    from via_hid import hid_module

    for d in hid_module().enumerate():
        if (
            d.get("usage_page") == 0xFF60
            and d.get("usage") == 0x61
            and d.get("vendor_id") == 0xCAFE
            and d.get("product_id") == 0x4013
        ):
            return d
    return None


def query_r3h_model(kbd: ReportTransport) -> tuple[str, str]:
    kbd.send_report(b"\xaa\xaa\x02\x00\x00\x00")
    resp = kbd.read_report(timeout_ms=3000)
    if not resp.startswith(b"\x55\x55\x02"):
        sys.exit(f"unexpected CMD 0x02 response: {resp[:16].hex()}")
    plen = resp[5]
    payload = resp[6 : 6 + plen]
    model = payload[:6].decode("ascii", errors="replace").strip("\x00 ")
    ver = payload[8:12].hex() if len(payload) >= 12 else ""
    return model, ver


def install(path: str) -> None:
    import hhkb_flasher as flasher

    data = Path(path).read_bytes()
    check_r3h_rfb(data)
    flasher.find_hhkb_device = find_r3h_stock
    dev = find_r3h_stock(R3HD_PID) or find_r3h_stock(None)
    if dev is None:
        sys.exit("no Topre R3HD vendor interface (VID 0x0853, usage page 0xFF00) found")
    print(f"found {dev.get('product_string')} (PID {dev['product_id']:#06x})")
    with flasher.HHKBDevice(dev) as kbd:
        model, ver = query_r3h_model(kbd)
        print(f"model={model!r}, version_bcd={ver}")
        if model and not model.startswith("R3HD"):
            sys.exit(f"refusing to flash R3HD image onto non-R3HD keyboard ({model!r})")
        ok = kbd.flash_firmware(data, progress_cb=flasher.print_progress)
    print(f"\nfinal command {'acknowledged' if ok else 'not acknowledged'}")
    for remaining in range(HYBRID_SETTLE_SEC, 0, -1):
        sys.stdout.write(f"\rDo not unplug: waiting for Bank 1 / nRF52 settle ({remaining:2d}s)")
        sys.stdout.flush()
        time.sleep(1)
    print("\rSettle wait finished.                                               ")


def dfu_present() -> bool:
    exe = ensure_dfu_on_path()
    r = subprocess.run([exe, "-l", "-d", DFU_ID], capture_output=True, text=True, timeout=10)
    return "Found DFU" in r.stdout


def read_backup(out_dir: str) -> None:
    exe = ensure_dfu_on_path()
    for _ in range(60):
        if dfu_present():
            break
        time.sleep(0.5)
    else:
        sys.exit("ST DFU loader (0483:df11) did not appear (check WinUSB driver via Zadig)")
    os.makedirs(out_dir, exist_ok=True)
    for name, alt, addr, n in READS:
        with tempfile.TemporaryDirectory() as d:
            tmp = os.path.join(d, "r.bin")
            r = subprocess.run(
                [exe, "-d", DFU_ID, "-a", str(alt), "-s", f"{addr:#010x}:{n}", "-U", tmp],
                capture_output=True,
                text=True,
                timeout=120,
            )
            if r.returncode != 0:
                sys.exit(f"{name}: dfu-util failed:\n{r.stdout}{r.stderr}")
            data = Path(tmp).read_bytes()
        if len(data) != n:
            sys.exit(f"{name}: read {len(data)} bytes, expected {n}")
        Path(out_dir, name).write_bytes(data)
        print(f"saved {os.path.join(out_dir, name)} ({n} bytes)")


def restore_dfu(path: str) -> None:
    ensure_dfu_on_path()
    import hybrid_update as dfu

    data = Path(path).read_bytes()
    check_r3h_rfb(data)
    if not dfu_present():
        sys.exit("ST DFU loader (0483:df11) not found")
    bank1 = dfu.read(0, 0x08000000, SECTION)
    if b"Topre" not in bank1:
        sys.exit("Bank 1 does not contain Topre updater (wrong keyboard in DFU?); nothing written.")
    image = data[4 : 4 + SECTION]
    word = bytearray(dfu.read(2, TAG_WORD, 4))
    word[2:4] = b"\x00\x00"
    dfu.write_verified(2, TAG_WORD, bytes(word), "Bank 2 CRC tag cleared")
    dfu.write_verified(0, 0x08010000, image, "Bank 2")
    word[2:4] = crc16(image).to_bytes(2, "little")
    dfu.write_verified(2, TAG_WORD, bytes(word), f"Bank 2 CRC tag ({crc16(image):#06x})")
    dfu.leave()


def flash(path: str) -> None:
    from via_hid import hid_module

    if dfu_present():
        restore_dfu(path)
        return
    if find_r3h_stock(R3HD_PID) is not None or find_r3h_stock(None) is not None:
        install(path)
        return
    dev = find_r3h_eck()
    if dev is None:
        sys.exit("no R3HD11 found: not on stock firmware, ECK (cafe:4013), or ST DFU (0483:df11)")
    h = hid_module().device()
    h.open_path(dev["path"])
    try:
        h.write(b"\x00\x0b" + bytes(31))
    except OSError as exc:
        print(f"bootloader jump write ended during disconnect ({exc})")
    h.close()
    for _ in range(50):
        time.sleep(0.2)
        if dfu_present():
            restore_dfu(path)
            return
    sys.exit("keyboard did not reappear as ST DFU (0483:df11)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser(Command.VERIFY).add_argument("file")
    w = sub.add_parser(Command.WRAP)
    w.add_argument("stock")
    w.add_argument("image")
    w.add_argument("out")
    sub.add_parser(Command.INSTALL).add_argument("file")
    sub.add_parser(Command.READ).add_argument("dir")
    sub.add_parser(Command.RESTORE).add_argument("file")
    sub.add_parser(Command.FLASH).add_argument("file")
    args = ap.parse_args()
    match Command(args.cmd):
        case Command.VERIFY:
            verify(args.file)
        case Command.WRAP:
            wrap(args.stock, args.image, args.out)
        case Command.INSTALL:
            install(args.file)
        case Command.READ:
            read_backup(args.dir)
        case Command.RESTORE:
            restore_dfu(args.file)
        case Command.FLASH:
            flash(args.file)
        case unreachable:
            assert_never(unreachable)


if __name__ == "__main__":
    main()
