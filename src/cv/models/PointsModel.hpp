#pragma once

#include "cv/AnalysisData.hpp"
#include "cv/models/ModelDescription.hpp"
#include "cv/models/ModelInput.hpp"
#include "cv/models/ModelRunner.hpp"
#include "params/IControllable.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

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

// A described model of a points kind (decoder.kind "movenet"; R9). Loads at construction; runs on
// a thread of its own on the newest frame offered while it is selected, and keeps its newest
// result. Threads: offer() on the camera thread; setSelected(), selected(), latest() on any;
// stop() from one thread; the rest on its own thread.
class PointsModel : public IControllable
{
public:
  explicit PointsModel(ModelDescription d); // starts the thread when problem() is empty
  ~PointsModel();                           // stop()
  const std::string &problem() const;       // empty when usable; fixed after construction
  const std::string &name() const;
  // A change starts a new selection: the frame waiting and the result are dropped, and matching
  // starts from nothing (ids go on counting).
  void setSelected(bool on);
  bool selected() const;
  // When selected and usable: fits the frame (8UC3) into the input here, on the calling thread,
  // and leaves it for the thread, replacing one not yet taken.
  void offer(const cv::UMat &frame);
  // The newest result of the current selection, else a set with no instances; name and
  // point_names always set.
  PointSet latest() const;
  // The thread finishes its pass and exits; offer() does nothing afterwards. Idempotent.
  void stop();
  // /cv/<name>/min_score, /cv/<name>/track_radius
  std::vector<Parameter> getParameters() override;

private:
  struct Pending
  {
    cv::Mat fitted;
    cv::Rect content;
    uint64_t generation;
  };
  void threadMain();

  ModelDescription m_desc;
  std::string m_problem = "the network did not load";
  ModelInput m_input;
  std::atomic<float> m_min_score{0.2f}, m_track_radius{0.2f};

  mutable std::mutex m_lock; // guards the five below
  std::condition_variable m_wake;
  std::optional<Pending> m_pending;
  bool m_selected = false;
  uint64_t m_generation = 0;
  std::optional<PointSet> m_latest;
  bool m_stopping = false;

  // The model thread's own.
  InstanceIds m_ids;
  uint64_t m_history_generation = 0;
  // At most one warning a second each: offer() (camera thread) and the model thread.
  std::chrono::steady_clock::time_point m_camera_warn{}, m_model_warn{};

  // Loads in its constructor, calling back into the members above.
  ModelRunner m_runner;

  // Last: started at the end of the constructor, only when m_problem is empty.
  std::thread m_thread;
};
