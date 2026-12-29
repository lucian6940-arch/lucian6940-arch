"""Step 6: write a few test patches as raw "sensor frames" for the C++ program.

A satellite doesn't have GeoTIFF files on board; it has raw pixel buffers. This
writes that: a 20-byte header followed by uint16 pixels, all 13 bands, band by band.

  offset  size  field
  0       4     magic "ZFRM"
  4       2     version (1)
  6       2     number of bands
  8       4     height
  12      4     width
  16      4     reserved (0)
  20      ...   uint16 pixels [band][row][col], little-endian
"""
import argparse
import struct
import sys
from pathlib import Path

import numpy as np
import rasterio

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import data_dir, load_config, raw_paths  # noqa: E402
from zenith.data import available  # noqa: E402


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--count", type=int, default=10); args = ap.parse_args()
    cfg = load_config()
    rows = available(cfg, "test").head(args.count)
    out = data_dir(cfg) / "frames"; out.mkdir(parents=True, exist_ok=True)
    for _, r in rows.iterrows():
        img, lbl = raw_paths(cfg, r)
        with rasterio.open(img) as src:
            px = src.read().astype("<u2")                       # (13, 512, 512)
        with rasterio.open(lbl) as src:
            src.read(1).astype(np.uint8).tofile(out / f"{r['tortilla:id']}.lbl")   # ground truth, for checking
        b, h, w = px.shape
        with open(out / f"{r['tortilla:id']}.zf", "wb") as f:
            f.write(b"ZFRM" + struct.pack("<HHIII", 1, b, h, w, 0))
            f.write(px.tobytes())
    print(f"Wrote {len(rows)} frames -> {out}")


if __name__ == "__main__":
    main()
