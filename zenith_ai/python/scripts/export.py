"""Step 5: export the trained model for C++.

Writes to models/:
  zenith_tiny.onnx       float32 model
  zenith_tiny.int8.onnx  8-bit quantized model (what small space chips want)
  zenith_tiny.json       everything the C++ side needs: bands, scaling, sizes, classes
and prints how much the int8 version disagrees with float32.
--name NAME exports models/NAME.pt to NAME.onnx / NAME.int8.onnx / NAME.json instead.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
import onnxruntime as ort
import torch
from onnxruntime.quantization import CalibrationDataReader, QuantFormat, QuantType, quantize_static
from onnxruntime.quantization.shape_inference import quant_pre_process

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from zenith.common import BAND_NAMES, CLIP_MAX, REFLECTANCE_SCALE, band_indices, load_config, models_dir  # noqa: E402
from zenith.data import N_CLASSES, PatchDataset  # noqa: E402
from zenith.model import WithSoftmax, ZenithNet, count_params  # noqa: E402

N_CALIB = 32


class Calib(CalibrationDataReader):
    def __init__(self, ds, n):
        self.it = iter(ds[i][0][None].numpy() for i in range(min(n, len(ds))))

    def get_next(self):
        x = next(self.it, None)
        return None if x is None else {"frame": x}


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--name", default="zenith_tiny")
    name = ap.parse_args().name
    cfg = load_config(); m = cfg["model"]; out = models_dir(cfg)
    ckpt = torch.load(out / f"{name}.pt", map_location="cpu", weights_only=False)
    width = ckpt["state_dict"]["body.0.0.weight"].shape[0]
    net = ZenithNet(len(m["bands"]), N_CLASSES, width); net.load_state_dict(ckpt["state_dict"])
    model = WithSoftmax(net).eval()
    S = m["input_size"]
    dummy = torch.zeros(1, len(m["bands"]), S, S)

    f32 = out / f"{name}.onnx"
    torch.onnx.export(model, (dummy,), str(f32), input_names=["frame"], output_names=["probs"],
                      opset_version=17, dynamo=True, external_data=False)
    print(f"float32 -> {f32}  ({f32.stat().st_size / 1e3:.0f} KB)")

    pre, i8 = out / f"{name}.pre.onnx", out / f"{name}.int8.onnx"
    quant_pre_process(str(f32), str(pre))
    calib_ds = PatchDataset(cfg, "train")
    quantize_static(str(pre), str(i8), Calib(calib_ds, N_CALIB), quant_format=QuantFormat.QDQ,
                    activation_type=QuantType.QUInt8, weight_type=QuantType.QInt8, per_channel=True)
    pre.unlink(missing_ok=True)
    print(f"int8    -> {i8}  ({i8.stat().st_size / 1e3:.0f} KB)")

    # How close is int8 to float32? Compare class decisions on a few validation patches.
    val = PatchDataset(cfg, "val")
    s32 = ort.InferenceSession(str(f32), providers=["CPUExecutionProvider"])
    s8 = ort.InferenceSession(str(i8), providers=["CPUExecutionProvider"])
    agree, maxdiff = [], 0.0
    for i in range(min(16, len(val))):
        x = val[i][0][None].numpy()
        p32, p8 = s32.run(None, {"frame": x})[0], s8.run(None, {"frame": x})[0]
        agree.append((p32.argmax(1) == p8.argmax(1)).mean()); maxdiff = max(maxdiff, float(np.abs(p32 - p8).max()))
    print(f"int8 vs float32: same class on {np.mean(agree):.1%} of cells, max prob difference {maxdiff:.3f}")

    meta = {
        "model": f"ZenithNet w{width}", "width": width, "parameters": count_params(net), "val_miou": ckpt.get("val_miou"),
        "bands": m["bands"], "band_indices": band_indices(cfg), "all_band_names": BAND_NAMES,
        "reflectance_scale": REFLECTANCE_SCALE, "clip_max": CLIP_MAX,
        "input_size": S, "stride": m["stride"], "tile": m["tile"],
        "classes": m["classes"], "keep_threshold": cfg["decide"]["keep_threshold"],
    }
    (out / f"{name}.json").write_text(json.dumps(meta, indent=2))
    print(f"metadata -> {out / f'{name}.json'}")


if __name__ == "__main__":
    main()
