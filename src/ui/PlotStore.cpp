#include "ui/PlotStore.hpp"

PlotStore &PlotStore::global()
{
  static PlotStore store;
  return store;
}

double PlotStore::now() const
{
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
}

void PlotStore::push(const std::string &group, Kind kind, int order, float value)
{
  push(group, kind, order, value, now());
}

void PlotStore::push(const std::string &group, Kind kind, int order, float value, double t)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  Ring &r = m_series[{group, order}];
  if (m_seen_groups.insert(group).second)
    m_new_group = true;
  if (r.t.empty())
  {
    r.t.resize(kCapacity);
    r.v.resize(kCapacity);
  }
  r.kind = kind;
  r.t[r.head] = t;
  r.v[r.head] = value;
  r.head = (r.head + 1) % kCapacity;
  if (r.count < kCapacity)
    ++r.count;
  r.newest = t;
}

std::vector<PlotStore::Series> PlotStore::snapshot(double since) const
{
  std::vector<Series> out;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &[key, r] : m_series) // std::map: already sorted by (group, order)
  {
    Series s;
    const size_t first = (r.head + kCapacity - r.count) % kCapacity; // oldest sample
    for (size_t i = 0; i < r.count; ++i)
    {
      const size_t idx = (first + i) % kCapacity;
      if (r.t[idx] < since)
        continue;
      s.t.push_back(r.t[idx]);
      s.v.push_back(r.v[idx]);
    }
    if (s.t.empty())
      continue;
    s.group = key.first;
    s.order = key.second;
    s.kind = r.kind;
    out.push_back(std::move(s));
  }
  return out;
}

void PlotStore::prune(double olderThan)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto it = m_series.begin(); it != m_series.end();)
  {
    if (it->second.newest < olderThan)
      it = m_series.erase(it);
    else
      ++it;
  }
}

void PlotStore::removeGroup(const std::string &group)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto it = m_series.begin(); it != m_series.end();)
  {
    if (it->first.first == group)
      it = m_series.erase(it);
    else
      ++it;
  }
}

void PlotStore::clear()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_series.clear();
}

bool PlotStore::getNewGroup()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  const bool b = m_new_group;
  m_new_group = false;
  return b;
}
