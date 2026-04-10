# Texture Channel Discovery Pipeline

## Overview

The goal is to replace manual live browsing of layer/channel combinations with a systematic offline calibration workflow. A short Python script analyzes the MobileNetV3 ONNX model against sample imagery, identifies which channels respond most strongly to user-defined texture regions, and produces named presets that are loaded directly into the C++ pipeline at runtime.

---

## The Problem

Browsing channels interactively in the live application (via `/model/layer/index` and `/model/channel`) is:
- **Slow** — must sweep 500+ channels across 90+ layers manually
- **Hard to remember** — no persistent record of what worked
- **Not repeatable** — results depend on the current scene at the moment of browsing

We need a methodical off-line calibration step to extract this knowledge once and encode it as reusable presets.

---

## Proposed Workflow

```
[offline]                              [runtime]
 sample image/clip                      config.json presets
      │                                        │
      ▼                                        ▼
 texture_discovery.py  ──────────────►  ProcessorTextureSynthesis
  (runs ONNX model,                     (loads preset, extracts
   ranks channels,                       selected channels,
   writes presets)                       outputs segmentation mask)
```

---

## Phase 1: Python Analysis Tool (`tools/texture_discovery.py`)

### Inputs
1. **A sample image or video frame** (e.g., a screenshot of a scene you care about)
2. **A region of interest mask** — one of:
   - A hand-drawn binary mask (white = texture of interest, black = background)
   - A rectangular crop definition (`x, y, w, h`)
   - An interactive mode where you click to paint the ROI with a simple GUI

### Process

```python
# Pseudo-code
model = onnxruntime.load("mobilenet_v3_features.onnx")
image = load_and_preprocess(sample_image)  # normalized, resized to model input

roi_mask = load_or_draw_mask()  # user-defined region

# Run inference, collect all intermediate layer outputs
all_layer_outputs = model.run_all_layers(image)

# For each layer and each channel:
results = []
for layer_name, blob in all_layer_outputs.items():
    # blob shape: [C, H, W]
    for channel_idx in range(blob.shape[0]):
        channel_map = blob[channel_idx]  # [H, W]
        
        # Resize channel map to match ROI mask
        channel_resized = cv2.resize(channel_map, mask_size)
        
        # Compute contrast: mean inside ROI vs. mean outside
        inside_score  = channel_resized[roi_mask > 0].mean()
        outside_score = channel_resized[roi_mask == 0].mean()
        contrast = inside_score - outside_score
        
        results.append((contrast, layer_name, channel_idx))

# Rank by contrast, top-N candidates are the "texture channels"
results.sort(reverse=True)
top_channels = results[:20]
```

### Outputs

A ranked list per texture:
```
Texture "leaves":
  Rank 1:  layer=block1/conv, ch=42, contrast=0.87
  Rank 2:  layer=block1/conv, ch=17, contrast=0.81
  Rank 3:  layer=block2/relu, ch=3,  contrast=0.74
  ...
```

### Interactive Mode Option

A lightweight Tkinter or OpenCV-based window where you:
1. Load a frame from camera/file
2. Paint a mask with mouse clicks (left = texture region, right = background)
3. Press Enter → script runs analysis and prints ranked channels

---

## Phase 2: Preset Format (`config.json` or `presets.json`)

Named presets stored as a JSON sidecar alongside the model:

```json
{
  "texture_presets": [
    {
      "name": "leaves",
      "layer_index": 8,
      "channels": [42, 17, 3],
      "combine_mode": "max",
      "blur_sigma": 2.0,
      "threshold": 80
    },
    {
      "name": "bark",
      "layer_index": 5,
      "channels": [7, 23],
      "combine_mode": "mean",
      "blur_sigma": 1.5,
      "threshold": 60
    },
    {
      "name": "smooth_wall",
      "layer_index": 3,
      "channels": [1],
      "combine_mode": "max",
      "blur_sigma": 4.0,
      "threshold": 120,
      "invert": true
    }
  ]
}
```

---

## Phase 3: C++ Integration (`ProcessorTextureSynthesis`)

### New parameters

| OSC Address | Type | Description |
|:---|:---|:---|
| `/model/preset` | INT | Load preset by index (from presets.json) |
| `/model/channels` | STRING | Manual channel list, e.g. `"42 17 3"` |
| `/model/preset/name` | STRING (read-only) | Name of currently active preset |

### Logic change

When `/model/channel` is -1 (combined mode), instead of applying combine_mode across **all** channels, apply it only across the **selected channel list**. This dramatically reduces noise.

```cpp
// Current: iterate all channels
for (int c = 0; c < channels; c++) { ... }

// Proposed: iterate only selected channels
for (int c : m_selected_channels) { ... }
```

Loading presets on startup:
```cpp
void ProcessorTextureSynthesis::loadPresets(const std::string& path) {
    // parse JSON, populate m_presets vector
    // set m_selected_channels from active preset
}
```

---

## Phase 4: Multi-Layer Combination (Optional Extension)

Each preset could specify channels from **different layers**, allowing compound texture queries:

```json
{
  "name": "leaves_fine",
  "layer_channels": [
    { "layer_index": 5, "channels": [42, 17] },
    { "layer_index": 8, "channels": [3] }
  ],
  "combine_mode": "mean"
}
```

The extraction loop would call `net.forward()` once per unique layer, extract the specified channels from each, resize all to the same spatial resolution, and combine. This adds two or three forward passes (still fast since MobileNetV3 caches intermediate activations).

> [!NOTE]
> Multi-layer combination is technically straightforward but requires benchmarking to confirm it stays within the real-time budget. Start with same-layer presets first.

---

## Implementation Order

1. **Write `tools/texture_discovery.py`** with interactive mask drawing and channel ranking
2. **Define preset JSON schema** and test with a sample scene
3. **Add preset loader to C++ processor** (load JSON, apply channel list)
4. **Add `/model/preset` OSC control** for switching presets at runtime
5. *(Optional)* Multi-layer extension

---

## Dependencies

- Python: `onnxruntime`, `numpy`, `opencv-python`
- C++: A lightweight JSON parser (`nlohmann/json` — check if already in project, or use a header-only include)

---

## Open Questions

> [!IMPORTANT]
> 1. Should the calibration tool use static images, or extract frames from live video? Video frames give better statistical coverage of a texture at different scales/lighting.
> 2. Should presets be stored in the existing `config.json` or a separate sidecar file next to the ONNX model?
> 3. How many presets per session do you anticipate? (a dozen? hundreds?)
