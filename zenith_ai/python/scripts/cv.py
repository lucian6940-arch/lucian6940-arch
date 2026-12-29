"""Cross-validation by region: every non-test patch gets tested once, by a model that never saw its region.

Run k (of 5): fold k = test, fold k+1 = validation (picks the best epoch), the other 3 folds = training.
The frozen test set is never used here. Results: mean and spread across the 5 runs.

  --tag NAME          name for this experiment (default: "hard" or "plain")
  --no-hard-mining    turn hard-example mining off for this experiment
  --epochs N
Writes results/cv/<tag>.json; `--compare a b` prints two experiments side by side.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import load_config, models_dir, results_dir  # noqa: E402
from zenith.cooling import Cooler, notify  # noqa: E402
from zenith.data import PatchDataset, available_folds  # noqa: E402
from zenith.evaluation import evaluate  # noqa: E402
from zenith.training import device, load_model, train_model  # noqa: E402

METRICS = [  # (label, getter)
    ("pixel accuracy", lambda r: r["pixel_accuracy"]),
    ("mIoU", lambda r: r["mIoU"]),
    ("IoU clear", lambda r: r["iou_per_class"]["clear"]),
    ("IoU thick", lambda r: r["iou_per_class"]["thick"]),
    ("IoU thin", lambda r: r["iou_per_class"]["thin"]),
    ("IoU shadow", lambda r: r["iou_per_class"]["shadow"]),
    ("thin called clear", lambda r: r["thin_called_clear"]),
    ("data sent @0.5", lambda r: r["tile_curve"][10]["tiles_sent"]),
    ("clear kept @0.5", lambda r: r["tile_curve"][10]["clear_pixels_kept"]),
    ("hard-thin accuracy", lambda r: r["hard_thin_cloud"]["pixel_accuracy"] if r["hard_thin_cloud"] else np.nan),
]


def summarise(folds: list[dict]) -> dict:
    out = {}
    for name, get in METRICS:
        v = np.array([get(f) for f in folds], float)
        out[name] = {"mean": float(np.nanmean(v)), "std": float(np.nanstd(v)), "folds": v.tolist()}
    return out


def run(cfg, tag: str, hard: bool, epochs: int | None, fresh: bool = False):
    k = cfg["split"].get("cv_folds", 5)
    work = models_dir(cfg) / "cv"; work.mkdir(exist_ok=True)
    out_dir = results_dir(cfg) / "cv"; out_dir.mkdir(exist_ok=True)
    cooler = Cooler(cfg, f"cv {tag}")                  # one work/cool clock across all folds
    folds = []
    for f in range(k):
        done_path = out_dir / f"{tag}_fold{f}.json"
        if done_path.exists() and not fresh:             # finished earlier: re-running continues where it stopped
            folds.append(json.loads(done_path.read_text()))
            print(f"== {tag} fold {f}: already done, skipping", flush=True)
            continue
        test_f, val_f = f, (f + 1) % k
        train_f = [i for i in range(k) if i not in (test_f, val_f)]
        tr, va, te = available_folds(cfg, train_f), available_folds(cfg, [val_f]), available_folds(cfg, [test_f])
        print(f"== {tag} fold {f}: train {len(tr)} | val {len(va)} | test {len(te)} patches", flush=True)
        path = work / f"{tag}_fold{f}.pt"
        cooler.run = f"cv {tag} fold {f}"
        log = train_model(cfg, tr, va, out_path=path, log_path=models_dir(cfg) / "train_log.json",
                          run_name=f"cv {tag} fold {f}", epochs=epochs, hard_mining=hard,
                          cooler=cooler, resume=not fresh)
        rep = evaluate(load_model(cfg, path), PatchDataset(cfg, rows=te), cfg, device())
        rep.update(fold=f, train_patches=len(tr), val_patches=len(va), best_val_miou=log["best_val_miou"],
                   hardest_train_patches=log.get("hardest_train_patches"))
        done_path.write_text(json.dumps(rep))
        folds.append(rep)
        print(f"   fold {f} test: accuracy {rep['pixel_accuracy']:.3f}  mIoU {rep['mIoU']:.3f}  "
              f"thin->clear {rep['thin_called_clear']:.1%}", flush=True)
        if f < k - 1:
            cooler.maybe_pause(f"fold {f + 1}/{k} done")
    if cfg.get("schedule", {}).get("notify", True):
        notify("Zenith AI · finished", f"Cross-validation '{tag}' done: mIoU {np.mean([r['mIoU'] for r in folds]):.3f}")
    result = {"tag": tag, "hard_mining": hard, "epochs": epochs or cfg["train"]["epochs"],
              "summary": summarise(folds), "folds": folds}
    (out_dir / f"{tag}.json").write_text(json.dumps(result, indent=1))
    print_table({tag: result})
    return result


def print_table(results: dict):
    tags = list(results)
    print("\n" + f"{'metric':22s}" + "".join(f"{t:>22s}" for t in tags))
    for name, _ in METRICS:
        cells = []
        for t in tags:
            s = results[t]["summary"][name]
            cells.append(f"{s['mean']:.3f} ± {s['std']:.3f}".rjust(22))
        print(f"{name:22s}" + "".join(cells))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag")
    ap.add_argument("--no-hard-mining", action="store_true")
    ap.add_argument("--epochs", type=int)
    ap.add_argument("--compare", nargs="+", metavar="TAG")
    ap.add_argument("--fresh", action="store_true", help="ignore finished folds and resume files")
    args = ap.parse_args()
    cfg = load_config()
    if args.compare:
        d = results_dir(cfg) / "cv"
        print_table({t: json.loads((d / f"{t}.json").read_text()) for t in args.compare})
        return
    hard = not args.no_hard_mining
    run(cfg, args.tag or ("hard" if hard else "plain"), hard, args.epochs, args.fresh)


if __name__ == "__main__":
    main()
