#pragma once

#include "cv/models/ModelDescription.hpp"
#include "cv/models/ModelInput.hpp"
#include "cv/models/ModelKinds.hpp"
#include "cv/models/ModelRunner.hpp"
#include "cv/models/PointsModel.hpp"
#include <atomic>

// models/<name>.json of decoder.kind "movenet": a network block at the top level, and
// decoder.points.
struct MovenetDescription
{
  std::string name;
  NetworkBlock net;
  std::vector<std::string> points;
};

// nullopt, with `error` one line naming the key, on a refusal.
std::optional<MovenetDescription> parseMovenetDescription(const ModelFile &f, std::string &error);

// True when `out` is a movenet output for `npoints` points: 3-D 1 x N x (3*npoints + 5) float,
// N >= 1. Else why: "output is <shape>; the movenet decoder takes 1xNx<3P+5> float (<P> points)".
bool movenetOutputFits(const cv::Mat &out, size_t npoints, std::string &why);

// The instances of a movenet output at or above min_score, in row order. Row layout: for k <
// P, (y, x, score) at 3k; then ymin, xmin, ymax, xmax, score at 3P. Positions go through
// inputToImage(content, net, (x, y)) and y is flipped (1 - y). Box: the corners (xmin, ymin) and
// (xmax, ymax) mapped the same way, stored as centre x, centre y (flipped), w, h. Sets
// point_names; name, ids and the event lists are left empty. Precondition: movenetOutputFits.
PointSet decodeMovenet(const cv::Mat &out, const std::vector<std::string> &points,
                       const cv::Rect &content, cv::Size net, float min_score);

// The movenet points kind (R9): one network, instances matched between results by position.
// Loads at construction; problem() is empty when it is usable.
class MovenetKind : public PointsKind
{
public:
  explicit MovenetKind(MovenetDescription d);
  const std::string &problem() const
  {
    return m_problem;
  }
  const std::vector<std::string> &pointNames() const override
  {
    return m_desc.points;
  }
  PreparedFrame prepare(const cv::UMat &frame) override;
  std::optional<PointSet> run(const PreparedFrame &frame, std::string &why) override;
  void reset() override;
  // /cv/<name>/min_score, /cv/<name>/track_radius
  std::vector<Parameter> parameters() override;

private:
  MovenetDescription m_desc;
  std::string m_problem = "the network did not load";
  ModelInput m_input;
  std::atomic<float> m_min_score{0.2f}, m_track_radius{0.2f};
  InstanceIds m_ids; // the model thread's

  // Loads in its constructor, calling back into the members above.
  ModelRunner m_runner;
};

std::unique_ptr<PointsKind> makeMovenet(const ModelFile &f, ModelProblem &p);
