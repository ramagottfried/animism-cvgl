#pragma once

#include "cv/AnalysisData.hpp"
#include "params/IControllable.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Gives a set's instances ids from one result to the next (R9): an instance continues the
// previous result's instance that matchNearest pairs it with, by position; any other gets the
// next id. Position: the mean of its points weighted by point score, the plain mean when the
// scores sum to <= 0. Ids count up from 0 and are never reused, reset() included.
class InstanceIds
{
public:
  void assign(PointSet &set, double radius); // fills set.id, then keeps set as the history
  void reset();                              // the next assign matches against nothing

private:
  std::vector<cv::Point2f> m_prev_pos;
  std::vector<int> m_prev_id;
  int m_next_id = 0;
};

// What prepare() hands the model thread: an image made from the frame, and where the frame lies in
// it (pixels of image; the whole image when the frame is copied as is).
struct PreparedFrame
{
  cv::Mat image;
  cv::Rect content;
};

// A points kind: what a PointsModel runs (R10). The kind owns its networks and its history; the
// PointsModel owns the thread, the selection, newest-wins and the newest result.
// Threads: prepare() on the camera thread; run() and reset() on the model thread; parameters() at
// boot, their values set by OSC on any thread (atomics); the names are fixed after construction.
class PointsKind
{
public:
  virtual ~PointsKind() = default;
  virtual const std::vector<std::string> &pointNames() const = 0; // decoder.points
  // decoder.labels; empty (the default) when the set has none.
  virtual const std::vector<std::string> &labelNames() const;
  // Once per frame while selected; frame is 8UC3, not empty. The frame's UMat is not to be kept:
  // the GL thread reads it after the swap.
  virtual PreparedFrame prepare(const cv::UMat &frame) = 0;
  // One result, or nullopt to skip this frame (with `why` set to have it printed, at most once a
  // second). Fills id, score, box, x, y, point_score, and label when labelNames() is not empty;
  // the PointsModel sets name, point_names and label_names. Ids are never reused within the set,
  // reset() included. A cv::Exception counts as a skip; the PointsModel catches and prints it.
  virtual std::optional<PointSet> run(const PreparedFrame &frame, std::string &why) = 0;
  // Before the first run of a new selection: the next run starts with no history; ids go on.
  virtual void reset() = 0;
  // /cv/<name>/...
  virtual std::vector<Parameter> parameters() = 0;
};

// A points model: a PointsKind (decoder.kind of a points kind in the table, R10) run on a thread
// of its own on the newest frame offered while it is selected, keeping its newest result.
// Threads: offer() on the camera thread; setSelected(), selected(), latest() on any; stop() from
// one thread; the rest on its own thread.
class PointsModel : public IControllable
{
public:
  PointsModel(std::string name, std::unique_ptr<PointsKind> kind); // starts the thread
  ~PointsModel();                                                  // stop()
  const std::string &name() const;
  // A change starts a new selection: the frame waiting and the result are dropped, and the kind
  // starts from no history (ids go on counting).
  void setSelected(bool on);
  bool selected() const;
  // When selected: the kind prepares the frame (8UC3) here, on the calling thread, and it is left
  // for the thread, replacing one not yet taken.
  void offer(const cv::UMat &frame);
  // The newest result of the current selection, else a set with no instances; name, point_names
  // and label_names always set.
  PointSet latest() const;
  // The thread finishes its pass and exits; offer() does nothing afterwards. Idempotent.
  void stop();
  // The kind's: /cv/<name>/...
  std::vector<Parameter> getParameters() override;

private:
  struct Pending
  {
    PreparedFrame frame;
    uint64_t generation;
  };
  void threadMain();

  const std::string m_name;
  std::unique_ptr<PointsKind> m_kind;

  mutable std::mutex m_lock; // guards the five below
  std::condition_variable m_wake;
  std::optional<Pending> m_pending;
  bool m_selected = false;
  uint64_t m_generation = 0;
  std::optional<PointSet> m_latest;
  bool m_stopping = false;

  // The model thread's own.
  uint64_t m_history_generation = 0;
  // At most one warning a second each: offer() (camera thread) and the model thread.
  std::chrono::steady_clock::time_point m_camera_warn{}, m_model_warn{};

  // Last: started at the end of the constructor.
  std::thread m_thread;
};
