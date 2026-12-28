#!/usr/bin/env python3
"""Read-only probe for a stock REALFORCE R3 Hybrid (R3HD11, VID 0x0853 PID 0x0303).

Sends ONLY read-only vendor HID queries on interface 2 (usage page 0xFF00):
  - CMD 0x02: device model string & stock firmware version
  - CMD 0xC5: live raw capacitive ADC sensor reading for a few key indices

Never writes to ROM/RAM or triggers firmware updates.
Requires: pip install hidapi
"""
import argparse
import struct
import sys

try:
    import hid
except ImportError:
    sys.exit("hidapi is not installed. Run: .venv\\Scripts\\python.exe -m pip install hidapi")

TOPRE_VID = 0x0853
R3HD_PID = 0x0303


def find_device(pid=R3HD_PID):
    for d in hid.enumerate(TOPRE_VID):
        if pid is not None and d["product_id"] != pid:
            continue
        if d.get("usage_page") == 0xFF00:
            return d
    return None


def transact(dev, cmd, payload=b"", timeout_ms=500):
    pkt = bytearray(65)
    pkt[0] = 0x00
    pkt[1] = 0xAA
    pkt[2] = 0xAA
    pkt[3] = cmd
    pkt[4] = 0x00
    pkt[5] = len(payload)
    pkt[6 : 6 + len(payload)] = payload
    dev.write(bytes(pkt))
    resp = bytes(dev.read(64, timeout_ms=timeout_ms))
    if len(resp) < 6 or resp[0:2] != b"\x55\x55" or resp[2] != cmd:
        raise RuntimeError(f"unexpected reply for cmd {cmd:#04x}: {resp[:16].hex()}")
    return resp[3], resp[6 : 6 + resp[5]]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--any-topre", action="store_true", help="Match any Topre PID instead of 0x0303 only")
    ap.add_argument("--scan-c5", action="store_true", help="Read live 0xC5 raw sensor values for indices 0..127")
    args = ap.parse_args()

    info = find_device(None if args.any_topre else R3HD_PID)
    if info is None:
        sys.exit("No Topre R3HD11 vendor HID interface (0853:0303, usage_page 0xFF00) found over USB.")

    print(f"Found: {info.get('product_string')} (VID={info['vendor_id']:#06x} PID={info['product_id']:#06x})")
    dev = hid.device()
    dev.open_path(info["path"])
    try:
        st, data = transact(dev, 0x02)
        print(f"CMD 0x02 status={st:#04x} raw={data.hex()} ascii={data[:8]!r}")
        if args.scan_c5:
            active = []
            for idx in range(128):
                st, payload = transact(dev, 0xC5, bytes([idx]))
                if st == 0 and len(payload) >= 24:
                    state = payload[0]
                    vals = struct.unpack(">11H", payload[2:24])
                    cur, base = vals[0], vals[1]
                    if cur > 0:
                        active.append((idx, idx // 8, idx % 8, state, cur, base, cur - base))
            print(f"Active C5 sensor slots: {len(active)}")
            if active:
                curs = [x[4] for x in active]
                bases = [x[5] for x in active]
                print(f"  current range: {min(curs)}..{max(curs)}, baseline range: {min(bases)}..{max(bases)}")
                for row in active[:12]:
                    print(f"  idx={row[0]:3d} (col={row[1]:2d}, row={row[2]}) state={row[3]} cur={row[4]} base={row[5]} delta={row[6]}")
    finally:
        dev.close()


if __name__ == "__main__":
    main()
