"""Training loop shared by train.py (one model on the main split) and cv.py (one model per fold).

Hard-example mining: every patch's training loss is remembered. Each epoch, patches are
drawn with probability proportional to how badly the model did on them last time
(clamped between hard_floor and hard_max times the average), so difficult scenes such as
thin cloud over desert or snow come up more often. Only training data is reweighted.
"""
import json
import time
from pathlib import Path

import numpy as np
import pandas as pd
import torch
import torch.nn.functional as F
from torch.utils.data import DataLoader, WeightedRandomSampler

from .common import IGNORE
from .cooling import Cooler
from .data import N_CLASSES, PatchDataset
from .model import ZenithNet, count_params


def device() -> torch.device:
    return torch.device("mps" if torch.backends.mps.is_available() else "cpu")


def per_patch_loss(logits, y):
    """Cross-entropy per patch (mean over its valid pixels), shape (B,)."""
    up = F.interpolate(logits, size=y.shape[-2:], mode="bilinear", align_corners=False)
    pix = F.cross_entropy(up, y, ignore_index=IGNORE, reduction="none")       # (B, H, W)
    valid = (y != IGNORE).float()
    return (pix * valid).sum((1, 2)) / valid.sum((1, 2)).clamp(min=1), valid.sum((1, 2))


@torch.no_grad()
def confusion(model, loader, dev) -> np.ndarray:
    model.eval()
    cm = torch.zeros(N_CLASSES, N_CLASSES, dtype=torch.int64)
    for x, y in loader:
        logits = model(x.to(dev))
        pred = F.interpolate(logits, size=y.shape[-2:], mode="bilinear").argmax(1).cpu()
        m = y != IGNORE
        cm += torch.bincount(y[m] * N_CLASSES + pred[m], minlength=N_CLASSES ** 2).view(N_CLASSES, N_CLASSES)
    return cm.numpy()


def miou(cm: np.ndarray) -> float:
    inter = np.diag(cm)
    union = cm.sum(0) + cm.sum(1) - inter
    return float(np.nanmean(np.where(union > 0, inter / np.maximum(union, 1), np.nan)))


def train_model(cfg, train_rows: pd.DataFrame, val_rows: pd.DataFrame, out_path: Path,
                log_path: Path, run_name: str = "main", epochs: int | None = None,
                hard_mining: bool | None = None, limit_batches: int | None = None,
                cooler: Cooler | None = None, resume: bool = True) -> dict:
    """Train one model; keep the epoch with the best validation mIoU. Returns the log dict.

    After every epoch the full training state is saved next to out_path (*.resume.pt), so a
    run that was stopped (or the Mac restarted) continues from the last finished epoch.
    `cooler` pauses between epochs on the work/cool schedule."""
    t, m = cfg["train"], cfg["model"]
    epochs = epochs or t["epochs"]
    hard = t.get("hard_mining", False) if hard_mining is None else hard_mining
    dev = device()

    train_ds = PatchDataset(cfg, rows=train_rows, augment=True, return_index=True)
    val_ds = PatchDataset(cfg, rows=val_rows)
    if len(train_ds) == 0 or len(val_ds) == 0:
        raise SystemExit("No data yet: run `make download` first.")

    weights = torch.ones(len(train_ds), dtype=torch.double)
    sampler = WeightedRandomSampler(weights, num_samples=len(train_ds), replacement=True)
    kw = dict(batch_size=t["batch_size"], num_workers=t["num_workers"], persistent_workers=t["num_workers"] > 0)
    train_dl = DataLoader(train_ds, sampler=sampler, drop_last=True, **kw)
    val_dl = DataLoader(val_ds, shuffle=False, **kw)

    model = ZenithNet(len(m["bands"]), N_CLASSES, m["width"]).to(dev)
    opt = torch.optim.AdamW(model.parameters(), lr=t["lr"], weight_decay=1e-4)
    steps = epochs * max(1, min(len(train_dl), limit_batches or len(train_dl)))
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=t["lr"], total_steps=steps)
    patch_loss = np.full(len(train_ds), np.nan)            # last known loss of every training patch

    n_batches = min(len(train_dl), limit_batches or len(train_dl))
    log = {"status": "running", "run": run_name, "epoch": 0, "epochs": epochs, "batch": 0, "batches": n_batches,
           "train_patches": len(train_ds), "val_patches": len(val_ds), "parameters": count_params(model),
           "device": str(dev), "hard_mining": hard, "started": time.time(), "history": []}

    def save_log():
        tmp = log_path.with_name(log_path.name + ".tmp")
        tmp.write_text(json.dumps(log)); tmp.replace(log_path)

    def set_state(**kw):
        log.update(kw); save_log()

    cooler = cooler or Cooler(cfg, run_name)
    cooler.on_state = set_state
    log.update(cooler.info())
    resume_path = out_path.with_name(out_path.stem + ".resume.pt")
    best, start = -1.0, 1
    if resume and resume_path.exists():
        st = torch.load(resume_path, map_location="cpu", weights_only=False)
        if st.get("run") == run_name and st.get("epochs") == epochs and st.get("n_train") == len(train_ds):
            model.load_state_dict(st["model"]); opt.load_state_dict(st["opt"]); sched.load_state_dict(st["sched"])
            weights.copy_(st["weights"]); patch_loss[:] = st["patch_loss"]
            best, start, log["history"] = st["best"], st["epoch"] + 1, st["history"]
            print(f"[{run_name}] resuming after epoch {st['epoch']}", flush=True)

    save_log()
    for ep in range(start, epochs + 1):
        model.train(); t0 = time.time(); losses = []
        log["epoch"] = ep
        for b, (x, y, idx) in enumerate(train_dl):
            if limit_batches and b >= limit_batches:
                break
            x, y = x.to(dev), y.to(dev)
            per, n_valid = per_patch_loss(model(x), y)
            loss = (per * n_valid).sum() / n_valid.sum().clamp(min=1)      # same as plain pixel loss
            opt.zero_grad(); loss.backward(); opt.step(); sched.step()
            losses.append(loss.item())
            patch_loss[idx.numpy()] = per.detach().cpu().numpy()
            if b % 5 == 0:
                log["batch"] = b + 1; log["running_loss"] = float(np.mean(losses[-20:])); save_log()

        if hard:                                             # reweight for the next epoch
            known = ~np.isnan(patch_loss)
            mean = patch_loss[known].mean() if known.any() else 1.0
            w = np.where(known, patch_loss / max(mean, 1e-8), 1.0)
            weights.copy_(torch.from_numpy(np.clip(w, t.get("hard_floor", 0.5), t.get("hard_max", 4.0))))

        cm = confusion(model, val_dl, dev)
        score, acc = miou(cm), float(np.trace(cm) / max(cm.sum(), 1))
        print(f"[{run_name}] epoch {ep:3d}  loss {np.mean(losses):.3f}  val acc {acc:.3f}  val mIoU {score:.3f}  ({time.time() - t0:.0f}s)", flush=True)
        log["history"].append({"epoch": ep, "loss": float(np.mean(losses)), "val_acc": acc,
                               "val_miou": score, "seconds": time.time() - t0})
        log["batch"] = n_batches
        if score > best:
            best = score
            torch.save({"state_dict": model.state_dict(), "config": cfg, "val_miou": score, "run": run_name}, out_path)
        log["best_val_miou"] = best; save_log()
        torch.save({"run": run_name, "epochs": epochs, "n_train": len(train_ds), "epoch": ep, "best": best,
                    "model": model.state_dict(), "opt": opt.state_dict(), "sched": sched.state_dict(),
                    "weights": weights.clone(), "patch_loss": patch_loss.copy(), "history": log["history"]},
                   resume_path)
        if ep < epochs:
            cooler.maybe_pause(f"epoch {ep}/{epochs} done, best val mIoU {best:.3f}")

    resume_path.unlink(missing_ok=True)                     # finished: nothing to resume
    if hard:                                                 # which training patches ended up hardest
        order = np.argsort(-np.nan_to_num(patch_loss, nan=-1))[:10]
        log["hardest_train_patches"] = [{"id": train_ds.rows.iloc[i]["tortilla:id"], "country": train_ds.rows.iloc[i]["rai:admin0"],
                                         "loss": float(patch_loss[i])} for i in order]
    log["status"] = "done"; save_log()
    return log


def load_model(cfg, path: Path) -> ZenithNet:
    ck = torch.load(path, map_location="cpu", weights_only=False)
    width = ck["state_dict"]["body.0.0.weight"].shape[0]      # read from the file, so any width loads
    net = ZenithNet(len(cfg["model"]["bands"]), N_CLASSES, width)
    net.load_state_dict(ck["state_dict"])
    return net.eval()
