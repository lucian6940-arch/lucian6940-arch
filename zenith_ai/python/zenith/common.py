"""Shared settings and paths. Think of this as the project's config.h."""
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]          # the "Zenith AI" folder

BAND_NAMES = ["B01", "B02", "B03", "B04", "B05", "B06", "B07",
              "B08", "B8A", "B09", "B10", "B11", "B12"]
REFLECTANCE_SCALE = 1e-4      # Sentinel-2 L1C digital number -> reflectance
CLIP_MAX = 1.5                # clamp very bright pixels (clouds, snow)
IGNORE = 255                  # label value meaning "don't score this pixel"


def load_config(path: Path | None = None) -> dict:
    with open(path or ROOT / "config.toml", "rb") as f:
        return tomllib.load(f)


def _resolve(p: str) -> Path:
    p = Path(p).expanduser()
    return p if p.is_absolute() else ROOT / p


def data_dir(cfg) -> Path:
    return _resolve(cfg["paths"]["data_root"])


def models_dir(cfg) -> Path:
    d = _resolve(cfg["paths"]["models"]); d.mkdir(parents=True, exist_ok=True); return d


def results_dir(cfg) -> Path:
    d = _resolve(cfg["paths"]["results"]); d.mkdir(parents=True, exist_ok=True); return d


def meta_path(cfg) -> Path:
    return data_dir(cfg) / "meta" / "cloudsen12_l1c_high.parquet"


def raw_paths(cfg, row) -> tuple[Path, Path]:
    """Where one patch's image and label files live on disk."""
    d = data_dir(cfg) / "raw" / row["equi_zone"]
    return d / f"{row['tortilla:id']}.img.tif", d / f"{row['tortilla:id']}.lbl.tif"


def band_indices(cfg) -> list[int]:
    return [BAND_NAMES.index(b) for b in cfg["model"]["bands"]]


def split_column(cfg) -> str:
    return "geo_split" if cfg["split"]["method"] == "geo" else "official_split"
