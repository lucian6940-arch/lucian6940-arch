"""Step 4: score the trained model on the frozen test regions.

Reports pixel accuracy, per-class IoU, per continent, the downlink curve, the whole-image
70% rule for comparison, and a separate "hard: thin cloud" subset. Outputs go to results/.
"""
import json
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import load_config, models_dir, results_dir  # noqa: E402
from zenith.data import PatchDataset  # noqa: E402
from zenith.evaluation import evaluate  # noqa: E402
from zenith.training import device, load_model  # noqa: E402


def main():
    cfg = load_config()
    model = load_model(cfg, models_dir(cfg) / "zenith_tiny.pt")
    ds = PatchDataset(cfg, "test")
    if len(ds) == 0:
        sys.exit("No test patches downloaded.")
    r = evaluate(model, ds, cfg, device())
    report = {"split_method": cfg["split"]["method"], "test_patches": r.pop("patches"), "test_tiles": r.pop("tiles"), **r}
    out = results_dir(cfg)
    (out / "test_report.json").write_text(json.dumps(report, indent=2))

    curve, rule = report["tile_curve"], report["cloudscout_70pct_rule"]
    fig, ax = plt.subplots(figsize=(6, 5))
    ax.plot([c["tiles_sent"] for c in curve], [c["clear_pixels_kept"] for c in curve], "o-", label="Zenith tiles (threshold sweep)")
    ax.plot(rule["images_sent"], rule["clear_pixels_kept"], "s", ms=9, label="Whole-image 70% rule")
    ax.plot(1, 1, "^", ms=9, label="Send everything")
    ax.plot([0, 1], [0, 1], ":", color="grey", label="Random choice")
    ax.set_xlabel("Share of data sent to Earth"); ax.set_ylabel("Share of clear (useful) pixels delivered")
    ax.set_title(f"Downlink efficiency on unseen test regions ({report['test_patches']} patches)")
    ax.grid(alpha=0.3); ax.legend(loc="lower right"); fig.tight_layout()
    fig.savefig(out / "downlink_curve.png", dpi=150)

    show = {k: report[k] for k in ["test_patches", "pixel_accuracy", "mIoU", "iou_per_class", "thin_called_clear",
                                   "per_continent_accuracy", "cloudscout_70pct_rule", "matched_to_rule"]}
    print(json.dumps(show, indent=2))
    h = report["hard_thin_cloud"]
    if h:
        print(f"Hard subset (>=30% thin cloud, {h['patches']} patches): accuracy {h['pixel_accuracy']:.3f}, "
              f"thin called clear {h['thin_called_clear']:.1%}")
    print(f"Saved {out / 'test_report.json'} and {out / 'downlink_curve.png'}")


if __name__ == "__main__":
    main()
