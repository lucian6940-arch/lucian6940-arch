"""Local dashboard: `make dashboard`, then open http://127.0.0.1:8765

Shows the state of every pipeline step and lets you start them with buttons.
Temporary development tool: everything it shows comes from files the pipeline
already writes, so it can be deleted later without touching the pipeline.
Listens on this Mac only (127.0.0.1).
"""
import io
import json
import shutil
import subprocess
import sys
import threading
import time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

import numpy as np
import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import (ROOT, data_dir, load_config, meta_path, models_dir,  # noqa: E402
                           raw_paths, results_dir, split_column)

PORT = 8765
PAGE = ROOT / "python" / "dashboard" / "index.html"
TARGETS = ["metadata", "download", "train", "evaluate", "export", "frames", "run", "pipeline", "cv", "cv-compare"]
CLASS_COLORS = np.array([[63, 178, 127], [240, 240, 240], [130, 180, 255], [110, 80, 170]], np.uint8)

cfg = load_config()
JOB_LOG = results_dir(cfg) / "job.log"


def read_json(p: Path):
    try:
        return json.loads(p.read_text())
    except (OSError, ValueError):
        return None


# ---------------------------------------------------------------- data summary (cached)
_cache: dict = {"t": 0.0}
_cache_lock = threading.Lock()


def downloaded_ids() -> set[str]:
    ids = set()
    raw = data_dir(cfg) / "raw"
    if raw.exists():
        for zone in raw.iterdir():
            if zone.is_dir():
                for f in zone.iterdir():
                    if f.name.endswith(".lbl.tif") and not f.name.startswith("._"):
                        ids.add(f.name[:-8])
    return ids


def data_summary(max_age=10.0) -> dict:
    with _cache_lock:
        if time.time() - _cache["t"] < max_age:
            return _cache["v"]
        p = meta_path(cfg)
        if not p.exists():
            v = {"catalogue": False}
        else:
            meta = pd.read_parquet(p)
            col = split_column(cfg)
            have = meta["tortilla:id"].isin(downloaded_ids())
            v = {
                "catalogue": True, "split_method": cfg["split"]["method"], "total": len(meta),
                "countries": int(meta["rai:admin0"].nunique()),
                "downloaded": int(have.sum()),
                "by_split": {s: {"total": int((meta[col] == s).sum()), "have": int(((meta[col] == s) & have).sum())}
                             for s in ["train", "val", "test"]},
                "by_zone": {z: {"total": int(len(g)), "have": int(have[g.index].sum())}
                            for z, g in meta.groupby("equi_zone")},
                # [lon, lat, split (0 train, 1 val, 2 test), downloaded 0/1]
                "points": [[round(float(a), 2), round(float(b), 2), {"train": 0, "val": 1, "test": 2}[s], int(h)]
                           for a, b, s, h in zip(meta.lon, meta.lat, meta[col], have)],
            }
        _cache.update(t=time.time(), v=v)
        return v


def status() -> dict:
    root = data_dir(cfg)
    mdir = models_dir(cfg)
    files = {n: (mdir / n).stat().st_size for n in ["zenith_tiny.pt", "zenith_tiny.onnx", "zenith_tiny.int8.onnx"]
             if (mdir / n).exists()}
    ds = data_summary()
    ds = {k: v for k, v in ds.items() if k != "points"}
    return {
        "config": {"bands": cfg["model"]["bands"], "max_patches": cfg["dataset"]["max_patches"],
                   "epochs": cfg["train"]["epochs"], "tile": cfg["model"]["tile"],
                   "threshold": cfg["decide"]["keep_threshold"]},
        "disk": {"free": shutil.disk_usage(root if root.exists() else ROOT).free,
                 "total": shutil.disk_usage(root if root.exists() else ROOT).total},
        "data": ds,
        "download": read_json(root / "meta" / "download_progress.json"),
        "train": read_json(mdir / "train_log.json"),
        "eval": read_json(results_dir(cfg) / "test_report.json"),
        "export": read_json(mdir / "zenith_tiny.json"),
        "model_files": files,
        "frames": len(list((root / "frames").glob("[!.]*.zf"))) if (root / "frames").exists() else 0,
        "triage": read_json(results_dir(cfg) / "triage_summary.json"),
        "job": job.state(),
    }


# ---------------------------------------------------------------- Mac health (sampled in the background)
from zenith import sensors  # noqa: E402

HEALTH = deque(maxlen=360)          # 30 min at one sample every 5 s
HEALTH_LOCK = threading.Lock()


def health_sampler():
    while True:
        try:
            snap = sensors.snapshot()
            with HEALTH_LOCK:
                HEALTH.append(snap)
        except Exception:
            pass
        time.sleep(5)


def health() -> dict:
    with HEALTH_LOCK:
        hist = list(HEALTH)
    sched = load_config().get("schedule", {})
    return {
        "now": hist[-1] if hist else sensors.snapshot(),
        "history": [{"t": h["time"], "chip": h["chip_max_c"], "cpu": h["cpu_avg_c"],
                     "batt": h["battery"]["temp_c"], "gpu": h["gpu_util_pct"]} for h in hist],
        "schedule": sched,
        "server_time": time.time(),
    }


# ---------------------------------------------------------------- running pipeline steps
class Job:
    def __init__(self):
        self.proc: subprocess.Popen | None = None
        self.target, self.started, self.code = None, None, None
        self.lock = threading.Lock()

    def state(self):
        with self.lock:
            running = self.proc is not None and self.proc.poll() is None
            if self.proc is not None and not running and self.code is None:
                self.code = self.proc.returncode
            return {"target": self.target, "running": running, "started": self.started, "exit_code": self.code}

    def start(self, target: str, limit: int | None, epochs: int | None) -> str | None:
        if target not in TARGETS:
            return "unknown step"
        with self.lock:
            if self.proc is not None and self.proc.poll() is None:
                return f"'{self.target}' is still running"
            cmd = ["make", target]
            if limit:
                cmd.append(f"LIMIT={int(limit)}")
            if epochs:
                cmd.append(f"EPOCHS={int(epochs)}")
            log = open(JOB_LOG, "w")
            log.write("$ " + " ".join(cmd) + "\n"); log.flush()
            self.proc = subprocess.Popen(cmd, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT,
                                         env={**__import__("os").environ, "PYTHONUNBUFFERED": "1"})
            self.target, self.started, self.code = target, time.time(), None
        return None

    def stop(self):
        with self.lock:
            if self.proc is not None and self.proc.poll() is None:
                self.proc.terminate()


job = Job()


def log_tail(n=60) -> str:
    try:
        lines = JOB_LOG.read_text(errors="replace").replace("\r", "\n").splitlines()
        return "\n".join(lines[-n:])
    except OSError:
        return ""


# ---------------------------------------------------------------- patch preview image
_model = {"mtime": None, "net": None}


def load_model():
    import torch
    from zenith.data import N_CLASSES
    from zenith.model import ZenithNet
    p = models_dir(cfg) / "zenith_tiny.pt"
    if not p.exists():
        return None
    if _model["mtime"] != p.stat().st_mtime:
        ck = torch.load(p, map_location="cpu", weights_only=False)
        net = ZenithNet(len(cfg["model"]["bands"]), N_CLASSES, cfg["model"]["width"])
        net.load_state_dict(ck["state_dict"]); net.eval()
        _model.update(mtime=p.stat().st_mtime, net=net)
    return _model["net"]


def patch_png(split: str, idx: int, threshold: float) -> tuple[bytes, dict]:
    import rasterio
    import torch
    from PIL import Image, ImageDraw
    from zenith.common import band_indices
    from zenith.data import available, load_patch

    rows = available(cfg, split)
    if len(rows) == 0:
        raise ValueError("no downloaded patches in this split")
    row = rows.iloc[idx % len(rows)]
    img_p, _ = raw_paths(cfg, row)
    with rasterio.open(img_p) as src:
        rgb = src.read([4, 3, 2]).astype(np.float32)
    rgb = np.clip((rgb / 3000.0) ** 0.8, 0, 1).transpose(1, 2, 0)
    rgb = (rgb * 255).astype(np.uint8)
    x, y = load_patch(cfg, row, band_indices(cfg))
    lab = CLASS_COLORS[np.where(y == 255, 0, y)]; lab[y == 255] = 30

    panels = [rgb, lab]
    info = {"id": row["tortilla:id"], "country": row["rai:admin0"], "continent": row["equi_zone"],
            "index": int(idx % len(rows)), "count": len(rows),
            "label_pct": {"clear": int(row.clear_percentage), "thick": int(row.thick_percentage),
                          "thin": int(row.thin_percentage), "shadow": int(row.cloud_shadow_percentage)}}
    net = load_model()
    if net is not None:
        with torch.no_grad():
            prob = torch.softmax(net(torch.from_numpy(x)[None]), 1)
            prob = torch.nn.functional.interpolate(prob, size=y.shape, mode="bilinear")[0].numpy()
        panels.append(CLASS_COLORS[prob.argmax(0)])
        t = cfg["model"]["tile"]; H = y.shape[0] // t
        clear_t = prob[0].reshape(H, t, H, t).mean((1, 3))
        keep = Image.fromarray(rgb).convert("RGB")
        dim = Image.new("RGB", keep.size, (8, 10, 18))
        mask = Image.fromarray(np.kron((clear_t < threshold).astype(np.uint8) * 190, np.ones((t, t), np.uint8)))
        keep = Image.composite(dim, keep, mask)
        d = ImageDraw.Draw(keep)
        for i in range(H):
            for j in range(H):
                if clear_t[i, j] >= threshold:
                    d.rectangle([j * t, i * t, (j + 1) * t - 1, (i + 1) * t - 1], outline=(63, 178, 127), width=2)
        panels.append(np.asarray(keep))
        info["kept_tiles"] = int((clear_t >= threshold).sum()); info["tiles"] = int(H * H)

    size = 320
    canvas = Image.new("RGB", (size * len(panels) + 8 * (len(panels) - 1), size), (15, 18, 26))
    for k, p in enumerate(panels):
        canvas.paste(Image.fromarray(p).resize((size, size), Image.NEAREST), (k * (size + 8), 0))
    buf = io.BytesIO(); canvas.save(buf, "PNG")
    return buf.getvalue(), info


# ---------------------------------------------------------------- HTTP
class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body: bytes, ctype="application/json", headers=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store")
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def json(self, obj, code=200):
        self.send(code, json.dumps(obj).encode())

    def do_GET(self):
        u = urlparse(self.path); q = parse_qs(u.query)
        try:
            if u.path == "/":
                self.send(200, PAGE.read_bytes(), "text/html; charset=utf-8")
            elif u.path == "/api/status":
                self.json(status())
            elif u.path == "/api/health":
                self.json(health())
            elif u.path == "/api/points":
                self.json(data_summary().get("points", []))
            elif u.path == "/api/log":
                self.send(200, log_tail().encode(), "text/plain; charset=utf-8")
            elif u.path == "/api/patch":
                png, info = patch_png(q.get("split", ["test"])[0], int(q.get("i", ["0"])[0]),
                                      float(q.get("t", [cfg["decide"]["keep_threshold"]])[0]))
                self.send(200, png, "image/png", {"X-Patch-Info": json.dumps(info)})
            else:
                self.send(404, b"not found", "text/plain")
        except Exception as e:  # show errors in the page instead of crashing
            self.json({"error": str(e)}, 500)

    def do_POST(self):
        u = urlparse(self.path)
        if self.headers.get("Origin") not in (None, f"http://127.0.0.1:{PORT}", f"http://localhost:{PORT}"):
            return self.json({"error": "forbidden"}, 403)
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        if u.path == "/api/run":
            err = job.start(body.get("target", ""), body.get("limit"), body.get("epochs"))
            self.json({"ok": err is None, "error": err}, 200 if err is None else 409)
        elif u.path == "/api/stop":
            job.stop(); self.json({"ok": True})
        else:
            self.json({"error": "not found"}, 404)


if __name__ == "__main__":
    print(f"Zenith dashboard: http://127.0.0.1:{PORT}   (Ctrl+C to stop)")
    threading.Thread(target=health_sampler, daemon=True).start()
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
