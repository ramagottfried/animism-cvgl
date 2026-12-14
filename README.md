# animism-cvgl

A real-time engine for computer-vision-driven visual and audio performance, in C++20. A camera
(webcam, DeckLink capture card or video file) feeds an OpenCV analysis pipeline; the analysis
drives an OpenGL scene and a LuaJIT scripting layer, in which a piece is written as a series of
cues. Cues send OSC to SuperCollider, or to any OSC target, for sound, and take OSC, MIDI,
keyboard and mouse input live.

## Status

Developed and run on macOS. Earlier versions ran on Linux and the Linux code paths are still
there, but they are not currently built or tested. Windows is not supported.

## Build

Needs CMake and, through pkg-config or CMake packages (on macOS, Homebrew): glfw3, OpenCV (with
the `dnn` module), Eigen3 and LuaJIT. RtMidi and ImGui are fetched by CMake; efsw and glad are
in `extern/`.

```bash
cmake -B build
cmake --build build -j
./launch_animism.sh <project>   # a folder under proj/, or a path to one
```

DeckLink capture cards need the Blackmagic DeckLink SDK, which is not included: CMake looks for it
at `../Blackmagic DeckLink SDK 12.4` (set `-DDECKLINK_SDK_ROOT=<folder>` for another place) and
builds without DeckLink when it is not there.

Screen recording needs `ffmpeg` on `PATH`. The SuperCollider synth library the `sc-*` projects
use lives in a separate repository, not yet published.

## Documentation

- `ARCHITECTURE.md`: components, threading, data flow and the cue system
- `CHANGELOG.md`: changes to the Lua API and to how the app runs
- `docs/`: design plans

## Author

Designed and developed by Rama Gottfried since 2018. The history in this repository begins in
2021; the code it starts from is older.

`CLAUDE.md` holds project notes for Claude Code, a coding assistant used as a tool in recent
development.

## License

MIT, see `LICENSE`.
