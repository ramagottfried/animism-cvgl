#include "cv/models/Movenet.hpp"
#include "params/ParameterHelpers.hpp"

std::optional<MovenetDescription> parseMovenetDescription(const ModelFile &f, std::string &error)
{
  MovenetDescription d;
  d.name = f.name;
  if (!parseNetworkBlock(f.json, "", true, {"decoder"}, f, d.net, error))
    return std::nullopt;
  const nlohmann::json &dec = f.json["decoder"];
  if (!checkDecoderKeys(dec, {"points"}, error) ||
      !parseNames(dec["points"], "decoder.points", d.points, error))
    return std::nullopt;
  return d;
}

bool movenetOutputFits(const cv::Mat &out, size_t npoints, std::string &why)
{
  const int width = (int)(3 * npoints + 5);
  if (out.dims == 3 && out.size[0] == 1 && out.size[1] >= 1 && out.size[2] == width &&
      out.depth() == CV_32F)
    return true;
  why = "output is " + matShapeStr(out) + "; the movenet decoder takes 1xNx" +
        std::to_string(width) + " float (" + std::to_string(npoints) + " points)";
  return false;
}

PointSet decodeMovenet(const cv::Mat &out, const std::vector<std::string> &points,
                       const cv::Rect &content, cv::Size net, float min_score)
{
  PointSet set;
  set.point_names = points;
  const size_t P = points.size();
  const int rows = out.size[1], width = out.size[2];
  const float *base = out.ptr<float>();
  for (int r = 0; r < rows; ++r)
  {
    const float *row = base + (size_t)r * width;
    const float score = row[3 * P + 4];
    if (score < min_score)
      continue;
    set.score.push_back(score);
    for (size_t k = 0; k < P; ++k)
    {
      const cv::Point2f p = inputToImage(content, net, cv::Point2f(row[3 * k + 1], row[3 * k]));
      set.x.push_back(p.x);
      set.y.push_back(1.0f - p.y);
      set.point_score.push_back(row[3 * k + 2]);
    }
    const cv::Point2f lo = inputToImage(content, net, cv::Point2f(row[3 * P + 1], row[3 * P]));
    const cv::Point2f hi = inputToImage(content, net, cv::Point2f(row[3 * P + 3], row[3 * P + 2]));
    set.box.push_back(
        cv::Vec4f((lo.x + hi.x) / 2, 1.0f - (lo.y + hi.y) / 2, hi.x - lo.x, hi.y - lo.y));
  }
  return set;
}

MovenetKind::MovenetKind(MovenetDescription d)
    : m_desc(std::move(d)),
      m_runner("/cv/" + m_desc.name, m_desc.name, m_desc.net.model,
               [this](cv::dnn::Net &net, const std::vector<std::string> &)
               {
                 try
                 {
                   std::string why;
                   const std::optional<ModelInput> in = readModelInput(net, m_desc.net, true, why);
                   if (!in)
                   {
                     m_problem = why;
                     return;
                   }
                   net.setInput(zeroBlob(*in));
                   cv::Mat out;
                   if (!m_runner.forward(net, "", out))
                   {
                     m_problem = "the test forward pass failed";
                     return;
                   }
                   if (!movenetOutputFits(out, m_desc.points.size(), why))
                   {
                     m_problem = why;
                     return;
                   }
                   m_input = *in;
                   m_problem.clear();
                 }
                 catch (const cv::Exception &e)
                 {
                   m_problem = std::string("OpenCV: ") + e.what();
                 }
               })
{
}

PreparedFrame MovenetKind::prepare(const cv::UMat &frame)
{
  return {fitImage(frame, m_desc.net.pad, m_input.size),
          fitContent(m_desc.net.pad, frame.size(), m_input.size)};
}

std::optional<PointSet> MovenetKind::run(const PreparedFrame &frame, std::string &why)
{
  std::optional<PointSet> result;
  m_runner.tryRun(
      [&](cv::dnn::Net &net)
      {
        net.setInput(inputBlob(frame.image, m_desc.net, m_input));
        cv::Mat out;
        if (!m_runner.forward(net, "", out))
          return;
        if (!movenetOutputFits(out, m_desc.points.size(), why))
          return;
        result = decodeMovenet(out, m_desc.points, frame.content, m_input.size, m_min_score.load());
      });
  if (result)
    m_ids.assign(*result, m_track_radius.load());
  return result;
}

void MovenetKind::reset()
{
  m_ids.reset();
}

std::vector<Parameter> MovenetKind::parameters()
{
  return {param::Float("/cv/" + m_desc.name + "/min_score",
                       "Instances of " + m_desc.name + " scoring under this are not reported.",
                       m_min_score, 0.0f, 1.0f),
          param::Float("/cv/" + m_desc.name + "/track_radius",
                       "How far an instance of " + m_desc.name +
                           " may move from one result to the next and keep its id (0-1 of the "
                           "frame, as /cv/track_radius).",
                       m_track_radius, 0.0f, 1.0f)};
}

std::unique_ptr<PointsKind> makeMovenet(const ModelFile &f, ModelProblem &p)
{
  std::optional<MovenetDescription> d = parseMovenetDescription(f, p.refused);
  if (!d || !networksPresent({d->net.model}, p))
    return nullptr;
  auto k = std::make_unique<MovenetKind>(std::move(*d));
  if (!k->problem().empty())
  {
    p.refused = k->problem();
    return nullptr;
  }
  return k;
}
