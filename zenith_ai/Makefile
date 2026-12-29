# Zenith AI — run everything from here. You never need to call Python directly.
#   make setup      one-time: Python environment (on the Mac, ~/.venvs/zenith)
#   make metadata   download the dataset catalogue + make the location-based split
#   make download   download image patches (count = max_patches in config.toml)
#   make train      train the model
#   make evaluate   score it on unseen test regions -> results/
#   make export     ONNX float32 + int8 for C++ -> models/
#   make frames     write test patches as raw sensor frames for C++
#   make cpp        build the C++ program
#   make run        run the C++ program on the frames (CPU, 1 thread)
#   make dashboard  local dashboard at http://127.0.0.1:8765 (default target)
#   make all        metadata -> download -> train -> evaluate -> export -> frames -> cpp -> run

VENV   := $(HOME)/.venvs/zenith
PY     := $(VENV)/bin/python
SCRIPT := python/scripts
BUILD  := $(HOME)/.cache/zenith-build
BIN    := $(BUILD)/zenith_triage
FRAMES := data/frames
THREADS ?= 1
EPOCHS  ?=
LIMIT   ?=

.PHONY: setup metadata download train evaluate export frames cpp run run-coreml all clean-build dashboard pipeline cv cv-compare

dashboard:
	$(PY) $(SCRIPT)/dashboard.py

setup:
	python3 -m venv $(VENV)
	$(VENV)/bin/pip install --upgrade pip
	$(VENV)/bin/pip install -r requirements.txt
	brew list onnxruntime >/dev/null 2>&1 || brew install onnxruntime
	brew list nlohmann-json >/dev/null 2>&1 || brew install nlohmann-json

metadata:
	$(PY) $(SCRIPT)/fetch_metadata.py

download:
	$(PY) $(SCRIPT)/download.py $(if $(LIMIT),--limit $(LIMIT))

train:
	$(PY) $(SCRIPT)/train.py $(if $(EPOCHS),--epochs $(EPOCHS))

evaluate:
	$(PY) $(SCRIPT)/evaluate.py

export:
	$(PY) $(SCRIPT)/export.py

frames:
	$(PY) $(SCRIPT)/make_frames.py --count 10

cpp:
	cmake -S cpp -B $(BUILD) -DCMAKE_BUILD_TYPE=Release
	cmake --build $(BUILD) -j

run: cpp
	$(BIN) --model models/zenith_tiny.int8.onnx --meta models/zenith_tiny.json \
	       --threads $(THREADS) --out results/downlink --json results/triage_summary.json $(FRAMES)/*.zf

run-coreml: cpp
	$(BIN) --model models/zenith_tiny.onnx --meta models/zenith_tiny.json \
	       --coreml --out results/downlink $(FRAMES)/*.zf

all: metadata download train evaluate export frames run

# Cross-validation by region (5 trainings). cv-compare runs it with and without hard mining.
cv:
	$(PY) $(SCRIPT)/cv.py $(if $(EPOCHS),--epochs $(EPOCHS))

cv-compare:
	$(PY) $(SCRIPT)/cv.py --no-hard-mining $(if $(EPOCHS),--epochs $(EPOCHS))
	$(PY) $(SCRIPT)/cv.py $(if $(EPOCHS),--epochs $(EPOCHS))
	$(PY) $(SCRIPT)/cv.py --compare plain hard

# download -> train -> evaluate -> export -> frames -> C++ run, in order (stops at the first failure)
pipeline:
	$(MAKE) download LIMIT=$(LIMIT)
	$(MAKE) train EPOCHS=$(EPOCHS)
	$(MAKE) evaluate
	$(MAKE) export
	$(MAKE) frames
	$(MAKE) run

clean-build:
	rm -rf $(BUILD)
