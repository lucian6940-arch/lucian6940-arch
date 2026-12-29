"""Step 1: download the dataset's catalogue (no images) and make our location-based split.

Writes data/meta/cloudsen12_l1c_high.parquet: one row per hand-labelled patch with
its location, country, continent, cloud percentages, and two split columns:
  official_split  - the dataset authors' split
  geo_split       - ours: whole 5x5 degree regions are held out for val/test
"""
import sys
from pathlib import Path

import numpy as np
import pandas as pd
import tacoreader.v1 as tacoreader

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import load_config, meta_path  # noqa: E402

KEEP_COLS = ["taco_pos", "tortilla:id", "official_split", "lon", "lat", "rai:admin0", "rai:ele",
             "equi_zone", "roi_id", "s2_id", "stac:time_start",
             "thick_percentage", "thin_percentage", "cloud_shadow_percentage", "clear_percentage"]


def geo_split(df: pd.DataFrame, block_deg: float, val_frac: float, test_frac: float, seed: int) -> pd.Series:
    """Assign whole geographic blocks to train/val/test, separately within each continent,
    so every continent has some unseen regions in val and test."""
    block = (np.floor(df.lon / block_deg).astype(int).astype(str) + "_" +
             np.floor(df.lat / block_deg).astype(int).astype(str))
    rng = np.random.default_rng(seed)
    split = pd.Series("train", index=df.index)
    for _, g in df.groupby("equi_zone"):
        blocks = g.index.to_series().groupby(block[g.index]).apply(list)
        order = rng.permutation(len(blocks))
        n, n_test, n_val = len(g), 0, 0
        for i in order:
            rows = blocks.iloc[i]
            if n_test < test_frac * n:
                split[rows] = "test"; n_test += len(rows)
            elif n_val < val_frac * n:
                split[rows] = "val"; n_val += len(rows)
            else:
                break
    return split


def assign_folds(df: pd.DataFrame, block_deg: float, k: int, seed: int) -> pd.Series:
    """Cross-validation folds 0..k-1 by geographic block, balanced within each continent.
    The frozen test set (geo_split == 'test') gets -1 and is never part of cross-validation."""
    block = (np.floor(df.lon / block_deg).astype(int).astype(str) + "_" +
             np.floor(df.lat / block_deg).astype(int).astype(str))
    rng = np.random.default_rng(seed + 1)
    fold = pd.Series(-1, index=df.index)
    pool = df[df.geo_split != "test"]
    for _, g in pool.groupby("equi_zone"):
        blocks = g.index.to_series().groupby(block[g.index]).apply(list)
        sizes = np.zeros(k, int)
        for i in rng.permutation(len(blocks)):          # each block goes to the emptiest fold
            rows = blocks.iloc[i]
            f = int(np.argmin(sizes + rng.random(k) * 1e-3))
            fold[rows] = f; sizes[f] += len(rows)
    return fold


def main():
    cfg = load_config()
    print("Loading catalogue (metadata only, no images)...")
    ds = tacoreader.load(cfg["dataset"]["name"])
    df = pd.DataFrame(ds).reset_index(drop=True)
    df["taco_pos"] = np.arange(len(df))          # row position used later by ds.read()

    df = df[(df.label_type == cfg["dataset"]["label_type"]) &
            (df.real_proj_shape == cfg["dataset"]["patch_size"])].copy()
    pts = df["stac:centroid"].astype(str).str.extract(r"POINT \(([-\d.]+) ([-\d.]+)\)").astype(float)
    df["lon"], df["lat"] = pts[0], pts[1]
    df["official_split"] = df["tortilla:data_split"].replace({"validation": "val"})

    s = cfg["split"]
    df["geo_split"] = geo_split(df, s["block_deg"], s["val_fraction"], s["test_fraction"], s["seed"])
    df["cv_fold"] = assign_folds(df, s["block_deg"], s.get("cv_folds", 5), s["seed"])
    # Random but fixed download order: raising max_patches only ever adds patches.
    df["rank"] = np.random.default_rng(s["seed"]).permutation(len(df))

    out = df[KEEP_COLS + ["geo_split", "cv_fold", "rank"]].reset_index(drop=True)
    p = meta_path(cfg); p.parent.mkdir(parents=True, exist_ok=True)
    out.to_parquet(p)
    print(f"Saved {len(out)} patches -> {p}")
    print(pd.crosstab(out.equi_zone, out.geo_split, margins=True))
    print(pd.crosstab(out.equi_zone, out.cv_fold, margins=True))
    print(f"Countries: {out['rai:admin0'].nunique()}")


if __name__ == "__main__":
    main()
