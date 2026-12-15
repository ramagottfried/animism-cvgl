#include "cv/models/ModelDescription.hpp"
#include "utils/NameRule.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>

namespace fs = std::filesystem;
using nlohmann::json;

namespace
{
const char *const kKeys[] = {"model", "color", "mean", "std", "fit", "decoder", "source", "sha256"};
const char *const kOptionalKeys[] = {"size"};

bool isNumber(const json &v)
{
  return v.is_number();
}

// A number fills all three; else exactly three numbers.
bool readTriplet(const json &v, cv::Vec3d &out)
{
  if (isNumber(v))
  {
    out = cv::Vec3d(v.get<double>(), v.get<double>(), v.get<double>());
    return true;
  }
  if (!v.is_array() || v.size() != 3)
    return false;
  for (size_t i = 0; i < 3; ++i)
  {
    if (!isNumber(v[i]))
      return false;
    out[(int)i] = v[i].get<double>();
  }
  return true;
}

bool hasSuffix(const std::string &s, const std::string &suffix)
{
  return s.size() > suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
} // namespace

std::optional<ModelDescription> parseModelDescription(const json &j, const fs::path &file,
                                                      std::string &error)
{
  if (!j.is_object())
  {
    error = "the file is not a JSON object";
    return std::nullopt;
  }
  for (const char *k : kKeys)
    if (!j.contains(k))
    {
      error = std::string("missing key \"") + k + "\"";
      return std::nullopt;
    }
  for (auto it = j.begin(); it != j.end(); ++it)
    if (std::none_of(std::begin(kKeys), std::end(kKeys),
                     [&](const char *k) { return it.key() == k; }) &&
        std::none_of(std::begin(kOptionalKeys), std::end(kOptionalKeys),
                     [&](const char *k) { return it.key() == k; }))
    {
      error = "unknown key \"" + it.key() + "\"";
      return std::nullopt;
    }

  ModelDescription d;

  if (!j["model"].is_string())
  {
    error = "\"model\" must be a string";
    return std::nullopt;
  }
  const std::string model = j["model"].get<std::string>();
  if (model.find('/') != std::string::npos ||
      !(hasSuffix(model, ".onnx") || hasSuffix(model, ".tflite")))
  {
    error = "\"model\" \"" + model + "\" must be a plain file name ending .onnx or .tflite";
    return std::nullopt;
  }

  if (!j["color"].is_string() || (j["color"] != "rgb" && j["color"] != "bgr"))
  {
    error = "\"color\" must be \"rgb\" or \"bgr\"";
    return std::nullopt;
  }
  d.rgb = j["color"] == "rgb";

  if (!readTriplet(j["mean"], d.mean))
  {
    error = "\"mean\" must be a number or an array of 3 numbers";
    return std::nullopt;
  }
  if (!readTriplet(j["std"], d.std))
  {
    error = "\"std\" must be a number or an array of 3 numbers";
    return std::nullopt;
  }
  for (int c = 0; c < 3; ++c)
    if (!(d.std[c] > 0))
    {
      error = "\"std\" values must be greater than 0";
      return std::nullopt;
    }

  if (!j["fit"].is_string() || (j["fit"] != "stretch" && j["fit"] != "pad"))
  {
    error = "\"fit\" must be \"stretch\" or \"pad\"";
    return std::nullopt;
  }
  d.pad = j["fit"] == "pad";

  if (j.contains("size"))
  {
    const json &sz = j["size"];
    if (!sz.is_array() || sz.size() != 2 || !sz[0].is_number_integer() ||
        !sz[1].is_number_integer() || sz[0].get<long long>() <= 0 || sz[1].get<long long>() <= 0)
    {
      error = "\"size\" must be [width, height], two integers > 0";
      return std::nullopt;
    }
    d.size = cv::Size(sz[0].get<int>(), sz[1].get<int>());
  }

  const json &dec = j["decoder"];
  if (!dec.is_object())
  {
    error = "\"decoder\" must be an object";
    return std::nullopt;
  }
  if (!dec.contains("kind"))
  {
    error = "missing key \"decoder.kind\"";
    return std::nullopt;
  }
  if (!dec["kind"].is_string() || (dec["kind"] != "image" && dec["kind"] != "movenet"))
  {
    error = "decoder.kind \"" +
            (dec["kind"].is_string() ? dec["kind"].get<std::string>() : dec["kind"].dump()) +
            "\": known kinds: image, movenet";
    return std::nullopt;
  }
  d.kind =
      dec["kind"] == "movenet" ? ModelDescription::Kind::Movenet : ModelDescription::Kind::Image;
  const char *const kindKey = d.kind == ModelDescription::Kind::Movenet ? "points" : "channel";
  if (!dec.contains(kindKey))
  {
    error = std::string("missing key \"decoder.") + kindKey + "\"";
    return std::nullopt;
  }
  for (auto it = dec.begin(); it != dec.end(); ++it)
    if (it.key() != "kind" && it.key() != kindKey)
    {
      error = "unknown key \"decoder." + it.key() + "\"";
      return std::nullopt;
    }
  if (d.kind == ModelDescription::Kind::Image)
  {
    if (!dec["channel"].is_number_integer() || dec["channel"].get<long long>() < 0)
    {
      error = "\"decoder.channel\" must be an integer >= 0";
      return std::nullopt;
    }
    d.channel = dec["channel"].get<int>();
  }
  else
  {
    const json &pts = dec["points"];
    const char *const why = "\"decoder.points\" must be a non-empty list of distinct names "
                            "([a-z0-9_]+)";
    if (!pts.is_array() || pts.empty())
    {
      error = why;
      return std::nullopt;
    }
    for (const json &p : pts)
    {
      if (!p.is_string() || !nameFits(p.get<std::string>()) ||
          std::find(d.points.begin(), d.points.end(), p.get<std::string>()) != d.points.end())
      {
        error = std::string(why) + (p.is_string() ? ": \"" + p.get<std::string>() + "\"" : "");
        return std::nullopt;
      }
      d.points.push_back(p.get<std::string>());
    }
  }

  if (!j["source"].is_string())
  {
    error = "\"source\" must be a string";
    return std::nullopt;
  }
  if (!j["sha256"].is_string())
  {
    error = "\"sha256\" must be a string";
    return std::nullopt;
  }

  d.name = file.stem().string();
  d.file = file.string();
  d.model = fs::absolute(file.parent_path() / model).lexically_normal().string();
  return d;
}

cv::dnn::Image2BlobParams imageBlobParams(const ModelDescription &d, cv::Size netSize)
{
  // blobFromImageWithParams applies mean[i] and scalefactor[i] to the OUTPUT channel i, after the
  // swap, so the description's triplet (in the network's channel order) passes through as is.
  cv::Scalar scale, mean;
  for (int c = 0; c < 3; ++c)
  {
    scale[c] = 1.0 / (255.0 * d.std[c]);
    mean[c] = 255.0 * d.mean[c];
  }
  return cv::dnn::Image2BlobParams(scale, netSize, mean, d.rgb, CV_32F, cv::DNN_LAYOUT_NCHW,
                                   cv::dnn::DNN_PMODE_NULL, cv::Scalar(), cv::INTER_LINEAR);
}

std::vector<ModelDescription> findModelDescriptions(const std::vector<std::string> &folders,
                                                    const std::set<std::string> &taken)
{
  std::vector<ModelDescription> found;
  std::map<std::string, std::string> claimed; // name -> the file that has it
  for (const std::string &folder : folders)
  {
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
    {
      std::error_code fec;
      if (it->is_regular_file(fec) && it->path().extension() == ".json")
        files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());

    for (const fs::path &file : files)
    {
      const std::string name = file.stem().string();
      auto refuse = [&](const std::string &why)
      {
        std::cerr << "\033[1;31m[CVPipeline] " << file.string() << ": " << why
                  << "; not loaded\033[0m" << std::endl;
      };

      json j;
      {
        std::ifstream in(file);
        if (!in)
        {
          refuse("cannot read the file");
          continue;
        }
        try
        {
          j = json::parse(in);
        }
        catch (const json::exception &e)
        {
          refuse(std::string("not JSON (") + e.what() + ")");
          continue;
        }
      }
      if (!nameFits(name))
      {
        refuse("'" + name + "' is not a name ([a-z0-9_]+, not starting with _)");
        continue;
      }
      if (name == "none")
      {
        refuse("'none' is reserved: /cv/process reads it as passthrough");
        continue;
      }
      if (taken.count(name))
      {
        refuse("'" + name + "' is a built-in processor");
        continue;
      }
      if (const auto c = claimed.find(name); c != claimed.end())
      {
        std::cout << "[CVPipeline] model '" << name << "' is in both " << c->second << " and "
                  << file.string() << "; using " << c->second << std::endl;
        continue;
      }
      // Claimed before it is checked: a refused description is not replaced by a later folder's.
      claimed[name] = file.string();
      std::string error;
      std::optional<ModelDescription> d = parseModelDescription(j, file, error);
      if (!d)
      {
        refuse(error);
        continue;
      }
      found.push_back(std::move(*d));
    }
  }
  return found;
}
