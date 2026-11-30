#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Timestamped time series for the Analysis window's plots. Any thread may push; the GUI takes a
// snapshot of a time window and draws from the copy, so it never draws while holding the lock.
// A series is identified by (group, order); each keeps its newest kCapacity samples.
class PlotStore
{
public:
  enum class Kind
  {
    Scalar,
    Index,
    ObjectID
  };                                        // how a series' label is drawn
  static constexpr size_t kCapacity = 4096; // samples per series (~68 s at 60 Hz)

  // The process-wide store the Lua plot() global writes to. A function-local static, so it
  // outlives the GUI (destroyed before the cue runner's timer thread is joined).
  static PlotStore &global();

  PlotStore() : m_start(std::chrono::steady_clock::now())
  {
  }

  // Timestamps with now(). Allocates only when the series is first seen.
  void push(const std::string &group, Kind kind, int order, float value);
  void push(const std::string &group, Kind kind, int order, float value, double t); // for tests

  struct Series
  {
    std::string group;
    Kind kind;
    int order;
    std::vector<double> t;
    std::vector<float> v;
  };

  // Samples with t >= since, oldest first. Series sorted by (group, order); a series with no
  // samples in range is omitted.
  std::vector<Series> snapshot(double since) const;

  void prune(double olderThan); // drops series whose NEWEST sample is < olderThan
  void removeGroup(const std::string &group);
  void clear();
  // True once after a push created a series whose group had never been pushed before (clear,
  // prune and removeGroup do not forget a group). Clears the flag.
  bool takeNewGroup();
  double now() const; // seconds since construction, steady_clock

private:
  struct Ring
  {
    Kind kind = Kind::Scalar;
    std::vector<double> t;
    std::vector<float> v;
    size_t head = 0;  // next write position
    size_t count = 0; // valid samples
    double newest = 0.0;
  };

  std::chrono::steady_clock::time_point m_start;
  mutable std::mutex m_mutex;
  std::map<std::pair<std::string, int>, Ring> m_series;
  std::set<std::string> m_seen_groups; // every group ever pushed
  bool m_new_group = false;
};
