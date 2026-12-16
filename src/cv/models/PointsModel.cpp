#include "cv/models/PointsModel.hpp"
#include "cv/NearestMatch.hpp"
#include <iostream>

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

const std::vector<std::string> &PointsKind::labelNames() const
{
  static const std::vector<std::string> none;
  return none;
}

PointsModel::PointsModel(std::string name, std::unique_ptr<PointsKind> kind)
    : m_name(std::move(name)), m_kind(std::move(kind))
{
  m_thread = std::thread([this] { threadMain(); });
}

PointsModel::~PointsModel()
{
  stop();
}

const std::string &PointsModel::name() const
{
  return m_name;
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
  if (frame.empty())
    return;
  if (frame.type() != CV_8UC3)
  {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_camera_warn >= std::chrono::seconds(1))
    {
      std::cerr << "\033[1;33m[" << m_name << "] frame is not 8-bit BGR\033[0m" << std::endl;
      m_camera_warn = now;
    }
    return;
  }
  PreparedFrame prepared = m_kind->prepare(frame);
  {
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_stopping || !m_selected)
      return;
    m_pending = Pending{std::move(prepared), m_generation};
  }
  m_wake.notify_one();
}

PointSet PointsModel::latest() const
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (m_latest)
    return *m_latest;
  PointSet empty;
  empty.name = m_name;
  empty.point_names = m_kind->pointNames();
  empty.label_names = m_kind->labelNames();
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
  auto warn = [&](const std::string &what)
  {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_model_warn >= std::chrono::seconds(1))
    {
      std::cerr << "\033[1;33m[" << m_name << "] " << what << "\033[0m" << std::endl;
      m_model_warn = now;
    }
  };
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
      m_kind->reset();
      m_history_generation = pending.generation;
    }

    std::optional<PointSet> result;
    try
    {
      std::string why;
      result = m_kind->run(pending.frame, why);
      if (!result && !why.empty())
        warn(why);
    }
    catch (const cv::Exception &e)
    {
      warn(std::string("OpenCV: ") + e.what());
    }
    if (!result)
      continue;
    result->name = m_name;
    result->point_names = m_kind->pointNames();
    result->label_names = m_kind->labelNames();
    std::lock_guard<std::mutex> lock(m_lock);
    if (pending.generation == m_generation && m_selected && !m_stopping)
      m_latest = std::move(result);
  }
}

std::vector<Parameter> PointsModel::getParameters()
{
  return m_kind->parameters();
}
