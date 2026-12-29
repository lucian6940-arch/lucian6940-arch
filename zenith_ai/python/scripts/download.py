"""Step 2: download only the patches we need (image + label), not the 95 GB archive.

Each patch is fetched with HTTP range requests straight out of the big archive files,
so the drive only ever holds what we asked for. Safe to stop and re-run: finished
files are skipped. Use --limit N to override max_patches from config.toml.
"""
import argparse
import json
import shutil
import time
import sys
import threading
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

import pandas as pd
import requests
import tacoreader.v1 as tacoreader

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import data_dir, load_config, meta_path, raw_paths  # noqa: E402

MIN_FREE_GB = 2.0
MAX_TRIES = 8
_local = threading.local()

# When the server says "too many requests", every worker waits, not just the one that was refused.
_pause_lock = threading.Lock()
_pause_until = 0.0


def _wait_if_paused():
    while (left := _pause_until - time.time()) > 0:
        time.sleep(min(left, 5))


def _pause_all(seconds: float, why: str):
    global _pause_until
    with _pause_lock:
        if time.time() + seconds > _pause_until:
            _pause_until = time.time() + seconds
            print(f"  server busy ({why}): all downloads wait {seconds:.0f} s", flush=True)


def _retryable(e: Exception) -> tuple[bool, float | None]:
    """(retry?, server-suggested wait in seconds)"""
    if isinstance(e, requests.HTTPError) and e.response is not None:
        code = e.response.status_code
        ra = e.response.headers.get("Retry-After")
        wait = float(ra) if ra and ra.replace(".", "", 1).isdigit() else None
        return code == 429 or code >= 500, wait
    return isinstance(e, (requests.ConnectionError, requests.Timeout, IOError)), None


def session() -> requests.Session:
    if not hasattr(_local, "s"):
        _local.s = requests.Session()
    return _local.s


def parse_subfile(p: str) -> tuple[str, int, int]:
    """'/vsisubfile/OFFSET_LENGTH,/vsicurl/URL' -> (url, offset, length)"""
    head, url = p.split(",/vsicurl/", 1)
    off, ln = head[len("/vsisubfile/"):].split("_")
    return url, int(off), int(ln)


def fetch_range(sub: str, dest: Path):
    url, off, ln = parse_subfile(sub)
    r = session().get(url, headers={"Range": f"bytes={off}-{off + ln - 1}"}, timeout=180)
    r.raise_for_status()
    if r.status_code != 206 or len(r.content) != ln:
        raise IOError(f"range request returned {r.status_code}, {len(r.content)} of {ln} bytes")
    tmp = dest.with_name(dest.name + ".part")
    tmp.write_bytes(r.content)
    tmp.replace(dest)


def download_one(ds, row, cfg) -> int:
    """Download one patch, slowing down and retrying when the server is busy."""
    for attempt in range(1, MAX_TRIES + 1):
        _wait_if_paused()
        try:
            return _download_once(ds, row, cfg)
        except Exception as e:
            retry, wait = _retryable(e)
            if not retry or attempt == MAX_TRIES:
                raise
            wait = wait or min(30 * 2 ** (attempt - 1), 600)      # 30 s, 1 min, 2 min ... max 10 min
            _pause_all(wait, str(e)[:60])


def _download_once(ds, row, cfg) -> int:
    img, lbl = raw_paths(cfg, row)
    if img.exists() and lbl.exists():
        return 0
    img.parent.mkdir(parents=True, exist_ok=True)
    sample = ds.read(int(row["taco_pos"]))           # small remote read: where the 2 files sit
    subs = list(sample["internal:subfile"])
    fetch_range(subs[0], img)
    fetch_range(subs[1], lbl)
    return img.stat().st_size + lbl.stat().st_size


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--limit", type=int, help="number of patches (default: config max_patches)")
    ap.add_argument("--workers", type=int, default=4)
    args = ap.parse_args()

    cfg = load_config()
    meta = pd.read_parquet(meta_path(cfg))
    n = args.limit or cfg["dataset"]["max_patches"]
    todo = meta.nsmallest(n, "rank")
    print(f"Target: {len(todo)} patches  ({todo.geo_split.value_counts().to_dict()})")

    root = data_dir(cfg); root.mkdir(parents=True, exist_ok=True)
    progress = root / "meta" / "download_progress.json"     # read by the dashboard

    def report(status):
        progress.write_text(json.dumps({"status": status, "done": done, "total": len(todo),
                                        "bytes": total_bytes, "failed": len(failed), "time": time.time()}))

    done, total_bytes, failed = 0, 0, []
    report("connecting")
    ds = tacoreader.load(cfg["dataset"]["name"])
    report("running")
    with ThreadPoolExecutor(args.workers) as pool:
        futs = {pool.submit(download_one, ds, row, cfg): row["tortilla:id"] for _, row in todo.iterrows()}
        for f in as_completed(futs):
            try:
                total_bytes += f.result()
            except Exception as e:                      # keep going, report at the end
                failed.append((futs[f], str(e)))
            done += 1
            if done % 5 == 0:
                report("running")
            if done % 25 == 0 or done == len(todo):
                free_gb = shutil.disk_usage(root).free / 1e9
                print(f"  {done}/{len(todo)}  +{total_bytes / 1e6:.0f} MB  ({free_gb:.1f} GB free)", flush=True)
                if free_gb < MIN_FREE_GB:
                    print("Drive almost full, stopping."); pool.shutdown(cancel_futures=True); break
    report("done")
    if failed:
        print(f"{len(failed)} failed (re-run to retry). First: {failed[0]}")
    print("Done.")


if __name__ == "__main__":
    main()
