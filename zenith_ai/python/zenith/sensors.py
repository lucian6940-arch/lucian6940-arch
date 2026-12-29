"""Mac health readings without admin rights: chip temperatures, battery, load, GPU, thermal state.

Chip temperatures come from Apple Silicon's HID temperature sensors (the same source tools
like Stats/macmon use). Any reading that is unavailable is returned as None.
"""
import ctypes
import ctypes.util
import os
import re
import subprocess
import time

_cf = ctypes.cdll.LoadLibrary(ctypes.util.find_library("CoreFoundation"))
_iokit = ctypes.cdll.LoadLibrary(ctypes.util.find_library("IOKit"))

_cf.CFStringCreateWithCString.restype = ctypes.c_void_p
_cf.CFStringCreateWithCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
_cf.CFNumberCreate.restype = ctypes.c_void_p
_cf.CFNumberCreate.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
_cf.CFDictionaryCreate.restype = ctypes.c_void_p
_cf.CFDictionaryCreate.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_void_p),
                                   ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
_cf.CFArrayGetCount.restype = ctypes.c_long
_cf.CFArrayGetCount.argtypes = [ctypes.c_void_p]
_cf.CFArrayGetValueAtIndex.restype = ctypes.c_void_p
_cf.CFArrayGetValueAtIndex.argtypes = [ctypes.c_void_p, ctypes.c_long]
_cf.CFStringGetCString.restype = ctypes.c_bool
_cf.CFStringGetCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_long, ctypes.c_uint32]
_cf.CFRelease.argtypes = [ctypes.c_void_p]

_iokit.IOHIDEventSystemClientCreate.restype = ctypes.c_void_p
_iokit.IOHIDEventSystemClientCreate.argtypes = [ctypes.c_void_p]
_iokit.IOHIDEventSystemClientSetMatching.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
_iokit.IOHIDEventSystemClientCopyServices.restype = ctypes.c_void_p
_iokit.IOHIDEventSystemClientCopyServices.argtypes = [ctypes.c_void_p]
_iokit.IOHIDServiceClientCopyProperty.restype = ctypes.c_void_p
_iokit.IOHIDServiceClientCopyProperty.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
_iokit.IOHIDServiceClientCopyEvent.restype = ctypes.c_void_p
_iokit.IOHIDServiceClientCopyEvent.argtypes = [ctypes.c_void_p, ctypes.c_int64, ctypes.c_int32, ctypes.c_int64]
_iokit.IOHIDEventGetFloatValue.restype = ctypes.c_double
_iokit.IOHIDEventGetFloatValue.argtypes = [ctypes.c_void_p, ctypes.c_int32]

_UTF8 = 0x08000100
_TEMP_EVENT = 15                                   # kIOHIDEventTypeTemperature
_TEMP_FIELD = _TEMP_EVENT << 16


def _cfstr(s: str):
    return _cf.CFStringCreateWithCString(None, s.encode(), _UTF8)


def _cfnum(n: int):
    v = ctypes.c_int32(n)
    return _cf.CFNumberCreate(None, 3, ctypes.byref(v))      # kCFNumberSInt32Type


def _str(cf) -> str:
    buf = ctypes.create_string_buffer(256)
    return buf.value.decode() if cf and _cf.CFStringGetCString(cf, buf, 256, _UTF8) else ""


_client = None


def chip_temperatures() -> dict[str, float]:
    """{sensor name: °C} from the SoC's temperature sensors. Empty dict if unavailable."""
    global _client
    try:
        if _client is None:
            _client = _iokit.IOHIDEventSystemClientCreate(None)
            keys = (ctypes.c_void_p * 2)(_cfstr("PrimaryUsagePage"), _cfstr("PrimaryUsage"))
            vals = (ctypes.c_void_p * 2)(_cfnum(0xFF00), _cfnum(5))
            match = _cf.CFDictionaryCreate(None, keys, vals, 2, None, None)
            _iokit.IOHIDEventSystemClientSetMatching(_client, match)
        services = _iokit.IOHIDEventSystemClientCopyServices(_client)
        if not services:
            return {}
        out, product = {}, _cfstr("Product")
        for i in range(_cf.CFArrayGetCount(services)):
            svc = _cf.CFArrayGetValueAtIndex(services, i)
            name = _str(_iokit.IOHIDServiceClientCopyProperty(svc, product))
            ev = _iokit.IOHIDServiceClientCopyEvent(svc, _TEMP_EVENT, 0, 0)
            if ev:
                t = _iokit.IOHIDEventGetFloatValue(ev, _TEMP_FIELD)
                _cf.CFRelease(ev)
                if name and 0 < t < 130 and "tcal" not in name:
                    out[name] = round(t, 1)
        _cf.CFRelease(services)
        return out
    except Exception:
        return {}


def _run(cmd) -> str:
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=5).stdout
    except Exception:
        return ""


def battery() -> dict:
    out = _run(["ioreg", "-rn", "AppleSmartBattery"])
    def num(key):
        m = re.search(rf'"{key}" = (\d+)', out)
        return int(m.group(1)) if m else None
    def flag(key):
        m = re.search(rf'"{key}" = (Yes|No)', out)
        return (m.group(1) == "Yes") if m else None
    t = num("Temperature")
    return {"percent": num("CurrentCapacity"), "charging": flag("IsCharging"),
            "plugged_in": flag("ExternalConnected"), "temp_c": round(t / 100, 1) if t else None}


def gpu_utilisation() -> int | None:
    m = re.search(r'"Device Utilization %"=(\d+)', _run(["ioreg", "-r", "-d", "1", "-c", "IOAccelerator"]))
    return int(m.group(1)) if m else None


def thermal_state() -> str | None:
    """None when macOS reports no thermal/performance warning, else the warning text."""
    out = _run(["pmset", "-g", "therm"])
    warn = [ln.strip() for ln in out.splitlines() if "warning level" in ln.lower() and "no " not in ln.lower()]
    return "; ".join(warn) or None


def memory_used_pct() -> float | None:
    out = _run(["vm_stat"])
    page = re.search(r"page size of (\d+)", out)
    def pages(label):
        m = re.search(rf"{label}:\s+(\d+)", out)
        return int(m.group(1)) if m else 0
    total = int(_run(["sysctl", "-n", "hw.memsize"]).strip() or 0)
    if not page or not total:
        return None
    used = (pages("Pages active") + pages("Pages wired down") + pages("Pages occupied by compressor")) * int(page.group(1))
    return round(100 * used / total, 1)


def snapshot() -> dict:
    temps = chip_temperatures()
    cpu = [v for k, v in temps.items() if re.search(r"(pACC|eACC|tdie|PMU tdie|CPU)", k, re.I)]
    gpu = [v for k, v in temps.items() if "GPU" in k.upper()]
    return {
        "time": time.time(),
        "chip_max_c": max(temps.values()) if temps else None,
        "cpu_avg_c": round(sum(cpu) / len(cpu), 1) if cpu else None,
        "gpu_avg_c": round(sum(gpu) / len(gpu), 1) if gpu else None,
        "sensors": len(temps),
        "battery": battery(),
        "gpu_util_pct": gpu_utilisation(),
        "load_1m": round(os.getloadavg()[0], 2),
        "cores": os.cpu_count(),
        "memory_pct": memory_used_pct(),
        "thermal_warning": thermal_state(),
    }


if __name__ == "__main__":
    import json
    print(json.dumps(chip_temperatures(), indent=1))
    print(json.dumps(snapshot(), indent=1))
