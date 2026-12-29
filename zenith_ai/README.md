# Zenith AI — on-board satellite image triage (prototype)

Goal: on the satellite, decide which parts of each image are worth sending to Earth.
v0 scope: classify every 8x8 px cell as clear / thick cloud / thin cloud / cloud shadow,
score each 64x64 px tile, keep the useful tiles and drop the rest.

- **Python** (training, on the ground): `python/`
- **C++** (what would fly): `cpp/`
- **Data**: CloudSEN12+ Level-1C, 10,000 human-labelled Sentinel-2 patches from 131 countries
  (~15.5 GB total; we download only as many as `max_patches` in `config.toml`).

## Results so far

Tested on 771 image patches from regions the model never saw in training:

| Measure | Result |
|---|---|
| Data sent to Earth (keep threshold 0.5) | 55% |
| Clear pixels still delivered at that setting | 89% |
| Pixel accuracy, 4 classes | 86% |
| Mean IoU | 0.64 (clear 0.85, thick cloud 0.80, shadow 0.49, thin cloud 0.43) |
| Model size | 20,660 parameters, 53 KB as int8 |
| C++ inference, 512x512 px patch, one laptop CPU thread | about 3.5 ms |

![Share of clear pixels delivered against share of data sent](results/downlink_curve.png)

Thin cloud is the main weakness: 28% of thin-cloud pixels are classed as clear.
The accuracy figures are for the full-precision model; the C++ timing uses the int8 model.
Nothing has been run on flight hardware yet.

## Quick start

Written for macOS with Homebrew. The trained model is included in `models/`; the images are not,
so run the steps in order to download them.

```
make setup        # once
make metadata     # catalogue + location-based split
make download     # images (set max_patches in config.toml, or LIMIT=500)
make train        # EPOCHS=... to override
make evaluate     # -> results/test_report.json, results/downlink_curve.png
make export       # -> models/zenith_tiny.onnx, .int8.onnx, .json
make frames       # test patches as raw sensor frames
make run          # C++ triage on those frames, 1 CPU thread, int8 model
```

## Dashboard (temporary dev tool)

`make dashboard`, then open http://127.0.0.1:8765. It shows data, the location split on a map,
live training, evaluation, a patch viewer (image / label / prediction / kept tiles) and the C++
results, with buttons that run the same `make` steps. It only reads files the pipeline writes,
so `python/scripts/dashboard.py` and `python/dashboard/` can be deleted later with nothing else changing.

## Where things live

| What | Where |
|---|---|
| Code, config, models, results | this folder |
| Images | `data/raw/<continent>/` (not in the repository) |
| Python environment | `~/.venvs/zenith` (outside the project; it can't live on a FAT32 drive) |
| C++ build | `~/.cache/zenith-build` |

## The split (why our numbers are honest)

The world is cut into 5x5 degree blocks. Each block is entirely train, val or test,
chosen per continent, so the model is always tested on places it has never seen.
Set `[split] method = "official"` to compare against the dataset's own split.

## Raw formats

- `.zf` sensor frame: `"ZFRM"`, u16 version, u16 bands, u32 height, u32 width, u32 reserved, then u16 pixels `[band][row][col]`.
- `.pkt` downlink packet: `"ZPKT"`, u16 version, u16 tile, u16 tiles per side, u16 kept, then 8-byte tile records
  (tx, ty, clear/thick/thin/shadow 0-255, priority 0-255, flags: bit0 kept, bit1 no data).
- `.tiles`: all 13 bands of each kept tile, in record order.

## Notes

- Dataset: [CloudSEN12+](https://huggingface.co/datasets/tacofoundation/cloudsen12) (CC0 1.0).
- Mac timings are far faster than flight hardware. Compare parameters, model size, int8 accuracy
  and single-thread latency, not absolute speed.
