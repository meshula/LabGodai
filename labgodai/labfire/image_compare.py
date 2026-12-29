#!/usr/bin/env python3
"""Tolerance-based PNG still comparison for LabFire smoke/evidence.

LabFire's Metal scene+post path is deterministic for probes/state, but two
rendered stills from separate processes can differ by a handful of 8-bit LSBs
from GPU float/auto-exposure drift (see docs/dragon.md, "Determinism policy").
Exact file/pixel SHA equality is too strict for stills; this checker accepts a
pair when perceptual fidelity is high:

  PSNR >= psnr-min (default 48 dB), pixel-diff ratio <= diff-ratio-max
  (default 1%), and max channel diff <= max-diff (default 128).

Usage:
  image_compare.py A.png B.png [--psnr-min 48] [--diff-ratio-max 0.01]
                  [--max-diff 128] [--quiet]

Exit 0 on pass, 1 on mismatch/failure. Prints one metrics line on stdout.
Only the Python standard library is required (8-bit RGB/RGBA PNG, no interlace).
"""
from __future__ import annotations

import argparse
import math
import struct
import sys
import zlib
from pathlib import Path


def read_png(path):
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    off = 8
    w = h = depth = ctype = interlace = None
    idat = bytearray()
    while off + 8 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, off)
        off += 8
        chunk = data[off:off + length]
        off += length + 4
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
        elif kind == b"IDAT":
            idat.extend(chunk)
        elif kind == b"IEND":
            break
    if depth != 8 or interlace != 0 or ctype not in (2, 6):
        raise ValueError(f"unsupported PNG depth={depth} color={ctype} interlace={interlace}")
    bpp = 3 if ctype == 2 else 4
    raw = zlib.decompress(bytes(idat))
    stride = w * bpp
    out = bytearray(h * stride)
    prev = bytearray(stride)
    pos = 0
    for y in range(h):
        filt = raw[pos]
        pos += 1
        row = bytearray(raw[pos:pos + stride])
        pos += stride
        if filt == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif filt == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif filt == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif filt == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        elif filt != 0:
            raise ValueError(f"unknown PNG filter {filt}")
        out[y * stride:(y + 1) * stride] = row
        prev = row
    return w, h, bpp, out


def compare(pa, pb):
    wa, ha, ba, da = read_png(pa)
    wb, hb, bb, db = read_png(pb)
    if (wa, ha) != (wb, hb):
        raise ValueError(f"dimension mismatch {wa}x{ha} vs {wb}x{hb}")
    # Compare RGB channels only; alpha is opaque in LabFire captures.
    if ba == bb == 4:
        a = memoryview(da)[0::4], memoryview(da)[1::4], memoryview(da)[2::4]
        b = memoryview(db)[0::4], memoryview(db)[1::4], memoryview(db)[2::4]
    elif ba == bb == 3:
        a = memoryview(da)[0::3], memoryview(da)[1::3], memoryview(da)[2::3]
        b = memoryview(db)[0::3], memoryview(db)[1::3], memoryview(db)[2::3]
    else:
        raise ValueError(f"channel mismatch {ba} vs {bb}")
    sq = 0
    max_diff = 0
    diff_pixels = 0
    diff_gt8 = 0
    n = wa * ha
    # Per-pixel loop in Python: acceptable for smoke/evidence still sizes.
    r0, g0, b0 = a
    r1, g1, b1 = b
    for i in range(n):
        dr = r0[i] - r1[i]
        dg = g0[i] - g1[i]
        db_ = b0[i] - b1[i]
        if dr or dg or db_:
            diff_pixels += 1
            ar, ag, ab = abs(dr), abs(dg), abs(db_)
            m = ar if ar >= ag else ag
            if ab > m:
                m = ab
            if m > max_diff:
                max_diff = m
            if m > 8:
                diff_gt8 += 1
            sq += dr * dr + dg * dg + db_ * db_
    mse = sq / (3.0 * n) if n else 0.0
    psnr = float("inf") if mse == 0.0 else 10.0 * math.log10((255.0 * 255.0) / mse)
    ratio = diff_pixels / n if n else 0.0
    return {
        "width": wa, "height": ha, "mse": mse, "psnr": psnr,
        "max_diff": max_diff, "diff_pixels": diff_pixels,
        "diff_ratio": ratio, "diff_gt8": diff_gt8,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--psnr-min", type=float, default=48.0)
    ap.add_argument("--diff-ratio-max", type=float, default=0.01)
    ap.add_argument("--max-diff", type=int, default=128)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()
    try:
        m = compare(args.a, args.b)
    except Exception as e:  # noqa: BLE001
        print(f"COMPARE ERROR {e}", file=sys.stderr)
        return 2
    ok = (m["psnr"] >= args.psnr_min and
          m["diff_ratio"] <= args.diff_ratio_max and
          m["max_diff"] <= args.max_diff)
    if not args.quiet:
        ps = "inf" if math.isinf(m["psnr"]) else f"{m['psnr']:.2f}"
        print(f"{'OK' if ok else 'FAIL'} {args.a} vs {args.b}: "
              f"psnr={ps} dB mse={m['mse']:.6g} max_diff={m['max_diff']} "
              f"diff_pixels={m['diff_pixels']}/{m['width'] * m['height']} "
              f"({m['diff_ratio'] * 100:.4f}%) diff_gt8={m['diff_gt8']} "
              f"thresholds=psnr>={args.psnr_min:g},diff_ratio<={args.diff_ratio_max:g},"
              f"max_diff<={args.max_diff}")
    if not ok:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
