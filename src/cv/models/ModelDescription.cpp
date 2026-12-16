#include "cv/models/ModelDescription.hpp"
#include "cv/models/ModelKinds.hpp"
#include "utils/NameRule.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

namespace fs = std::filesystem;
using nlohmann::json;

namespace
{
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

bool listed(const std::vector<std::string> &keys, const std::string &k)
{
  return std::find(keys.begin(), keys.end(), k) != keys.end();
}
} // namespace

bool parseNetworkBlock(const json &obj, const std::string &where, bool withFit,
                       const std::vector<std::string> &others, const ModelFile &f,
                       NetworkBlock &out, std::string &error)
{
  if (!obj.is_object())
  {
    error = where.empty() ? "the file is not a JSON object"
                          : "\"" + where.substr(0, where.size() - 1) + "\" must be an object";
    return false;
  }
  std::vector<std::string> required = {"model", "color", "mean", "std", "source", "sha256"};
  if (withFit)
    required.push_back("fit");
  for (const std::string &k : required)
    if (!obj.contains(k))
    {
      error = "missing key \"" + where + k + "\"";
      return false;
    }
  for (auto it = obj.begin(); it != obj.end(); ++it)
    if (!listed(required, it.key()) && !listed(others, it.key()) && it.key() != "size")
    {
      error = "unknown key \"" + where + it.key() + "\"";
      return false;
    }

  NetworkBlock b;

  if (!obj["model"].is_string())
  {
    error = "\"" + where + "model\" must be a string";
    return false;
  }
  const std::string model = obj["model"].get<std::string>();
  if (model.find('/') != std::string::npos ||
      !(hasSuffix(model, ".onnx") || hasSuffix(model, ".tflite")))
  {
    error = "\"" + where + "model\" \"" + model +
            "\" must be a plain file name ending .onnx or .tflite";
    return false;
  }

  if (!obj["color"].is_string() || (obj["color"] != "rgb" && obj["color"] != "bgr"))
  {
    error = "\"" + where + "color\" must be \"rgb\" or \"bgr\"";
    return false;
  }
  b.rgb = obj["color"] == "rgb";

  if (!readTriplet(obj["mean"], b.mean))
  {
    error = "\"" + where + "mean\" must be a number or an array of 3 numbers";
    return false;
  }
  if (!readTriplet(obj["std"], b.std))
  {
    error = "\"" + where + "std\" must be a number or an array of 3 numbers";
    return false;
  }
  for (int c = 0; c < 3; ++c)
    if (!(b.std[c] > 0))
    {
      error = "\"" + where + "std\" values must be greater than 0";
      return false;
    }

  if (withFit)
  {
    if (!obj["fit"].is_string() || (obj["fit"] != "stretch" && obj["fit"] != "pad"))
    {
      error = "\"" + where + "fit\" must be \"stretch\" or \"pad\"";
      return false;
    }
    b.pad = obj["fit"] == "pad";
  }

  if (obj.contains("size"))
  {
    const json &sz = obj["size"];
    if (!sz.is_array() || sz.size() != 2 || !sz[0].is_number_integer() ||
        !sz[1].is_number_integer() || sz[0].get<long long>() <= 0 || sz[1].get<long long>() <= 0)
    {
      error = "\"" + where + "size\" must be [width, height], two integers > 0";
      return false;
    }
    b.size = cv::Size(sz[0].get<int>(), sz[1].get<int>());
  }

  if (!obj["source"].is_string())
  {
    error = "\"" + where + "source\" must be a string";
    return false;
  }
  if (!obj["sha256"].is_string())
  {
    error = "\"" + where + "sha256\" must be a string";
    return false;
  }

  b.model = fs::absolute(fs::path(f.file).parent_path() / model).lexically_normal().string();
  out = std::move(b);
  return true;
}

bool checkDecoderKeys(const json &decoder, const std::vector<std::string> &required,
                      std::string &error)
{
  for (const std::string &k : required)
    if (!decoder.contains(k))
    {
      error = "missing key \"decoder." + k + "\"";
      return false;
    }
  for (auto it = decoder.begin(); it != decoder.end(); ++it)
    if (it.key() != "kind" && !listed(required, it.key()))
    {
      error = "unknown key \"decoder." + it.key() + "\"";
      return false;
    }
  return true;
}

bool parseNames(const json &v, const std::string &key, std::vector<std::string> &out,
                std::string &error)
{
  const std::string why = "\"" + key + "\" must be a non-empty list of distinct names ([a-z0-9_]+)";
  if (!v.is_array() || v.empty())
  {
    error = why;
    return false;
  }
  std::vector<std::string> names;
  for (const json &p : v)
  {
    if (!p.is_string() || !nameFits(p.get<std::string>()) ||
        std::find(names.begin(), names.end(), p.get<std::string>()) != names.end())
    {
      error = why + (p.is_string() ? ": \"" + p.get<std::string>() + "\"" : "");
      return false;
    }
    names.push_back(p.get<std::string>());
  }
  out = std::move(names);
  return true;
}

const ModelKind *checkDecoderKind(const json &j, std::string &error)
{
  if (!j.is_object())
  {
    error = "the file is not a JSON object";
    return nullptr;
  }
  if (!j.contains("decoder"))
  {
    error = "missing key \"decoder\"";
    return nullptr;
  }
  const json &dec = j["decoder"];
  if (!dec.is_object())
  {
    error = "\"decoder\" must be an object";
    return nullptr;
  }
  if (!dec.contains("kind"))
  {
    error = "missing key \"decoder.kind\"";
    return nullptr;
  }
  const ModelKind *kind =
      dec["kind"].is_string() ? findModelKind(dec["kind"].get<std::string>()) : nullptr;
  if (!kind)
    error = "decoder.kind \"" +
            (dec["kind"].is_string() ? dec["kind"].get<std::string>() : dec["kind"].dump()) +
            "\": known kinds: " + modelKindNames();
  return kind;
}

cv::dnn::Image2BlobParams imageBlobParams(const NetworkBlock &b, cv::Size netSize)
{
  // blobFromImageWithParams applies mean[i] and scalefactor[i] to the OUTPUT channel i, after the
  // swap, so the description's triplet (in the network's channel order) passes through as is.
  cv::Scalar scale, mean;
  for (int c = 0; c < 3; ++c)
  {
    scale[c] = 1.0 / (255.0 * b.std[c]);
    mean[c] = 255.0 * b.mean[c];
  }
  return cv::dnn::Image2BlobParams(scale, netSize, mean, b.rgb, CV_32F, cv::DNN_LAYOUT_NCHW,
                                   cv::dnn::DNN_PMODE_NULL, cv::Scalar(), cv::INTER_LINEAR);
}

std::vector<ModelFile> findModelFiles(const std::vector<std::string> &folders,
                                      const std::set<std::string> &taken)
{
  std::vector<ModelFile> found;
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
      const ModelKind *kind = checkDecoderKind(j, error);
      if (!kind)
      {
        refuse(error);
        continue;
      }
      found.push_back(ModelFile{name, file.string(), std::move(j), kind});
    }
  }
  return found;
}
