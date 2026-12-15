# ML models in the CV pipeline (plan)

Status: agreed 2026-12-14 (scope, R1-R6 and the order, in chat). Step 1 built 2026-12-14
(`src/cv/models/ModelRunner`); load check done (results under Order); steps 2-4 not started.
Each model gets a manual test cue in `proj/ml-dev/` (`texturesynthesis-test.lua` so far). The
items under Open were not discussed.

## Scope (chat, 2026-12-14)

Run neural-network models on the camera image and hand their results to cues. Wanted: MediaPipe
selfie / multiclass segmentation, pose, hand and face-mesh landmarks, the detectors those use, and
other models later (depth, other segmenters, YOLO-style detectors). The one model running today is
`ProcessorTextureSynthesis` (MobileNetV3 feature maps, `models/mobilenet_v3_features.onnx`).

## What a model gives back decides where it goes

| Output | Models | Fits `ICVProcessor` today? |
|---|---|---|
| **Image** (mask, depth, feature map) | selfie / multiclass segmentation, MiDaS, Depth Anything, the MobileNet features | Yes: an image to find contours in, layers to measure, textures to publish |
| **Points per instance** (person, hand, face) | pose (33), hand (21), face mesh (468/478), single-pass multi-person pose | No: no image, and a processor hands on only images |
| **Boxes** (+ a few points, a class, a score) | MediaPipe palm / person detectors, YuNet faces, YOLO | No; for MediaPipe mostly the first stage of a landmark model |

A processor "only makes images" (`ICVProcessor.hpp`, `CLAUDE.md`). That stays true under this plan.

## Agreed (chat, 2026-12-14)

### R1. One model runner, two consumers

A class that owns running one model, `src/cv/models/ModelRunner` (name open), shared by:

- **Image models stay processors.** `/cv/process "basic segment"`. A segmentation or depth
  processor resizes its result to the **frame** size, so it runs beside other processors and its
  mask is a layer measured over their contours. Only the MobileNet processor keeps `runsAlone()`
  (its maps are exploratory and not frame-sized).
- **Points and box models are a new kind beside processors**, chosen by a new
  `/cv/models "pose hands"` (like `/cv/process`, a space-separated list of names). Their results
  go into a new section of `AnalysisData`. ContourSet never sees them.

The runner owns what `ProcessorTextureSynthesis` does today and every model would repeat: the
`<prefix>/path` setting with its deferred reload (and the "same path replayed does not reload"
guard), resolving a relative path against `$ANIMISM_ROOT`, the network and its mutex, the
`try_to_lock` skip during a load, the rate-limited "no model" warning, backend/target choice,
guarded `forward()`, and the layer-name list. A consumer **holds** a runner and appends its
`Parameter`s to its own `getParameters()` list. A consumer is not *derived* from one.

*Alternative:* an intermediate base class `ModelProcessor : ICVProcessor` with virtual
`preprocess`/`postprocess` hooks. Cost: almost nothing is shared beyond the plumbing above,
because preparing the input and decoding the output differ per model. Also, a base under
`ICVProcessor` cannot serve the points/box models that are not processors, and one consumer
cannot hold two models (the detector and landmark stages of R5).

*Alternative:* add an optional points field to `ICVProcessor::AnalysisInput`. Cost: breaks "a
processor only makes images"; a points model would have to produce a fake contour image to exist,
and contour selection (`/cv/process` order, `runsAlone`) would start applying to things that have
no contours.

### R2. A Lua API for point sets in general, not for each model

```lua
analysis:num_instances("pose")            -- people / hands / faces this frame
analysis:point_x("pose", i, k)            -- and point_y, point_z, point_score; i and k 1-based
analysis:point_index("pose", "left_wrist")
analysis:instance_id("pose", i)           -- stable across frames
analysis:box("pose", i)                   -- x, y, w, h, for a set that has boxes
analysis:instance_score("pose", i)
```

The set name is the model's name in `/cv/models`. x and y use the same space as
`contour_points` (0-1, y up), so a cue can mix a hand with a contour without converting. Point
names come from the model's description file (R3).

Instances need ids that stay the same between frames, plus start / sustain / end events, like
contours' `id` and `noteOn_idx` / `sustain_idx` / `noteOff_prev_idx`. Otherwise "hand 1" swaps
between two hands from frame to frame. ContourSet::track matches by centroid within
`/cv/track_radius`. That matching moves somewhere both can use, and instances match by the mean
of their points.

*Alternative:* one set of methods per model (`analysis:pose_x(i, k)`, `analysis:hand_x(...)`).
Cost: every new model is C++ in `CVAnalysis_FFI`, `cvgl_annotations.lua` and `.luarc.json`,
which works against "other models later".

### R3. A model is an `.onnx` or `.tflite` file plus a description file

The runner picks the importer by extension (`readNetFromONNX` / `readNetFromTFLite`), so
MediaPipe's own files are used as published, with no conversion step (agreed in chat
2026-12-14, after the load check: face mesh exists only as `.tflite`).

Beside `pose.onnx`, a `pose.json` (format open) gives:

- input: size, layout (NCHW / NHWC), colour order, scale or mean/std
- decoder: which one, and its settings
- point names, for `point_index`

Decoders are C++, and there are few kinds: **image map**, **points by regression**, **points
from heatmaps**, **SSD with anchors** (MediaPipe's detectors), **YOLO**. A new model of a kind
that already exists is two files and no build. A new kind is C++. This is how shaders already
work (a user operation is a `.fs` with a header, no build step).

*Alternative:* one C++ class per model. Cost: a build and an engine change for every model,
including ones that differ from an existing model only in input size or normalisation.

### R4. OpenCV `dnn` first, with the runtime replaceable

Homebrew's OpenCV here is 5.1, which has the rewritten ONNX importer. opencv_zoo publishes
MediaPipe palm detection, hand pose, person detection and pose models already converted to ONNX
and run with OpenCV `dnn`, with demo code that does the decoding. Face mesh is not among them
(it has YuNet for face detection). All model access goes through the runner (R1), so
**ONNX Runtime** can be added behind it when a model fails to load, or when speed needs the
CoreML execution provider (Apple GPU / Neural Engine).

*Alternative:* ONNX Runtime from the start. Gains: wider operator coverage (transformer-based
depth and segmentation), CoreML acceleration, and NHWC tflite conversions load more reliably.
Cost: a new dependency to build and find, and none of the models in scope is yet known to need it.

### R5. Two-stage landmark models: we write the pipeline

The MediaPipe hand, face-mesh and pose landmark models run on a **crop**: a detector finds the
palm / face / person, the frame is cropped and rotated around it, the landmark model runs on the
crop, and the next frame crops from the previous landmarks instead of running the detector again.
That logic is MediaPipe's graph, not part of the ONNX files, so it is ours to write, once, as a
model kind whose description names two networks. opencv_zoo's demo code shows the decoding for
the hand version.

For pose, single-pass multi-person models (MoveNet MultiPose, YOLO-pose) give people and points
in one forward pass, with no crop stage, and are the cheaper first points model.

### R6. Models run on their own thread

Processors run on the camera thread inside `m_process_lock` (`CVPipeline::processFrame` →
`preprocess`), so a slow processor drops whole frames from the pipeline.
`ProcessorTextureSynthesis`'s inference already runs there. Points / box models run off that
thread, at their own rate, newest frame wins (as `NewestGate` does for tracking). Each result is
joined to the newest analysis frame. Image-model processors stay on the camera thread for now,
because their output feeds contour finding in the same frame.

## Order

1. **Runner.** Extract it and move `ProcessorTextureSynthesis` onto it, with no change in behaviour.
2. **Segmentation as an image processor.** Tests the description file and input preparation
   (colour order, layout, normalisation) with no new output kind. Frame-sized mask, measurable
   beside `basic`.
3. **Points, single-pass pose.** Brings in `/cv/models`, the model thread, the `AnalysisData`
   section, the Lua API and instance tracking.
4. **Two-stage hands, then face mesh.** Detector + crop + landmark + reusing the previous crop.

Before step 2 or 3, a load check: `readNetFromONNX` on each candidate file, printing input and
output shapes and running one forward pass, to find out early whether a file needs ONNX Runtime.

### Load check (measured 2026-12-14, OpenCV 5.1.0, CPU, random input)

OpenCV 5.1 also has `readNetFromTFLite`, so MediaPipe's own `.tflite` files (from its `.task`
bundles) were tried as well. Homebrew's build has `ONNX Runtime: NO`, so `ENGINE_ORT` is not
available; adding ONNX Runtime means linking it ourselves behind the runner.

| File | Input | Loads | Forward |
|---|---|---|---|
| opencv_zoo `palm_detection_mediapipe_2023feb.onnx` | 1x192x192x3 f32 | yes | 1.8 ms |
| opencv_zoo `handpose_estimation_mediapipe_2023feb.onnx` | 1x224x224x3 | yes | 1.2 ms |
| opencv_zoo `person_detection_mediapipe_2023mar.onnx` | 1x3x224x224 | yes | 2.2 ms |
| opencv_zoo `pose_estimation_mediapipe_2023mar.onnx` | 1x256x256x3 | yes | 2.1 ms |
| opencv_zoo `face_detection_yunet_2023mar.onnx` | 1x3x640x640 | yes | 2.3 ms |
| opencv_zoo `human_segmentation_pphumanseg_2023mar.onnx` | 1x3x192x192 | yes | 2.5 ms |
| MoveNet MultiPose lightning (`Xenova/movenet-multipose-lightning`, fp32) | 1xHxWx3 **int32**, H/W free | yes | 4.8 ms at 256x256 |
| MediaPipe `selfie_segmenter.tflite` | 1x3x256x256 (importer: NCHW) | yes | 2.0 ms |
| MediaPipe `selfie_multiclass_256x256.tflite` | 1x3x256x256 | yes | **fails**: conv channel mismatch |
| MediaPipe face landmarker: `face_detector.tflite` | 1x3x128x128 | yes | 0.9 ms |
| MediaPipe face landmarker: `face_landmarks_detector.tflite` (478 points) | 1x3x256x256 | yes | 3.3 ms |
| MediaPipe face landmarker: `face_blendshapes.tflite` | 1x146x2 | yes | 0.8 ms |
| MediaPipe pose landmarker: `pose_detector.tflite` | – | **fails**: op `DENSIFY` | – |
| MediaPipe pose landmarker: `pose_landmarks_detector.tflite` | 1x3x256x256 | yes | 4.4 ms |

On a real image (OpenCV's `messi5.jpg`): the TFLite selfie mask and the ONNX PP-HumanSeg mask
are both the person's shape and in register (IoU 0.67; the selfie model also takes in the
ground at the feet), so both importers handle layout correctly. MoveNet finds the person (score
0.62) with keypoints on the joints. Not checked against a reference implementation's numbers.

Face mesh, which opencv_zoo lacks, loads from MediaPipe's own file. The two failures have
working alternatives: PP-HumanSeg or the binary selfie model for segmentation, and opencv_zoo's
ONNX person detector, the same network as `pose_detector.tflite`. YOLO-pose was not tried
(Ultralytics, AGPL-3.0).

## Open

- **Where description files and models live.** A `paths.models` list resolved like
  `paths.shaders` (repo `models/` plus a project's own folder) is the obvious shape. Not
  discussed.
- **Model files in a public repo.** `models/mobilenet_v3_features.onnx` (11 MB) is committed
  directly. Several more models make the repo heavy. Options: a fetch script, Git LFS, or keep
  committing. Licences differ per model (MediaPipe is Apache-2.0; check each opencv_zoo entry).
- **Latency.** A model result can be a frame or more older than the analysis frame it is joined
  to. Whether a cue needs that age (`analysis:points_time(set)`, say) depends on whether any cue
  would use it. Not added until one would.
- **z.** MediaPipe gives z relative to the hips (pose) or the wrist (hand), and separately world
  coordinates in metres. Which one `point_z` returns, or whether both are exposed, is open.
- **Drawing points in GL** (a skeleton overlay, points as a texture). Out of this plan. A cue
  can draw them through whatever it draws contours with.
- **Instance tracking and the cue snapshot.** Start / end events describe this frame against the
  last one, the same as contours' note lists. A cue that loads mid-stream sees current ids and
  no history, which is what contours do today too.
- **`docs/model_explore_dev.md`** (offline channel discovery for the MobileNet model) is a
  separate thread. Its `/model/...` addresses are stale (now `/cv/texturesynthesis/...`).

## Decided against (chat, 2026-12-14)

Each is the alternative given in its section, with its cost there.

- A `ModelProcessor` base class (R1).
- An optional points field on `ICVProcessor` (R1).
- A set of Lua methods per model (R2).
- One C++ class per model (R3).
- Converting `.tflite` models to ONNX offline with `tf2onnx` (R3): a Python step per model, and
  the converted file can behave differently from the published one.
- ONNX Runtime as the first runtime (R4). A later addition behind the runner, not a rejection.
