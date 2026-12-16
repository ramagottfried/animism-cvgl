# ML models in the CV pipeline (plan)

Status: agreed 2026-12-14 (scope, R1-R6 and the order, in chat). Step 1 built 2026-12-14
(`src/cv/models/ModelRunner`); load check done (results under Order). Step 2 designed in chat
2026-12-15 (R7, R8, implementation decisions at the end of R8) and built 2026-12-15
(`ProcessorImageModel`, `models/selfie.json`, `models/pphumanseg.json`, `scripts/fetch_models.py`;
notes as built at the end of R8), run on a camera in lua_core 2026-12-15 (both test cues work).
Step 3 designed in chat 2026-12-15 (R9; worker spec `.claude/ml-step3-spec.md`) and built
2026-12-15 (`PointsModel`, `/cv/models`, `models/movenet.json`, the point-set Lua methods; notes as
built at the end of R9), run on a camera in lua_core 2026-12-15 (the skeleton follows the
person; head, torso and arms drawn). Step 4 (hands, and a table of model kinds with a guide to
adding one) designed in chat 2026-12-15 and 16 (R10); worker spec `.claude/ml-step4-spec.md`, its
implementation decisions approved in chat 2026-12-16; built 2026-12-16 (the table of kinds,
`PointsKind`, `models/mediapipe_hand.json`, `analysis:instance_label`, `docs/adding-a-model.md`;
notes as built at the end of R10), run on a camera in lua_core 2026-12-16 (tracking holds the
hand; left/right reversed by the camera's flip, so `proj/ml-dev` now mirrors the view instead:
left/right correct on camera 2026-12-16). Face mesh on hold (chat 2026-12-16); its design
questions are under Open. Each model gets a manual test cue in `proj/ml-dev/`. The items under Open were not
discussed unless they say so.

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

A description file (`pose.json`, format in R7) names the network file and gives:

- input: colour order and mean/std (size, layout and element type are read from the network, R7)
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

### R7. Description files and where models live (chat, 2026-12-15)

- **One JSON file per model; its file stem is the model's name.** `models/selfie.json` is
  selected by `/cv/process "basic selfie"` (an image model; a points or box model will go in
  `/cv/models`, by its decoder kind). Its settings are under `/cv/<name>/...`. Names follow the
  user-operation rule (`[a-z0-9_]+`, not starting with `_`) and may not be a built-in processor
  key (`basic`, `canny`, ...). JSON because `nlohmann/json` is vendored, and `config.json` and the
  ISF operation headers are JSON.
- **`paths.models`** is a list of folders resolved like `paths.shaders`
  (`ConfigLoader::rebasePath`), default `["models/"]`. The first listed folder wins a name, as for
  operations. Descriptions are found once at boot, so a new or changed description needs a
  restart (parameters are collected once at startup). `CVPipeline` takes the folders as a
  constructor argument; with none (the tests' `CVPipeline eng;`) there are no described models.
  `lua_core` therefore makes its `CVPipeline` in `init()`, after the config loads (R8).
- **Every described network loads at boot**, so a wrong description, or a file that will not
  load, shows up at startup and not when a cue selects it mid-show. Cost: each is loaded whether
  used or not (a few MB and a few ms each).
- **The description names its network file**, relative to the description's folder:
  `"model": "selfie_segmenter.tflite"`. Not a same-stem rule, because R5's two-stage kind names
  two networks.
- **A described model has no `/cv/<name>/path` setting.** The description and the network are
  one unit: swapping the network keeps a preparation written for another file. The holder does
  not offer `ModelRunner::pathParameter()`; `texturesynthesis` keeps its own.
- **What the network says is not restated.** Input size, layout (NCHW / NHWC) and element type
  are read from the loaded network: `net.getMainGraph()->inputs()`, then `net.argData(arg)` for
  `shape` and `type` (OpenCV 5.1). For a `.tflite` file that is the importer's NCHW view, which is
  what has to be fed (load check). A network with free H/W (MoveNet) will need a `size` field,
  in step 3. Preparing the input is `cv::dnn::Image2BlobParams` (per-channel scale and mean, RGB
  swap, layout, padding mode).
- **Fields, step 2:**
  ```json
  {
    "model": "selfie_segmenter.tflite",
    "color": "rgb",
    "mean": 0.0,
    "std": 1.0,
    "decoder": { "kind": "image", "channel": 0 },
    "source": "https://storage.googleapis.com/mediapipe-models/...",
    "sha256": "..."
  }
  ```
  - `color`: `"rgb"` or `"bgr"`; camera frames are BGR.
  - `mean`, `std`: a number or three, in **0-1 units**: input = (pixel / 255 - mean) / std. A
    model card's numbers are copied as published (ImageNet 0.485 / 0.229, PaddleSeg 0.5 / 0.5,
    MediaPipe's "[0, 1]" is 0 / 1). Cost: MoveNet's raw 0-255 integer input is `std: 0.00392`.
  - `decoder.kind`: `"image"` (step 2). `decoder.channel`: the output channel that is the mask.
  - `source`, `sha256`: read by the fetch script; the engine accepts them and does not use them.
  - Every field is required, with no defaults, and an unknown key is refused at boot: a wrong
    guess gives a plausible mask, not an error.
- **Added only when a model needs one** (each would have a single value in use now): `fit`
  (both step-2 models were probed stretched, masks in register; R9 added it, required, with an
  optional `size`, when MoveNet needed `pad`), an output name (both have one
  output), a value range (both give 0-1 probabilities; a depth model will need one), class names
  (the multiclass model does not load).
- **Network files are not committed.** Descriptions are. Network files are gitignored and fetched
  by a Python script in `scripts/` that reads `source` and `sha256` from each description, so one
  record per model holds where it came from. Each model's licence is checked before its
  description is committed.

### R8. Step 2: segmentation as an image processor (chat, 2026-12-15)

- One processor class (name open), made once per description of kind `image`.
- Two models: MediaPipe `selfie_segmenter.tflite` (mean 0, std 1, channel 0) and opencv_zoo
  PP-HumanSeg `human_segmentation_pphumanseg_2023mar.onnx` (mean 0.5, std 0.5, channel 1). They
  differ in importer, normalisation and output channel, so together they test the format where
  one model could not. One test cue each in `proj/ml-dev/`.
- The mask, resized to the frame, is an 8-bit soft (0-255) stat layer named after the model:
  beside `basic`, `analysis:layer_stat_mean("selfie", i)` is how much of contour i is person.
- First in `/cv/process`, its contour image is the mask thresholded at `/cv/<name>/threshold`
  (0-255, default 128), its one setting. It then publishes as any first processor does: the
  threshold image as `cv_mask`, and the soft mask as `cv_display` (raised in chat 2026-12-15 as
  enough to see it work; not otherwise discussed).
- Runs on the camera thread (R6).

Implementation decisions (chat 2026-12-15, all as recommended):

- The class is `ProcessorImageModel`; the two descriptions are `models/selfie.json` and
  `models/pphumanseg.json`.
- `lua_core`'s `CVPipeline m_cv` becomes a `std::unique_ptr`, made in `init()` right after the
  config loads, so R7's constructor argument can reach it.
- `model` is a plain file name (no `/`) ending `.onnx` or `.tflite`; the fetch script saves the
  file next to the description.
- Names: the operations' `nameFits` moves to `src/utils/NameRule.hpp` and both use it. `none` is
  reserved (`/cv/process` reads it as passthrough). A name equal to another processor's layer
  (`edge`, `intensity`, the colour letters) is not refused: its layer loses to the earlier
  processor in `/cv/process`, as any duplicate layer name does; documented.
- Boot checks, each failure a red `<file>: <why>; not loaded` line: one input, 1x3xHxW with fixed
  H and W, CV_32F. **NHWC input is refused in step 2**: no step-2 model has one, and how such a
  model's output is laid out is untested. Then **one forward pass on a zero image**: the output is
  1xCxHxW float and `decoder.channel` < C, so a wrong channel shows at boot.
- A network file that is not there (not fetched) is **one yellow line** naming every missing file
  and the fetch script, not a red line per model: the default `paths.models` applies to every
  project. Every boot prints one line naming the models that loaded.
- `ModelRunner`'s `Loaded` callback also gets the `cv::dnn::Net &`, which is where the holder
  reads the input shape and runs the boot forward pass.
- Tests: the description-to-`Image2BlobParams` conversion is checked against
  `blobFromImageWithParams` on a known pixel; an end-to-end test runs the two real models through
  `CVPipeline` when they have been fetched and prints SKIP otherwise.

Measured 2026-12-15, for the spec:

- `blobFromImageWithParams` applies `mean[i]` and `scalefactor[i]` to the blob's channel i, after
  the RGB swap, so a published triplet (in the network's colour order) passes through unreordered.
- Outputs (load-check log): selfie `[1,1,256,256]` float, range 0-1; PP-HumanSeg `[1,2,192,192]`
  float, range 0.0003-0.9997 (already a probability). The load check read inputs with
  `getMainGraph()->inputs()` and `argData()`, the calls R7 names.
- Sources: selfie `.../selfie_segmenter/float16/1/selfie_segmenter.tflite` (versioned, not
  `latest`; its md5 matches Google's), PP-HumanSeg from opencv_zoo on GitHub (its LFS etag is the
  file's sha256). Licences: PP-HumanSeg Apache 2.0 (its opencv_zoo folder); selfie Apache 2.0 per
  MediaPipe's Selfie Segmentation model card, not confirmed to be the card for this 2023 file.

As built, 2026-12-15 (details the spec left open, settled while auditing):

- **A refused description still claims its name.** `findModelDescriptions` checks for an earlier
  folder's description of the same name before parsing, as `UserOperations` does for an operation, so
  a broken description in a project folder is not replaced by the repo's: the name is unavailable,
  and the red line says why.
- The `not fetched` line names the network files (`selfie_segmenter.tflite`), not the descriptions.
  `no model descriptions in <folders>` prints only when `paths.models` names a folder.
- The fetch script refuses a `model` that is not a plain file name, as the parser does, and a download
  shorter than its `Content-Length` is its own error: `read(n)` returns short rather than raising when
  the connection ends early. Measured: inside the Claude Code Bash sandbox, Python's `urllib` through
  its proxy lost the end of a download most times (curl through the same proxy did not), so there the
  script has to be run outside the sandbox; outside it, both files fetched at the first try.
- Measured with both networks fetched (test g): both load and pass the boot checks (1x3xHxW float
  input, the zero-image forward pass), and the 64x48 frame through `CVPipeline` gives a layer named
  after the model beside `basic`'s five, and a 0/255 `mask` when the model runs first. On a camera,
  both `proj/ml-dev/` cues run and give a working mask (2026-12-15).
- `mobilenet_v3_features.onnx` reports its input as `-1x3x-2x-3` (free H and W), so as a description
  it would be refused with `no fixed size`, which is what the rule is for.

### R9. Step 3: points, single-pass pose (chat, 2026-12-15)

Agreed in chat, all as recommended:

- **Model.** MoveNet MultiPose Lightning, the fp32 ONNX file the load check ran (Xenova's
  conversion on Hugging Face, Apache 2.0 like MoveNet; the source URL pins a revision).
  `models/movenet.json`, so the set is `"movenet"`, named for the model as `selfie` and
  `pphumanseg` are.
- **`size` and `fit`.** `"size": [W, H]` is given when the network leaves its input size free
  (MoveNet: multiples of 32, longer side 256 recommended), and refused when the network fixes it.
  `fit` is required on every description: `"stretch"` (the two step-2 models, as probed) or
  `"pad"` (scaled to fit, centred, the rest black; the border is taken off the output again: points
  mapped back, a mask cropped). MoveNet is `pad`: it was trained on padded input that keeps the
  aspect ratio, and a 16:9 frame stretched into a square makes people 56% as wide.
- **Input.** A points kind accepts NHWC input; the image kind still refuses it (its reason was the
  image output's layout, R8). An int32 input is accepted: the blob is made as float, then
  converted. MoveNet: `color` rgb, `mean` 0, `std` 1/255.
- **Decoder `movenet`.** `{ "kind": "movenet", "points": [17 names] }`: MoveNet's fixed layout, N
  rows of points × (y, x, score) then (ymin, xmin, ymax, xmax, score). The boot pass checks a row
  is 3 × points + 5 wide.
- **`/cv/models`.** Like `/cv/process`: names separated by spaces, `"none"` at app start, the same
  list again is no change. It takes only points-kind names; a points name in `/cv/process`, or an
  image name in `/cv/models`, is refused naming the right setting. Per model:
  `/cv/<name>/min_score` (instances under it are not reported; default 0.2) and
  `/cv/<name>/track_radius` (default 0.2, the contours' units).
- **Thread.** One per points model, made at boot, idle until selected. The camera thread leaves
  the analysis camera's frame for it, newest wins; it runs the network, decodes, matches, and keeps
  its newest result. `runTracking` attaches every points model's newest result to the frame it is
  tracking, after the contours. A result can be older or newer than the frame's contours.
- **Identity.** Matching runs on the model thread, each result against the one before;
  `ContourSet::track`'s nearest-within-radius loop moves into a function both call. An instance's
  position is the score-weighted mean of its points, so a hidden joint's guessed position counts
  little. Ids are per set, count up from 0, and are never reused. Contours keep their reusable ids.
- **Events by id, against the last frame the cue ran.** `CueRunner` keeps the ids of each set it
  last delivered (like `m_openContourIds`, surviving cue changes and reloads) and makes the lists at
  delivery: started and continued (instance indices), ended (ids). Not in tracking, because
  `frameDataToLua` drops a frame a deselected processor made, after tracking ran on it. Contours
  lose nothing by that (a processor change also restarts contour tracking, and
  `closeOpenContours` closes every open id), but a person has nothing to do with the processor, so
  an event riding on a dropped frame would never reach the cue, and a missed end is a voice that
  never stops. A result joined to two frames would also repeat its starts. Comparing ids handles
  both, and a deselected model (its set is empty, so every id ends), with no special case. It
  needs ids that are never reused.
- **Lua.** R2's methods, plus `instances_started(set)` and `instances_continued(set)` (1-based
  indices) and `instances_ended(set)` (ids, since those instances are gone). An unknown set name,
  or an unknown point name in `point_index`, is a Lua error listing the known ones; a model not
  selected, or with no result yet, has 0 instances. `box(set, i)` is centre x, centre y, w, h (0-1,
  y up), as contours' `center_x` / `size_x`. No `point_z` in step 3: MoveNet is 2D (Open, z).
- Smaller: `/cv/track/reset` stays contours-only. The inspector shows each set's instance count.
  The test cue `proj/ml-dev/movenet-test.lua` draws the first person's skeleton with `lua_shape`.

Settled while writing the spec, not discussed in chat before the build; approved in chat 2026-12-15:

- `num_points(set)`, for a loop over every point (R2 has only `point_index`).
- A frame with no point sets at all (no CV: `lua_cli`, no camera, a tick between a processor change
  and the new processor's first frame, or no points model loaded) reads every set as empty instead
  of raising the unknown-name error, so a pose cue still runs there.
- The frame is fitted into the network's input on the camera thread (one small resize per selected
  model per frame), so the model thread never reads the camera's UMat, which the GL thread reads
  after the swap.
- Both kinds shrink with `INTER_AREA` (step 2 used `blobFromImageWithParams`' bilinear resize): a
  1920-wide frame into 256 is a 7.5× reduction.
- A free batch dimension is accepted and fed 1.
- Points are not clamped: one in the padding lies a little outside 0-1.
- `instance_id` out of range is -1 (0 is a real id); the other getters give 0 out of range, as for
  contours.
- A set's result carries no frame time (Open, Latency).
- MoveNet tells left from right by the body, so with the camera flipped (`applyFlip`) `left_wrist`
  is probably the performer's right wrist.
- Source pinned to revision `8506174d`; the file's sha256 is Hugging Face's LFS hash and matched a
  download (2026-12-15).

As built, 2026-12-15 (details the spec left open, settled while auditing):

- `fitContent` compares in integers rather than computing `int(w * s)`, so an exact fit stays exact
  (1920x1080 into 256x256 is 256x144).
- `test_osc_namespace_cv`'s reset check skips `/cv/models`: its pipeline loads no points model, so
  `none` is the only choice and the setting cannot be moved to test a reset.
- `ContourSet::track` through `matchNearest` claims a current contour once per frame even when the
  previous contour matching it had no id (more than 2048 contours); before, a later previous
  contour could claim it again. Otherwise unchanged (both tracking tests pass untouched).
- Measured with the network fetched (test h): MoveNet loads and passes the boot checks, gives 6
  instances (ids 0-5, 17 points, all finite) at `min_score` 0 on a 64x48 frame, and `/cv/models
  "none"` empties the set.
- The test cue's skeleton is one path, out and back along each limb; `line_extrude.vs` averaged
  the two directions at each corner, which is zero at a reversal (undefined in GLSL). It now takes
  the incoming direction there.

### R10. Step 4: two-stage hands, and a table of kinds (chat, 2026-12-15 and 16)

Hands, agreed in chat 2026-12-15, all as recommended:

- **Scope.** Hands now. Face mesh after, with a short design round of its own on the same
  two-stage code (another detector, its anchors, its rotation points).
- **Model.** opencv_zoo's `palm_detection_mediapipe_2023feb.onnx` (detector) and
  `handpose_estimation_mediapipe_2023feb.onnx` (landmarks), both Apache 2.0 (their folders'
  LICENSE). `models/mediapipe_hand.json`, so the set is `"mediapipe_hand"`.
- **Frame.** The crop is known only on the model thread, so this kind's `offer()` hands the thread
  a full-resolution copy of the frame (~6 MB at 1080p, to be measured). MoveNet keeps fitting on the
  camera thread.
- **Tracking, MediaPipe's rule** (`hand_landmark_tracking_cpu.pbtxt`; opencv_zoo's demo runs the
  detector on every frame and does not track). Each tracked hand is cropped from its previous
  landmarks. The detector runs only when fewer than `max_instances` hands are tracked. A detection
  overlapping a tracked hand is dropped; of two tracked hands that come to overlap, the newer is
  dropped.
- **Identity from tracking.** A hand cropped from the last result's hand keeps its id; a detected
  one gets the next. Ids are never reused (R9), so `CueRunner`'s events are unchanged. No
  `track_radius` for this kind.
- **Crop geometry, MediaPipe's constants.** From a palm: rotated so wrist (palm point 0) to
  middle-finger base (palm point 2) is upright, scaled 2.6, shifted up 0.5, square on the long side.
  From landmarks: scaled 2.0, shifted up 0.1, square on the long side. One `warpAffine` from the frame
  into the 224×224 input. Points map back to 0-1 of the frame, y up, not clamped.
- **Anchors** are generated in C++ from MediaPipe's SSD anchor options; the boot pass checks the
  outputs are 2016 × 18 and 2016 × 1.
- **Settings.** `/cv/<name>/max_instances` (2); `/cv/<name>/min_score` (hand presence, 0.5: below
  it a hand is not reported and stops being tracked, as MoveNet's `min_score` means); and
  `/cv/<name>/detect_score` (the palm detector, 0.5). MediaPipe's defaults; opencv_zoo's demo uses
  0.9 and 0.6.
- **Lua.** Points as in step 3. `point_score` is the hand's presence for every point (the model
  gives none per point). `box` is the points' extent. `analysis:instance_label(set, i)` works for
  any set: `"left"` / `"right"` for a hand, nil for a set with no labels. Handedness is reported as
  the hand appears in the analysed frame, as MoveNet reports `left_wrist`. MediaPipe's label
  already does that, so it is not inverted (chat 2026-12-16, replacing an inversion reasoned from
  MediaPipe's mirrored-image note: `pointing_up.jpg` shows the palm side of a hand that appears as a
  right hand, the landmark network scores it 0.9998 `Right`, and MediaPipe's test expects `Right`).
  The test cue checks it on camera. z and world points stay Open.
- **Test cue** `proj/ml-dev/mediapipe-hand-test.lua`: each hand's skeleton with `lua_shape`,
  coloured by label.

The table of kinds and the guide, agreed in chat 2026-12-16, so that a colleague can add a model
kind of his own without editing shared files:

- **One table of kinds.** A row is a kind name, the setting it feeds (`/cv/process` or
  `/cv/models`) and its factory. `loadModels` dispatches through it; an unknown kind is refused,
  listing the table. A table and not self-registration: `libcvgl` is a static library, and the
  linker drops a self-registering object file nothing refers to.
- **Each kind parses its own description.** The central parser checks the name and
  `decoder.kind`; helpers parse a network block (`model`, `color`, `mean`, `std`, `fit`, `size`).
  The `Kind` enum and the per-kind fields of `ModelDescription` go.
- **`PointsModel` keeps the selection, newest-wins, the thread and the newest result.** A points
  kind plugs in `prepare` (camera thread), `run` (model thread), `reset` and its parameters, and
  gives ids that are never reused within its set. `InstanceIds` stays for a kind that matches by
  position.
- **The fetch script fetches every block with a `model` key**, at the top level or one level
  down, so a kind with block names of its own needs no change there. The hand description has a
  `detector` and a `landmarks` block; `fit` is in the detector's only.
- **MoveNet and the image kind move onto the table.**
- **A guide, `docs/adding-a-model.md`**, written with step 4: the three levels (a description for
  a kind that exists; a new kind in C++; a new result shape, an engine change), the interface, the
  id rule, and MoveNet and the hand as worked examples.

Raised in chat 2026-12-16 in answer to a question, not discussed further: **names are data,
values are code.** Point names (`decoder.points`) and label names (`decoder.labels`, the hand's
`["left", "right"]`) come from the description, and Lua reads them through the set, so a new
model of an existing kind needs no FFI change. `instance_label` is step 4's one FFI addition. A new
kind of value (z, visibility) is still one (Open, values by name).

Settled while writing the spec (`.claude/ml-step4-spec.md`), approved in chat 2026-12-16:

- A table row has two factory slots, `image` (`/cv/process`, an `ICVProcessor`) and `points`
  (`/cv/models`, a `PointsKind`), exactly one set; which one is set is the setting the kind feeds,
  so there is no separate field for it.
- The folder scan refuses a bad name, bad JSON or an unknown `decoder.kind`; a kind's own key
  refusals come from its factory at load. Same red line, same point in boot.
- `ModelRunner::forwardAll` gives every output of a network. The palm detector's two outputs are
  told apart by width, the landmark network's by their order (measured as MediaPipe's).
- The landmark crop is filled black past the frame edge, as the detector's padding is. Not checked
  against MediaPipe.
- Detections only fill free slots up to `max_instances` (1-8); MediaPipe can briefly exceed
  `num_hands`.
- A detected hand gets an id only when it is reported.
- The camera thread hands the model thread a `PreparedFrame` (an image and where the frame lies in
  it); a kind needing more changes that struct.
- MediaPipe's test images and expected landmarks are not ours to publish: kept in
  `servers/tests/fixtures/mediapipe/` (gitignored), and the end-to-end test skips without them.
- The test cue draws every hand as one path in one colour (the first hand's label), because
  `lua_shape` is one path.

Read for the spec, 2026-12-16 (MediaPipe sources on GitHub, master):

- Palm detection (`palm_detection_cpu.pbtxt`): 192×192 letterboxed with zero borders, 0-1. Anchors:
  4 layers, strides 8, 16, 16, 16, offset 0.5, fixed size, so 24×24×2 + 12×12×6 = 2016, in order
  layer, y, x, anchor. Decode (`tensors_to_detections_calculator.cc`, `reverse_output_order`):
  x, y, w, h and the 7 points divided by 192, plus the anchor centre; score clipped to ±100, then
  sigmoid; threshold 0.5. NMS: weighted, IoU 0.3 (opencv_zoo uses plain `NMSBoxes`).
- Hand landmarks (`hand_landmark_cpu.pbtxt`): 224×224, 0-1. Outputs in order: landmarks, presence,
  handedness, world landmarks; presence threshold 0.5; handedness binary, label 0 `Left`, 1 `Right`;
  landmarks in input pixels. Whether presence is already a probability is not in the graph
  (opencv_zoo compares the raw value with 0.8): measure.
- Crop from landmarks (`hand_landmarks_to_rect_calculator.cc`): built from 12 of the 21 points
  (0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18), which the calculator selects itself; extents measured
  in the rotated frame. Confirmed in the source (2026-12-16): the constants are "indices within the
  partial landmarks", so though named PIP they are full-hand points 5, 9, 13 (the bases), and the
  rotation runs from the wrist to ((5 + 13) / 2 + 9) / 2, not the plain mean of the three. Then
  `RectTransformationCalculator`: the shift along the rotated axis by the unsquared height, then
  square on the long side, then the scale. Its min/max start from `numeric_limits<float>::min()`,
  which is positive; a port starts from `lowest()`.
- Tracking (`hand_landmark_tracking_cpu.pbtxt`, `association_calculator.h`): rects from palm
  detections go in first and rects from the last landmarks after; on IoU > 0.5 (axis-aligned,
  rotation ignored) the later one replaces the earlier, so a tracked hand wins over a detection.
- Known answers: MediaPipe's tests run `thumb_up.jpg` and `pointing_up.jpg`
  (`storage.googleapis.com/mediapipe-assets/`, both fetch) and expect label `Right`, score 1, and
  the landmarks in `thumb_up_landmarks.pbtxt` / `pointing_up_landmarks.pbtxt` within 0.03. An
  end-to-end test can check the pipeline against them, when fetched.
- Measured 2026-12-16 (OpenCV 5.1 from Python, rough square crops of the two test images, not the
  pipeline's crop): the ONNX outputs keep MediaPipe's order. `Identity` is the landmarks (first
  value ~100, input pixels), `Identity_1` the presence (0.74 and 0.999 on the hand crops, 0.001 on a
  corner with no hand, 0.014 on black: already a probability), `Identity_2` the handedness
  (`pointing_up` 0.9998, `Right` as MediaPipe expects; the same crop mirrored 0.004), `Identity_3`
  the world landmarks (~0.02, metres).

As built, 2026-12-16 (details the spec left open, settled while auditing):

- `forwardAll` in C++ gives the same order as Python: the landmark network `Identity`,
  `Identity_1`, `Identity_2`, `Identity_3` (landmarks, presence, handedness, world), the palm
  detector `Identity`, `Identity_1`.
- Load refusals the spec did not name: a landmark input that is not square (the crop is S x S), and
  presence or handedness outputs that are not float. `MediapipeHandKind::problem()` returns by value
  (it joins the two networks' problems).
- An OpenCV exception partway through the landmark loop puts the id counter back, as a failed
  forward pass does, so an id is spent only on a reported hand in that case too.
- Test j measures error per coordinate, as MediaPipe's own test does (`kLandmarksAbsMargin` 0.03,
  x and y compared separately, `hand_landmarker_test.cc`). Measured: `pointing_up` presence 0.9956,
  worst 0.0104 on the first result (found by the detector), 0.0185 over 0.5 s of tracked frames;
  `thumb_up` 0.9948, 0.0279, 0.0302. Both `right`, both kept id 0. The first result is checked at
  0.03; the tracked frames at 0.05, decided in chat 2026-12-16: MediaPipe's test runs a detection
  per image and never checks a crop made from the last landmarks, so its margin has no counterpart
  there. Not measured: whether the black border of a crop past the frame edge (MediaPipe's border
  not known) accounts for the difference.
- Copying a 1920x1080 8UC3 `UMat` into a `cv::Mat` (`prepare`): 0.44 ms, mean of 50 (estimated
  ~1 ms above).
- No other lists of description keys or kinds in `docs/` outside this file.
- On camera (2026-12-16) left and right came out reversed: `proj/ml-dev/config.json` flipped the
  camera (`"x"`, applied before analysis), so the network saw a mirror image. Not a fault in the
  label. Decided in chat: mirror the display, not the camera. `proj/ml-dev` now has camera `flip`
  `"none"` and a view with `flip: "x"`; the rule (analysis describes the frame as CV gets it) is in
  `docs/adding-a-model.md`. Rejected: kinds swapping labels and points by the camera's flip (an
  engine change to `PointsKind` for a setup choice), and a note in the docs alone.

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

- **Face mesh, on hold** (chat 2026-12-16). The same two-stage shape as hands, on MediaPipe's
  `.tflite` files (load check above). Questions for its design round, raised in chat, none decided:
  naming 478 unnamed points (a few named, named groups, or by index); whether blendshapes (52 named
  scores per face, not points) come with it, which is the values-by-name item below; whether z
  comes with it (the z item below); and the detector's anchors, crop scale and rotation points,
  to be read from MediaPipe's graph files. Of the hand geometry, `rotate`, `normalizeRadians`,
  `weightedNms`, `uprightRotation`, `cropToFrame`, `squareIou` and `chooseHands` carry over;
  `palmAnchors`, `decodePalms`, `rectFromPalm` and `rectFromLandmarks` are hand-specific. The
  `.tflite` importer's NCHW input has not been through the crop path.
- **`models/mobilenet_v3_features.onnx` (11 MB) stays committed** (chat 2026-12-15: either is
  fine, so it stays as it is). It has no source URL to fetch from (`scripts/export_mobilenet.py`
  makes it from torchvision), and its processor is C++ with no description file, which is where
  the fetch script reads. The gitignore patterns for network files do not untrack it.
- **The texture experiment.** `texturesynthesis` is an experiment toward segmentation by
  texture, not yet doing what it is for (chat 2026-12-15); to be continued later. Its input
  preparation feeds MobileNetV3 a BGR frame scaled 1/255 (`swapRB=false`, no mean/std), while the
  exported features graph has no normalisation in it and torchvision's weights expect RGB with
  ImageNet mean/std. Revisit when it resumes.
- **Textures from a processor that is not first** (a matte while `basic` finds the contours).
  Only the first running processor publishes textures (`CVPipeline::preprocess`). Useful for
  visualisation and mattes; deferred in chat 2026-12-15, not needed for step 2.
- **Latency.** A model result can be a frame or more older than the analysis frame it is joined
  to. Whether a cue needs that age (`analysis:points_time(set)`, say) depends on whether any cue
  would use it. Not added until one would.
- **z.** MediaPipe gives z relative to the hips (pose) or the wrist (hand), and separately world
  coordinates in metres. Which one `point_z` returns, or whether both are exposed, is open.
- **Values by name** (raised 2026-12-16). The point-set getters name each value (`point_score`,
  `instance_score`, `box`), so a new kind of value (z, visibility, MediaPipe pose's presence) is an
  FFI change. A kind could declare the names of its values, and Lua read them by name. Cheaper to
  settle before a colleague writes a kind against `PointSet` than after.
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

Chat, 2026-12-15 (R7):

- Description files as Lua tables: the CV pipeline is C++ with no Lua state of its own, and would
  need one to read a data file. YAML or TOML: a new dependency for a few fields.
- Input size, layout and element type in the description: the network says them, and a second
  copy can disagree with the file.
- `mean` / `std` in 0-255 units (what `blobFromImage` takes): every model card's numbers would be
  multiplied by 255 by hand.
- A `/cv/<name>/path` setting on a described model: a network swapped in without its description
  keeps a preparation written for another file.
- A network file sharing its description's stem: R5's two-stage kind names two networks.
- Loading a described network on first selection: a failure would show mid-show, not at boot.
- Committing network files: the landmark and depth models add tens of MB, kept forever in
  history. Git LFS: every clone needs git-lfs installed, and GitHub's LFS bandwidth quota applies
  to a public repo's clones.

Chat, 2026-12-15 (R8 implementation):

- `CVPipeline::loadModels(folders)` on the existing `lua_core` member instead of a constructor
  argument: the processor list could then change after construction, which every reader of it
  without a lock assumes it does not.
- Accepting NHWC input now: untested, and a guessed output layout gives a plausible wrong mask.
- Checking the output shape on the first frame instead of a boot forward pass: a wrong
  `decoder.channel` would show mid-show.
- A red line per model whose network is not fetched: every SC-only boot would show them.
- A tiny generated ONNX fixture committed for an always-on end-to-end test: needs the Python
  `onnx` package once (a new dev dependency); the conversion is pinned by the unit test instead.

Chat, 2026-12-15 (R9):

- Naming the description `pose.json`: the name says nothing once a second pose model (MediaPipe's,
  33 points) is added, and a project can still copy the file under a name of its own.
- Padding implied by the points kind, with no `fit` field: a hidden rule, and a wrong one gives
  plausible points. The input size derived from the frame's aspect (256 on the long side, the other
  rounded to 32): MoveNet's rounding rule in the engine, and a size that changes with the camera.
- A generic `points` decoder kind with layout fields (value order, where the box is): each field
  would have one value in use (R7). It can come with the second regression model.
- Sharing `/cv/track_radius` with the contours: ties together two settings a cue may want apart.
- Points models as tasks on the analysis `ThreadPool`: they compete with contour analysis, and
  frames queue instead of being skipped.
- Events from the matcher, the contours' way, with instance tracking restarted on every processor
  change so `closeOpenContours`-style closing covers dropped frames: every person ends and
  restarts whenever a cue changes processor.
- Event names parallel to the contours' (`instance_noteOn_idx(set)`, ...): an ended list given as
  previous-frame indices needs a `prev_id` table to mean anything.
- `box` as the lower-left corner.

Chat, 2026-12-15 and 16 (R10):

- Designing face mesh together with hands: twice the round before anything is seen on a camera.
- Cropping on the camera thread from the last result's crop: a newly detected hand is cropped a
  frame late, and crop rects cross threads.
- The detector on every frame (opencv_zoo's demo): a crop from the palm detector each frame, looser
  than one from the landmarks.
- Ids by position (`InstanceIds`) for hands: two crossing hands can swap ids though each crop
  followed its own hand.
- opencv_zoo's crop constants (×4, then ×3 shifted 0.4): they have no version from landmarks.
- The palm detector as a description of a box kind of its own, named by the hand's: a box kind
  now, and a `palm` set nobody asked for. Flat prefixed keys (`detector_model`).
- opencv_zoo's 2016-entry anchor array copied into the source.
- One threshold for the detector and the presence: the two scores mean different things.
- A handedness method for hands only (R2); no handedness in step 4.
- A second class repeating `PointsModel`'s thread.
- Keeping the `Kind` enum and the central parser, with the five places a kind touches documented:
  every new kind edits shared files, and the parser grows every kind's fields.
- Decoders in Lua (C++ runs the network, Lua gets the raw outputs): the model thread has no Lua
  state, the palm decode (2016 anchors and NMS) would run every frame on the cue thread, and Lua has
  no frame to crop. A raw-outputs kind for experiments can still come later, beside the table.
- The table for points kinds only, the image kind later: two mechanisms in the guide until then.
- Inverting MediaPipe's handedness (chat 2026-12-16, after measuring): its label already describes
  the hand as it appears in the frame (R10, Lua).
