#pragma once

#include "cv/models/ModelDescription.hpp"
#include "cv/models/ModelInput.hpp"
#include "cv/models/ModelKinds.hpp"
#include "cv/models/ModelRunner.hpp"
#include "cv/models/PointsModel.hpp"
#include <atomic>
#include <opencv2/core.hpp>

// models/<name>.json of decoder.kind "mediapipe_hand" (docs/ml-models-plan.md R10): the palm
// detector ("detector", with fit), the landmark network ("landmarks", no fit: the crop is its
// input), decoder.points (21) and decoder.labels (two: MediaPipe's Left, then Right).
struct HandDescription
{
  std::string name;
  NetworkBlock detector, landmarks;
  std::vector<std::string> points, labels;
};

// nullopt, with `error` one line naming the key, on a refusal.
std::optional<HandDescription> parseHandDescription(const ModelFile &f, std::string &error);

// --- Geometry. Frame pixels throughout, y down, unless a line says 0-1. ---

cv::Point2f rotate(cv::Point2f v, float r);
float normalizeRadians(float a); // into [-pi, pi), as MediaPipe's NormalizeRadians

// MediaPipe's SSD anchors for the palm detector (strides 8, 16, 16, 16; offset 0.5; fixed size),
// as centres in 0-1 of the input. Layers of equal stride merge: stride 8 gives 2 anchors per
// cell, stride 16 gives 6. In order: stride 8 then 16; within one, rows, then columns, then the
// cell's anchors. 192x192: 2016.
std::vector<cv::Point2f> palmAnchors(cv::Size input);

// A detection: the box and the two of the network's seven keypoints the crop uses (0, the wrist;
// 2, the middle-finger base). All 0-1 of the detector input until mapped.
struct PalmDetection
{
  float score;
  cv::Rect2f box;
  cv::Point2f wrist, middle;
};

// boxes: anchors.size() rows of 18 floats, scores: anchors.size() logits. Rows under min_score
// (after the sigmoid) are dropped.
std::vector<PalmDetection> decodePalms(const float *boxes, const float *scores,
                                       const std::vector<cv::Point2f> &anchors, cv::Size input,
                                       float min_score);

// Overlapping detections (IoU > iou with the best remaining) merge into one: the best's score and
// the score-weighted mean of their boxes and keypoints. Best first.
std::vector<PalmDetection> weightedNms(std::vector<PalmDetection> dets, float iou);

// The rotation that turns the line from -> to upright (to straight above from: 0; to the right:
// pi/2; to the left: -pi/2).
float uprightRotation(cv::Point2f from, cv::Point2f to);

// A square in the frame.
struct HandRect
{
  cv::Point2f centre;
  float side;
  float rotation;
};

HandRect rectFromPalm(const cv::Rect2f &box, cv::Point2f wrist, cv::Point2f middle);
HandRect rectFromLandmarks(const std::vector<cv::Point2f> &points); // 21 points
// Input pixels of an S x S crop to frame pixels.
cv::Matx23f cropToFrame(const HandRect &rect, int S);
// IoU of the axis-aligned squares centre +- side / 2, rotation ignored.
float squareIou(const HandRect &a, const HandRect &b);

struct HandCandidate
{
  HandRect rect;
  int id; // -1: from a detection
};

// Tracked (ascending id) then detected (score order), each kept unless `max` are kept or its IoU
// with one already kept is > 0.5: a tracked hand wins over a detection, and of two tracked hands
// that overlap the newer goes.
std::vector<HandCandidate> chooseHands(const std::vector<HandCandidate> &tracked,
                                       const std::vector<HandCandidate> &detected, int max);

int handLabel(float handedness); // 1 above 0.5, else 0

// The mediapipe_hand points kind: finds hands with the palm detector while fewer than
// max_instances are tracked, crops each (rotated, scaled) into the landmark network, and crops
// the next frame's hand from its last landmarks. Loads at construction; problem() is empty when
// it is usable.
class MediapipeHandKind : public PointsKind
{
public:
  explicit MediapipeHandKind(HandDescription d);
  // The first failure, prefixed "detector: " or "landmarks: "; empty when usable.
  std::string problem() const;
  const std::vector<std::string> &pointNames() const override
  {
    return m_desc.points;
  }
  const std::vector<std::string> &labelNames() const override
  {
    return m_desc.labels;
  }
  PreparedFrame prepare(const cv::UMat &frame) override;
  std::optional<PointSet> run(const PreparedFrame &frame, std::string &why) override;
  void reset() override;
  // /cv/<name>/max_instances, min_score, detect_score
  std::vector<Parameter> parameters() override;

private:
  struct TrackedHand
  {
    int id;
    std::vector<cv::Point2f> points; // 0-1 of the frame, y down
  };

  HandDescription m_desc;
  std::string m_detector_problem = "the network did not load";
  std::string m_landmarks_problem = "the network did not load";
  std::vector<cv::Point2f> m_anchors;
  ModelInput m_detector_input, m_landmarks_input;
  int m_boxes_output = 0, m_scores_output = 1; // which detector output is which
  std::atomic<int> m_max_instances{2};
  std::atomic<float> m_min_score{0.5f}, m_detect_score{0.5f};

  // The model thread's own.
  std::vector<TrackedHand> m_tracked;
  int m_next_id = 0;

  // Each loads in its constructor, calling back into the members above.
  ModelRunner m_detector, m_landmarks;
};

std::unique_ptr<PointsKind> makeMediapipeHand(const ModelFile &f, ModelProblem &p);
