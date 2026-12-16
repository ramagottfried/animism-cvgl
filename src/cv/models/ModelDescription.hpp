#pragma once

#include <nlohmann/json.hpp>
#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct ModelKind; // ModelKinds.hpp

// One models/<name>.json that passed the folder scan: a JSON object whose decoder.kind is in the
// table. What else it holds is its kind's to parse.
struct ModelFile
{
  std::string name;    // the file stem: the /cv/process or /cv/models name, /cv/<name>/
  std::string file;    // its path, for messages; network files resolve against its folder
  nlohmann::json json; // the whole file
  const ModelKind *kind = nullptr; // its row
};

// One network block (docs/ml-models-plan.md R7): the top level of an image or movenet
// description, "detector" and "landmarks" in a mediapipe_hand one. source and sha256 are required
// but only the fetch script reads them, so they are not kept.
struct NetworkBlock
{
  std::string model;            // absolute path: the description's folder / "model"
  bool rgb = true;              // "color": "rgb" (true) or "bgr"
  cv::Vec3d mean, std;          // 0-1 units, in the network's channel order (as published)
  bool pad = false;             // "fit": "pad" (true) or "stretch"; false in a block without fit
  std::optional<cv::Size> size; // "size": [W, H]; only for a network whose input size is free
};

// Every helper returns false with `error` one line naming the key.

// Reads the network block `obj`. Required: model, color, mean, std, source, sha256, and fit when
// `withFit`. Optional: size. `others` are further keys obj may hold (the caller reads them); any
// other key is refused, fit included when !withFit. `where` prefixes every key name in messages
// ("" or "detector.").
bool parseNetworkBlock(const nlohmann::json &obj, const std::string &where, bool withFit,
                       const std::vector<std::string> &others, const ModelFile &f,
                       NetworkBlock &out, std::string &error);

// Every `required` key present, none other than those and "kind".
bool checkDecoderKeys(const nlohmann::json &decoder, const std::vector<std::string> &required,
                      std::string &error);

// A non-empty list of distinct names ([a-z0-9_]+), for `key` (e.g. "decoder.points").
bool parseNames(const nlohmann::json &v, const std::string &key, std::vector<std::string> &out,
                std::string &error);

// j is an object with a decoder object whose kind is a string in the table of kinds: its row, else
// nullptr and `error`.
const ModelKind *checkDecoderKind(const nlohmann::json &j, std::string &error);

// The input preparation for a network of input size netSize: input = (pixel / 255 - mean) / std,
// in the network's channel order.
cv::dnn::Image2BlobParams imageBlobParams(const NetworkBlock &b, cv::Size netSize);

// Every *.json directly in each folder (sorted by file name; folders in order; a missing folder
// contributes nothing) that is JSON, has a name that fits and a decoder.kind in the table. A
// refusal prints one red line and skips the file; a kind's own refusals come from its factory.
// `taken` are the names it may not have (the built-in processors').
std::vector<ModelFile> findModelFiles(const std::vector<std::string> &folders,
                                      const std::set<std::string> &taken);
