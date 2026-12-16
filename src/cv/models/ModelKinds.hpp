#pragma once

#include "cv/models/ModelDescription.hpp"
#include <memory>
#include <string>
#include <vector>

class ICVProcessor;
class PointsKind;

// Why a factory made nothing. Exactly one is non-empty when it returns nullptr.
struct ModelProblem
{
  std::string refused;                  // one line: a description key, a network that does not fit
  std::vector<std::string> not_fetched; // file names of network files not there: nothing loaded
};

// A row of the table of kinds (docs/ml-models-plan.md R10). Exactly one factory is set, and which
// one is the setting the kind feeds: `image` /cv/process (an ICVProcessor), `points` /cv/models
// (a PointsKind, which CVPipeline wraps in a PointsModel). A factory parses the description,
// checks its network files are there, loads them, and returns nullptr with `problem` filled when
// any step fails.
struct ModelKind
{
  const char *name; // decoder.kind
  std::unique_ptr<ICVProcessor> (*image)(const ModelFile &, ModelProblem &);
  std::unique_ptr<PointsKind> (*points)(const ModelFile &, ModelProblem &);
};

const std::vector<ModelKind> &modelKinds();              // the table, in ModelKinds.cpp
const ModelKind *findModelKind(const std::string &name); // nullptr when not in it
std::string modelKindNames();                            // "image, movenet, mediapipe_hand"
// True when every path exists; else the missing ones' file names are added to p.not_fetched.
bool networksPresent(const std::vector<std::string> &paths, ModelProblem &p);
