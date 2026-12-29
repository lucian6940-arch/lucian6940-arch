"""Loads downloaded patches for training: picks the bands we use, scales them, cleans labels."""
import numpy as np
import pandas as pd
import rasterio
import torch
from torch.utils.data import Dataset

from .common import CLIP_MAX, IGNORE, REFLECTANCE_SCALE, band_indices, meta_path, raw_paths, split_column

N_CLASSES = 4   # 0 clear, 1 thick cloud, 2 thin cloud, 3 cloud shadow


def available(cfg, split: str | None = None) -> pd.DataFrame:
    """Rows of the catalogue whose files are actually on disk (optionally one split)."""
    meta = pd.read_parquet(meta_path(cfg))
    if split:
        meta = meta[meta[split_column(cfg)] == split]
    ok = [all(p.exists() for p in raw_paths(cfg, r)) for _, r in meta.iterrows()]
    return meta[ok].reset_index(drop=True)


def load_patch(cfg, row, bands: list[int]) -> tuple[np.ndarray, np.ndarray]:
    img_p, lbl_p = raw_paths(cfg, row)
    with rasterio.open(img_p) as src:
        x = src.read([b + 1 for b in bands]).astype(np.float32)      # (C, 512, 512)
    with rasterio.open(lbl_p) as src:
        y = src.read(1)                                               # (512, 512)
    padding = (x == 0).all(axis=0)      # 509->512 padding and gaps are zero in every band
    x = np.clip(x * REFLECTANCE_SCALE, 0.0, CLIP_MAX)
    y = y.astype(np.int64)
    y[y >= N_CLASSES] = IGNORE          # 99 = no data, anything else unexpected
    y[padding] = IGNORE                 # padding is labelled 0 ("clear"); don't score it
    return x, y


def available_folds(cfg, folds: list[int]) -> pd.DataFrame:
    """Downloaded patches in the given cross-validation folds (never the frozen test set)."""
    rows = available(cfg)
    return rows[rows.cv_fold.isin(folds)].reset_index(drop=True)


class PatchDataset(Dataset):
    """split: 'train' / 'val' / 'test' of the configured split, or pass rows directly.
    return_index=True makes items (x, y, i) so training can track each patch's loss."""

    def __init__(self, cfg, split: str | None = None, augment: bool = False,
                 rows: pd.DataFrame | None = None, return_index: bool = False):
        self.cfg, self.augment, self.return_index = cfg, augment, return_index
        self.rows = rows.reset_index(drop=True) if rows is not None else available(cfg, split)
        self.bands = band_indices(cfg)

    def __len__(self):
        return len(self.rows)

    def __getitem__(self, i):
        x, y = load_patch(self.cfg, self.rows.iloc[i], self.bands)
        if self.augment:                       # random flips/rotations: free extra data
            k = np.random.randint(4)
            x, y = np.rot90(x, k, axes=(1, 2)), np.rot90(y, k)
            if np.random.rand() < 0.5:
                x, y = x[:, :, ::-1], y[:, ::-1]
        x, y = torch.from_numpy(x.copy()), torch.from_numpy(y.copy())
        return (x, y, i) if self.return_index else (x, y)
