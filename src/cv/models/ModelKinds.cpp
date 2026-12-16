#include "cv/models/ModelKinds.hpp"
#include "cv/models/MediapipeHand.hpp"
#include "cv/models/Movenet.hpp"
#include "cv/processors/ProcessorImageModel.hpp"
#include <filesystem>

// The table of kinds. A new kind is its own files plus one row here (docs/adding-a-model.md). It
// is a table and not self-registration because libcvgl is a static library, and the linker drops
// a self-registering object file nothing refers to.
const std::vector<ModelKind> &modelKinds()
{
  static const std::vector<ModelKind> kinds = {
      {"image", &makeImageModel, nullptr},
      {"movenet", nullptr, &makeMovenet},
      {"mediapipe_hand", nullptr, &makeMediapipeHand},
  };
  return kinds;
}

const ModelKind *findModelKind(const std::string &name)
{
  for (const ModelKind &k : modelKinds())
    if (name == k.name)
      return &k;
  return nullptr;
}

std::string modelKindNames()
{
  std::string names;
  for (const ModelKind &k : modelKinds())
    names += (names.empty() ? "" : ", ") + std::string(k.name);
  return names;
}

bool networksPresent(const std::vector<std::string> &paths, ModelProblem &p)
{
  bool all = true;
  for (const std::string &path : paths)
    if (!std::filesystem::exists(path))
    {
      p.not_fetched.push_back(std::filesystem::path(path).filename().string());
      all = false;
    }
  return all;
}
