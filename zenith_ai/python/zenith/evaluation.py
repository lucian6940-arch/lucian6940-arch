"""Scoring a trained model on a set of patches: shared by evaluate.py and cv.py."""
import numpy as np
import torch
import torch.nn.functional as F

from .common import IGNORE
from .data import N_CLASSES

CLASSES = ["clear", "thick", "thin", "shadow"]
HARD_THIN_PCT = 30        # a test patch counts as "hard: thin cloud" if its label is >= 30% thin cloud


def tile_view(a: np.ndarray, t: int) -> np.ndarray:
    """(H, W, ...) -> (H/t * W/t, t*t, ...) so each row is one tile."""
    H, W = a.shape[:2]
    rest = a.shape[2:]
    a = a.reshape(H // t, t, W // t, t, *rest).swapaxes(1, 2)
    return a.reshape((H // t) * (W // t), t * t, *rest)


def _miou(cm):
    inter = np.diag(cm); union = cm.sum(0) + cm.sum(1) - inter
    return float(np.nanmean(np.where(union > 0, inter / np.maximum(union, 1), np.nan)))


def _summary(cm, tc, tv, pc, ptc, pv, pcl):
    inter = np.diag(cm); union = cm.sum(0) + cm.sum(1) - inter
    rows = cm.sum(1, keepdims=True)
    curve = []
    for th in np.linspace(0, 1, 21):
        k = pc >= th
        curve.append({"threshold": round(float(th), 2), "tiles_sent": float(k.mean()) if len(k) else 0.0,
                      "clear_pixels_kept": float(tc[k].sum() / max(tc.sum(), 1)),
                      "sent_pixels_that_are_clear": float(tc[k].sum() / max(tv[k].sum(), 1))})
    keep70 = pcl < 0.7
    rule = {"images_sent": float(keep70.mean()) if len(keep70) else 0.0,
            "clear_pixels_kept": float(ptc[keep70].sum() / max(ptc.sum(), 1)),
            "sent_pixels_that_are_clear": float(ptc[keep70].sum() / max(pv[keep70].sum(), 1))}
    # Lowest-data threshold that keeps at least as many clear pixels as the whole-image rule.
    ok = [c for c in curve if c["clear_pixels_kept"] >= rule["clear_pixels_kept"] and c["tiles_sent"] > 0]
    matched = min(ok, key=lambda c: c["tiles_sent"]) if ok else None
    return {
        "pixel_accuracy": float(np.trace(cm) / max(cm.sum(), 1)), "mIoU": _miou(cm),
        "iou_per_class": {CLASSES[k]: float(inter[k] / max(union[k], 1)) for k in range(N_CLASSES)},
        "thin_called_clear": float(cm[2, 0] / max(rows[2, 0], 1)),
        "confusion_row_normalised": (cm / np.maximum(rows, 1)).round(4).tolist(),
        "send_everything": {"sent": 1.0, "clear_pixels_kept": 1.0, "sent_pixels_that_are_clear": float(ptc.sum() / max(pv.sum(), 1))},
        "cloudscout_70pct_rule": rule, "matched_to_rule": matched, "tile_curve": curve,
    }


@torch.no_grad()
def evaluate(model, ds, cfg, dev, keep_patch_scores: bool = False) -> dict:
    """Full report on dataset `ds` (a PatchDataset without return_index)."""
    model.to(dev).eval()
    tile = cfg["model"]["tile"]
    acc = {"all": _Acc(), "hard_thin": _Acc()}
    zone_cm: dict[str, np.ndarray] = {}
    patch_scores = []
    for i in range(len(ds)):
        x, y = ds[i][:2]
        prob = torch.softmax(model(x[None].to(dev)), 1)
        prob = F.interpolate(prob, size=y.shape, mode="bilinear")[0].cpu().numpy()
        y = y.numpy(); pred = prob.argmax(0); valid = y != IGNORE
        c = np.bincount(y[valid] * N_CLASSES + pred[valid], minlength=N_CLASSES ** 2).reshape(N_CLASSES, N_CLASSES)
        row = ds.rows.iloc[i]
        zone_cm[row["equi_zone"]] = zone_cm.get(row["equi_zone"], 0) + c
        targets = [acc["all"]] + ([acc["hard_thin"]] if row["thin_percentage"] >= HARD_THIN_PCT else [])
        clear = y == 0
        tv, tc = tile_view(valid, tile).sum(1), tile_view(clear, tile).sum(1)
        pc = tile_view(prob[0], tile).mean(1)
        keep = tv > 0.5 * tile * tile
        for a in targets:
            a.add(c, tc[keep], tv[keep], pc[keep], clear.sum(), valid.sum(), float((prob[1] + prob[2])[valid].mean()))
        if keep_patch_scores:
            patch_scores.append({"id": row["tortilla:id"], "accuracy": float(np.trace(c) / max(c.sum(), 1))})

    report = {"patches": len(ds), "tiles": int(len(acc["all"].tc)), **acc["all"].summary(),
              "per_continent_accuracy": {z: float(np.trace(v) / max(v.sum(), 1)) for z, v in sorted(zone_cm.items())}}
    report["hard_thin_cloud"] = {"patches": acc["hard_thin"].n, **acc["hard_thin"].summary()} if acc["hard_thin"].n else None
    if keep_patch_scores:
        report["patch_scores"] = patch_scores
    return report


class _Acc:
    """Collects everything one report needs for a group of patches."""

    def __init__(self):
        self.cm = np.zeros((N_CLASSES, N_CLASSES), np.int64)
        self.tc, self.tv, self.pc, self.ptc, self.pv, self.pcl = [], [], [], [], [], []
        self.n = 0

    def add(self, cm, tc, tv, pc, ptc, pv, pcl):
        self.cm += cm; self.tc += list(tc); self.tv += list(tv); self.pc += list(pc)
        self.ptc.append(ptc); self.pv.append(pv); self.pcl.append(pcl); self.n += 1

    def summary(self):
        return _summary(self.cm, *map(np.array, (self.tc, self.tv, self.pc, self.ptc, self.pv, self.pcl)))
