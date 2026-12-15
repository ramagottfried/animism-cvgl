#include "cv/models/PointsModel.hpp"
#include "cv/NearestMatch.hpp"
#include "params/ParameterHelpers.hpp"
#include <iostream>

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

void InstanceIds::assign(PointSet &set, double radius)
{
  const size_t P = set.point_names.size();
  const size_t n = P ? set.x.size() / P : 0;
  std::vector<cv::Point2f> pos(n);
  for (size_t i = 0; i < n; ++i)
  {
    double wsum = 0, sx = 0, sy = 0, px = 0, py = 0;
    for (size_t k = 0; k < P; ++k)
    {
      const size_t at = i * P + k;
      const double w = set.point_score[at];
      wsum += w;
      sx += w * set.x[at];
      sy += w * set.y[at];
      px += set.x[at];
      py += set.y[at];
    }
    pos[i] = wsum > 0 ? cv::Point2f((float)(sx / wsum), (float)(sy / wsum))
                      : cv::Point2f((float)(px / P), (float)(py / P));
  }

  const NearestMatch match = matchNearest(m_prev_pos, pos, radius);
  set.id.assign(n, -1);
  for (size_t i = 0; i < n; ++i)
    set.id[i] = match.cur_to_prev[i] >= 0 ? m_prev_id[match.cur_to_prev[i]] : m_next_id++;
  m_prev_pos = std::move(pos);
  m_prev_id = set.id;
}

void InstanceIds::reset()
{
  m_prev_pos.clear();
  m_prev_id.clear();
}

PointsModel::PointsModel(ModelDescription d)
    : m_desc(std::move(d)),
      m_runner("/cv/" + m_desc.name, m_desc.name, m_desc.model,
               [this](cv::dnn::Net &net, const std::vector<std::string> &)
               {
                 try
                 {
                   std::string why;
                   const std::optional<ModelInput> in = readModelInput(net, m_desc, why);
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
  if (m_problem.empty())
    m_thread = std::thread([this] { threadMain(); });
}

PointsModel::~PointsModel()
{
  stop();
}

const std::string &PointsModel::problem() const
{
  return m_problem;
}

const std::string &PointsModel::name() const
{
  return m_desc.name;
}

void PointsModel::setSelected(bool on)
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (on == m_selected)
    return;
  m_selected = on;
  ++m_generation;
  m_pending.reset();
  m_latest.reset();
}

bool PointsModel::selected() const
{
  std::lock_guard<std::mutex> lock(m_lock);
  return m_selected;
}

void PointsModel::offer(const cv::UMat &frame)
{
  {
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_stopping || !m_selected)
      return;
  }
  if (!m_problem.empty() || frame.empty())
    return;
  if (frame.type() != CV_8UC3)
  {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_camera_warn >= std::chrono::seconds(1))
    {
      std::cerr << "\033[1;33m[" << m_desc.name << "] frame is not 8-bit BGR\033[0m" << std::endl;
      m_camera_warn = now;
    }
    return;
  }
  const cv::Rect content = fitContent(m_desc.pad, frame.size(), m_input.size);
  cv::Mat fitted = fitImage(frame, m_desc.pad, m_input.size);
  {
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_stopping || !m_selected)
      return;
    m_pending = Pending{std::move(fitted), content, m_generation};
  }
  m_wake.notify_one();
}

PointSet PointsModel::latest() const
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (m_latest)
    return *m_latest;
  PointSet empty;
  empty.name = m_desc.name;
  empty.point_names = m_desc.points;
  return empty;
}

void PointsModel::stop()
{
  {
    std::lock_guard<std::mutex> lock(m_lock);
    m_stopping = true;
    m_pending.reset();
  }
  m_wake.notify_all();
  if (m_thread.joinable())
    m_thread.join();
}

void PointsModel::threadMain()
{
  for (;;)
  {
    Pending pending;
    {
      std::unique_lock<std::mutex> lock(m_lock);
      m_wake.wait(lock, [this] { return m_stopping || m_pending.has_value(); });
      if (m_stopping)
        return;
      pending = std::move(*m_pending);
      m_pending.reset();
    }
    if (pending.generation != m_history_generation)
    {
      m_ids.reset();
      m_history_generation = pending.generation;
    }

    std::optional<PointSet> result;
    m_runner.tryRun(
        [&](cv::dnn::Net &net)
        {
          try
          {
            net.setInput(inputBlob(pending.fitted, m_desc, m_input));
            cv::Mat out;
            if (!m_runner.forward(net, "", out))
              return;
            std::string why;
            if (!movenetOutputFits(out, m_desc.points.size(), why))
            {
              const auto now = std::chrono::steady_clock::now();
              if (now - m_model_warn >= std::chrono::seconds(1))
              {
                std::cerr << "\033[1;33m[" << m_desc.name << "] " << why << "\033[0m" << std::endl;
                m_model_warn = now;
              }
              return;
            }
            result = decodeMovenet(out, m_desc.points, pending.content, m_input.size,
                                   m_min_score.load());
          }
          catch (const cv::Exception &e)
          {
            const auto now = std::chrono::steady_clock::now();
            if (now - m_model_warn >= std::chrono::seconds(1))
            {
              std::cerr << "\033[1;33m[" << m_desc.name << "] OpenCV: " << e.what() << "\033[0m"
                        << std::endl;
              m_model_warn = now;
            }
          }
        });
    if (!result)
      continue;
    result->name = m_desc.name;
    m_ids.assign(*result, m_track_radius.load());
    std::lock_guard<std::mutex> lock(m_lock);
    if (pending.generation == m_generation && m_selected && !m_stopping)
      m_latest = std::move(result);
  }
}

std::vector<Parameter> PointsModel::getParameters()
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
