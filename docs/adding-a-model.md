# Adding a model

How a network gets into the CV pipeline, for someone who knows C++ but not this code. There are
three levels, from a file edit to an engine change.

## 1. The three levels

**A description for a kind that exists.** A model is a file `models/<name>.json`; the file's stem is
its name (`[a-z0-9_]+`, not starting with `_`): the word you pass to `/cv/process` or `/cv/models`
and the prefix `/cv/<name>/` of its settings. The folders scanned are `paths.models` in the
project's config (default `["models/"]`). Which setting a model goes to follows from its kind:

| `decoder.kind` | Feeds | What it makes | Keys beside `decoder.kind` |
|---|---|---|---|
| `image` | `/cv/process` | a mask, as a stat layer named `<name>` | `decoder.channel` |
| `movenet` | `/cv/models` | people, each a set of named points | `decoder.points` |
| `mediapipe_hand` | `/cv/models` | hands: 21 points and a left/right label each | `decoder.points`, `decoder.labels` |

A **network block** is the part of a description that names one network. It is the top level of an
`image` or `movenet` description, and `detector` and `landmarks` inside a `mediapipe_hand` one.
Every key is required except `size`, and an unknown key is refused:

- `model`: a plain file name ending `.onnx` or `.tflite`, in the description's folder;
- `color`: `"rgb"` or `"bgr"`, the channel order the network was trained on;
- `mean`, `std`: a number or three, 0-1 units in that order; input = (pixel / 255 - mean) / std;
- `fit`: `"stretch"` or `"pad"` (scaled to fit and centred, the rest black). Not in a block whose
  input is made by the kind itself (the hand's `landmarks`: a crop);
- `size`: `[W, H]`, only for a network whose input size is free (refused when the network fixes it);
- `source`, `sha256`: where the file comes from, and its hash.

`source` and `sha256` are read only by `scripts/fetch_models.py`, which downloads every network
block of every description into place, checks the hash and prints one line per block (`ok`,
`fetched` or `error`). Network files are not committed; descriptions are.

**A new kind in C++.** When no existing kind decodes your network's output, write one. Its files go
in `src/cv/models/` (a points kind) or `src/cv/processors/` (an image kind), and it has:

1. A description struct and a parse function, `std::optional<YourDescription> parseYour...(const
   ModelFile &, std::string &error)`. `ModelFile` is the file as the scan found it: its name, path
   and whole JSON. Use the shared helpers in `ModelDescription.hpp`: `parseNetworkBlock` (one block,
   with the messages above), `checkDecoderKeys` (the keys `decoder` may hold) and `parseNames` (a
   list of names). A refusal is one line naming the key.
2. The kind itself: a `PointsKind` (a points model, below) or an `ICVProcessor` (an image model).
   It loads its networks through `ModelRunner` and reads each network's input with
   `readModelInput`, and checks the outputs it will decode in its load callback, with a zero blob
   forward pass, so a wrong network fails at boot with a line saying why.
3. A factory with the type of its row: parse, `networksPresent` (a missing file goes to
   `ModelProblem::not_fetched`, not an error), construct, and the constructed object's problem into
   `ModelProblem::refused`. `makeMovenet` in `Movenet.cpp` is the shape to copy.
4. One row in `src/cv/models/ModelKinds.cpp`. It is a table and not self-registration because
   `libcvgl` is a static library, and the linker drops an object file nothing refers to.

Re-run `cmake -B build` after adding a `.cpp`, and add a `models/<name>.json`.

**A new result shape.** A kind makes what `PointSet` (`src/cv/AnalysisData.hpp`) holds. A result
that is not a set of instances with named points (a depth map, a curve) is a change to the analysis
data, the Lua bridge (`src/lua/ffi/CVAnalysis_FFI.cpp`) and `CueRunner`: an engine change. Discuss
it first.

## 2. `PointsKind`

A `PointsModel` runs a `PointsKind` on a thread of its own. The `PointsModel` owns the thread, the
selection, newest-wins (a frame that arrives while one is running replaces the one waiting) and the
newest result; the kind owns its networks and its history. Who calls what:

- `prepare(frame)`, on the camera thread, once per frame while the model is selected. The frame is
  8UC3 and not empty. Make the image the model thread will use, and say where the frame lies in it
  (`PreparedFrame::content`, in pixels of the image). Do not keep the `UMat`: the GL thread reads it
  after the buffers swap. Keep this cheap; it delays the camera.
- `run(frame, why)`, on the model thread: one result, or `nullopt` to skip the frame. Set `why` to
  have the reason printed (at most once a second); leave it empty when the network runner has
  already warned. A `cv::Exception` also counts as a skip. Fill `id`, `score`, `box`, `x`, `y`,
  `point_score`, and `label` when `labelNames()` is not empty; the `PointsModel` sets the names.
- `reset()`, on the model thread, before the first run of a new selection: the next run starts with
  no history.
- `parameters()`, at boot: the settings under `/cv/<name>/`. Their values are set by OSC on any
  thread, so hold them in atomics.

`pointNames()` and `labelNames()` are fixed after construction.

Report what is in the frame as `prepare` gets it, and undo nothing. A camera's `flip` is applied as
frames arrive, before analysis, so with `"x"` or `"y"` the frame is a mirror image, in which a right
hand is shaped like a left one: a label or a named point (`right`, `left_wrist`) then names the
performer's other side, and that is correct. To show performers a mirror, flip the view
(`screen.views[].flip`), not the camera: the analysis stays unmirrored.

## 3. Ids

An instance's id stays the same while it is tracked, and **is never reused within the set,
`reset()` included**: a counter that only goes up. A kind that has no tracking of its own can use
`InstanceIds` (`PointsModel.hpp`): it matches each result's instances to the last result's by
position and gives the unmatched a new id. A kind that tracks, as `mediapipe_hand` does by cropping
each hand from its last landmarks, gives its own, and spends an id only on an instance it reports.

## 4. Worked examples

- **MoveNet** (`src/cv/models/Movenet.{hpp,cpp}`): one network, one image in, instances out. `prepare`
  fits the frame into the network's input; `run` is the blob, the forward pass and a decode of the
  one output; ids by position through `InstanceIds`.
- **`mediapipe_hand`** (`src/cv/models/MediapipeHand.{hpp,cpp}`): two networks. A palm detector finds
  hands, each is cropped (rotated, scaled) into a landmark network, and the next frame crops each hand
  from its last landmarks, so the detector runs only while fewer than `max_instances` hands are
  tracked. The crop depends on the last result, so `prepare` only copies the frame and the crop is
  made on the model thread. The geometry is free functions in the header, each tested.

## 5. Testing a kind

In `servers/tests/test_main.cpp`: test the pure functions (a decode, a geometry) with small inputs
whose answer you can work out by hand, through the kind's header. Then test the description's
refusals through its parse function, and the table (`test_model_kinds`). The end-to-end test runs
the kind in a `PointsModel` on a real image and compares with known answers; it must report `SKIP
(not fetched)` and pass when the network or the test image is not there, since neither is
committed (see `test_mediapipe_hand`).
