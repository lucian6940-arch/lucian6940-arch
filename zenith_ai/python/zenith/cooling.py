"""Work/cool cycles for long training on a fanless Mac.

Training runs for `work_minutes`, then (at the end of the current epoch) pauses for
`pause_minutes`, sends a macOS notification, and before resuming waits until macOS
reports no thermal or performance warning. Pausing never changes the result: the
model, optimizer and sampling state stay in memory, and a resume file is saved too.
"""
import subprocess
import time

from .sensors import thermal_state as thermal_warning  # noqa: F401  (kept for callers)


def notify(title: str, text: str):
    """macOS notification (Notification Centre). Silently skipped if unavailable."""
    t, m = title.replace('"', "'"), text.replace('"', "'")
    try:
        subprocess.run(["osascript", "-e", f'display notification "{m}" with title "{t}"'],
                       timeout=10, capture_output=True)
    except Exception:
        pass


class Cooler:
    def __init__(self, cfg, run_name: str, on_state=None):
        s = cfg.get("schedule", {})
        self.enabled = s.get("enabled", False)
        self.work = s.get("work_minutes", 20) * 60
        self.pause = s.get("pause_minutes", 10) * 60
        self.wait_cool = s.get("wait_for_cool", True)
        self.max_wait = s.get("max_cool_wait_minutes", 30) * 60
        self.do_notify = s.get("notify", True)
        self.run = run_name
        self.on_state = on_state or (lambda **kw: None)
        self.since = time.time()

    def info(self) -> dict:
        """Schedule fields for the training log, so the dashboard can show the next cool-down."""
        return {"schedule_enabled": self.enabled, "cycle_started": self.since,
                "work_s": self.work, "pause_s": self.pause}

    @staticmethod
    def _dur(sec: float) -> str:
        return f"{sec / 60:.0f} min" if sec >= 60 else f"{sec:.0f} s"

    def maybe_pause(self, progress: str):
        """Call at the end of each epoch. Blocks while cooling."""
        if not self.enabled or time.time() - self.since < self.work:
            return
        until = time.time() + self.pause
        msg = f"{self.run}: {progress}. Cooling for {self._dur(self.pause)}."
        print(f"[cooling] {msg}", flush=True)
        if self.do_notify:
            notify("Zenith AI · pausing", msg)
        self.on_state(status="paused", resume_at=until, reason="scheduled cool-down")
        time.sleep(self.pause)

        if self.wait_cool:
            deadline = time.time() + self.max_wait
            while (w := thermal_warning()) and time.time() < deadline:
                print(f"[cooling] still warm ({w}), waiting 2 more minutes", flush=True)
                self.on_state(status="paused", resume_at=time.time() + 120, reason=f"waiting for Mac to cool: {w}")
                time.sleep(120)

        print(f"[cooling] resuming {self.run}", flush=True)
        if self.do_notify:
            notify("Zenith AI · resuming", f"{self.run}: {progress}. Training again.")
        self.since = time.time()
        self.on_state(status="running", resume_at=None, reason=None, **self.info())
