#pragma once

#include <cmath>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

// What recording decides without GL or a process: the frame schedule, the ffmpeg command line, the
// size rule, the file name. Pure functions (recordingPath reads a folder), unit-tested.

// The output frames due by an update at `now`, where t0 is the recording's first update:
// floor((now - t0) * rate + 0.5) + 1, now >= t0. Frame k's time is t0 + k / rate. The + 0.5 is a
// half-frame guard: a loop running at the output rate takes exactly one frame per update while its
// jitter stays under half a frame, where without it an update a hair early skips one and the next
// repeats one.
inline long recordFramesDue(double now, double t0, int rate)
{
  return static_cast<long>(std::floor((now - t0) * rate + 0.5)) + 1;
}

// ffmpeg's arguments after the program name: raw BGRA frames (rows bottom-up, as readInto gives
// them) on stdin, flipped and tagged bt709, into a fragmented .mov at `path` (so a crash keeps the
// file readable to its last fragment). -n: never overwrite; with neither -n nor -y ffmpeg would ask
// on stdin, which is the frame pipe. "prores" is ProRes 422 HQ, "h264" a VideoToolbox H.264 with a
// keyframe every second, so each 1 s fragment can start on one.
inline std::vector<std::string> recordFfmpegArgs(const std::string &codec, int width, int height,
                                                 int rate, const std::string &path)
{
  std::vector<std::string> a = {"-hide_banner",
                                "-loglevel",
                                "error",
                                "-nostats",
                                "-n",
                                "-f",
                                "rawvideo",
                                "-pix_fmt",
                                "bgra",
                                "-s",
                                std::to_string(width) + "x" + std::to_string(height),
                                "-r",
                                std::to_string(rate),
                                "-i",
                                "pipe:0"};
  auto add = [&a](std::initializer_list<const char *> more)
  {
    for (const char *s : more)
      a.push_back(s);
  };
  if (codec == "h264")
  {
    add({"-vf",
         "vflip,scale=out_color_matrix=bt709:out_range=tv,format=nv12,"
         "setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv",
         "-c:v", "h264_videotoolbox", "-q:v", "65", "-g"});
    a.push_back(std::to_string(rate));
  }
  else
  {
    // No range in setparams: prores_videotoolbox refuses BGRA tagged with one.
    add({"-vf", "vflip,setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709", "-c:v",
         "prores_videotoolbox", "-profile:v", "hq"});
  }
  add({"-movflags", "+empty_moov+default_base_moof", "-frag_duration", "1000000"});
  a.push_back(path);
  return a;
}

// Empty, or why the codec cannot take this size: ProRes needs an even width, H.264 (4:2:0) an
// even width and height.
inline std::string recordSizeError(const std::string &codec, int width, int height)
{
  if (codec == "h264")
  {
    if (width % 2 != 0 || height % 2 != 0)
      return "h264 needs an even width and height; the screen is " + std::to_string(width) + "x" +
             std::to_string(height);
  }
  else if (width % 2 != 0)
    return "prores needs an even width; the screen is " + std::to_string(width) + "x" +
           std::to_string(height);
  return "";
}

// <folder>/<YYYYmmdd-HHMMSS>.mov in local time (the stamp the settings log uses); while that file
// exists, -2, -3, ... before .mov.
inline std::filesystem::path recordingPath(const std::filesystem::path &folder, std::time_t when)
{
  char stamp[32];
  std::tm tm_local{};
  localtime_r(&when, &tm_local);
  std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm_local);
  std::filesystem::path p = folder / (std::string(stamp) + ".mov");
  for (int n = 2; std::filesystem::exists(p); ++n)
    p = folder / (std::string(stamp) + "-" + std::to_string(n) + ".mov");
  return p;
}
