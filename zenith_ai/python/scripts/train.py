"""Step 3: train ZenithNet-tiny on the main split (train regions, choose the best epoch on val regions).

Saves the best model to models/zenith_tiny.pt and its log to models/train_log.json.
Options: --epochs N, --no-hard-mining, --limit-batches N (quick smoke test).
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import load_config, models_dir  # noqa: E402
from zenith.cooling import notify  # noqa: E402
from zenith.data import available  # noqa: E402
from zenith.training import train_model  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--epochs", type=int)
    ap.add_argument("--no-hard-mining", action="store_true")
    ap.add_argument("--limit-batches", type=int)
    ap.add_argument("--width", type=int, help="model width (default: config); 16 = 20k parameters, 32 = ~75k")
    ap.add_argument("--out", help="model file name in models/ (default zenith_tiny.pt)")
    args = ap.parse_args()

    cfg = load_config()
    md = models_dir(cfg)
    if args.width:
        cfg["model"]["width"] = args.width
    out = md / (args.out or "zenith_tiny.pt")
    log = train_model(cfg, available(cfg, "train"), available(cfg, "val"),
                      out_path=out, log_path=md / "train_log.json",
                      run_name=f"main w{cfg['model']['width']}" if args.width else "main",
                      epochs=args.epochs, hard_mining=False if args.no_hard_mining else None,
                      limit_batches=args.limit_batches)
    print(f"Best val mIoU {log['best_val_miou']:.3f} -> {out}")
    if cfg.get("schedule", {}).get("notify", True):
        notify("Zenith AI · training finished", f"Best validation mIoU {log['best_val_miou']:.3f}")


if __name__ == "__main__":
    main()
