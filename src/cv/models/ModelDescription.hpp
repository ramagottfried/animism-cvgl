#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>
#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

// One models/<name>.json, validated (docs/ml-models-plan.md R7). source and sha256 are required
// but only the fetch script reads them, so they are not kept.
struct ModelDescription
{
  enum class Kind
  {
    Image,
    Movenet
  };
  std::string name;        // the file stem: /cv/process key, /cv/<name>/ prefix, layer name
  std::string file;        // the description's path, for messages
  std::string model;       // absolute path of the network file: the description's folder / "model"
  Kind kind = Kind::Image; // decoder.kind
  bool rgb = true;         // "color": "rgb" (true) or "bgr"
  cv::Vec3d mean, std;     // 0-1 units, in the network's channel order (as published)
  bool pad = false;        // "fit": "pad" (true) or "stretch"
  std::optional<cv::Size> size;    // "size": [W, H]; only for a network whose input size is free
  int channel = 0;                 // decoder.channel (image)
  std::vector<std::string> points; // decoder.points (movenet)
};

// Every key is required, there are no defaults, and an unknown key is refused. On a refusal:
// nullopt, and `error` is one line naming the key.
std::optional<ModelDescription> parseModelDescription(const nlohmann::json &j,
                                                      const std::filesystem::path &file,
                                                      std::string &error);

// The input preparation for a network of input size netSize: input = (pixel / 255 - mean) / std,
// in the network's channel order.
cv::dnn::Image2BlobParams imageBlobParams(const ModelDescription &d, cv::Size netSize);

// Every *.json directly in each folder (sorted by file name; folders in order; a missing folder
// contributes nothing), validated. A refusal prints one red line and skips the file. `taken` are
// the names it may not have (the built-in processors').
std::vector<ModelDescription> findModelDescriptions(const std::vector<std::string> &folders,
                                                    const std::set<std::string> &taken);
