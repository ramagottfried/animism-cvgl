#include "cv/models/MediapipeHand.hpp"
#include "params/ParameterHelpers.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <opencv2/imgproc.hpp>

namespace
{
const float kPi = 3.14159265358979323846f;

// "a, b" of the shapes of mats, for messages.
std::string shapesStr(const std::vector<cv::Mat> &outs)
{
  std::string s;
  for (const cv::Mat &m : outs)
    s += (s.empty() ? "" : ", ") + matShapeStr(m);
  return s;
}

const float *floats(const cv::Mat &m, cv::Mat &keep)
{
  keep = m.isContinuous() ? m : m.clone();
  return keep.ptr<float>();
}

float iouOf(const cv::Rect2f &a, const cv::Rect2f &b)
{
  const float ix = std::max(0.0f, std::min(a.x + a.width, b.x + b.width) - std::max(a.x, b.x));
  const float iy = std::max(0.0f, std::min(a.y + a.height, b.y + b.height) - std::max(a.y, b.y));
  const float inter = ix * iy;
  const float uni = a.width * a.height + b.width * b.height - inter;
  return uni > 0 ? inter / uni : 0.0f;
}
} // namespace

std::optional<HandDescription> parseHandDescription(const ModelFile &f, std::string &error)
{
  const nlohmann::json &j = f.json;
  HandDescription d;
  d.name = f.name;
  for (const char *k : {"detector", "landmarks", "decoder"})
    if (!j.contains(k))
    {
      error = std::string("missing key \"") + k + "\"";
      return std::nullopt;
    }
  for (auto it = j.begin(); it != j.end(); ++it)
    if (it.key() != "detector" && it.key() != "landmarks" && it.key() != "decoder")
    {
      error = "unknown key \"" + it.key() + "\"";
      return std::nullopt;
    }
  if (!parseNetworkBlock(j["detector"], "detector.", true, {}, f, d.detector, error) ||
      !parseNetworkBlock(j["landmarks"], "landmarks.", false, {}, f, d.landmarks, error))
    return std::nullopt;
  const nlohmann::json &dec = j["decoder"];
  if (!checkDecoderKeys(dec, {"points", "labels"}, error) ||
      !parseNames(dec["points"], "decoder.points", d.points, error) ||
      !parseNames(dec["labels"], "decoder.labels", d.labels, error))
    return std::nullopt;
  if (d.labels.size() != 2)
  {
    error = "\"decoder.labels\" must be two names: MediaPipe's Left, then Right";
    return std::nullopt;
  }
  return d;
}

// --- Geometry ---

cv::Point2f rotate(cv::Point2f v, float r)
{
  const float c = std::cos(r), s = std::sin(r);
  return cv::Point2f(v.x * c - v.y * s, v.x * s + v.y * c);
}

float normalizeRadians(float a)
{
  return a - 2 * kPi * std::floor((a + kPi) / (2 * kPi));
}

std::vector<cv::Point2f> palmAnchors(cv::Size input)
{
  std::vector<cv::Point2f> anchors;
  const int strides[] = {8, 16};
  const int perCell[] = {2, 6};
  for (int l = 0; l < 2; ++l)
  {
    const int fw = (input.width + strides[l] - 1) / strides[l];
    const int fh = (input.height + strides[l] - 1) / strides[l];
    for (int y = 0; y < fh; ++y)
      for (int x = 0; x < fw; ++x)
        for (int a = 0; a < perCell[l]; ++a)
          anchors.emplace_back((x + 0.5f) / fw, (y + 0.5f) / fh);
  }
  return anchors;
}

std::vector<PalmDetection> decodePalms(const float *boxes, const float *scores,
                                       const std::vector<cv::Point2f> &anchors, cv::Size input,
                                       float min_score)
{
  std::vector<PalmDetection> out;
  const float W = (float)input.width, H = (float)input.height;
  for (size_t r = 0; r < anchors.size(); ++r)
  {
    const float logit = std::min(100.0f, std::max(-100.0f, scores[r]));
    const float score = 1.0f / (1.0f + std::exp(-logit));
    if (score < min_score)
      continue;
    const float *b = boxes + 18 * r;
    const cv::Point2f a = anchors[r];
    const float cx = b[0] / W + a.x, cy = b[1] / H + a.y, w = b[2] / W, h = b[3] / H;
    PalmDetection d;
    d.score = score;
    d.box = cv::Rect2f(cx - w / 2, cy - h / 2, w, h);
    d.wrist = cv::Point2f(b[4] / W + a.x, b[5] / H + a.y);
    d.middle = cv::Point2f(b[8] / W + a.x, b[9] / H + a.y);
    out.push_back(d);
  }
  return out;
}

std::vector<PalmDetection> weightedNms(std::vector<PalmDetection> dets, float iou)
{
  std::stable_sort(dets.begin(), dets.end(), [](const PalmDetection &a, const PalmDetection &b)
                   { return a.score > b.score; });
  std::vector<PalmDetection> out;
  while (!dets.empty())
  {
    std::vector<PalmDetection> candidates, rest;
    candidates.push_back(dets[0]);
    for (size_t i = 1; i < dets.size(); ++i)
      (iouOf(dets[0].box, dets[i].box) > iou ? candidates : rest).push_back(dets[i]);
    double wsum = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0, wx = 0, wy = 0, mx = 0, my = 0;
    for (const PalmDetection &c : candidates)
    {
      wsum += c.score;
      x0 += c.score * c.box.x;
      y0 += c.score * c.box.y;
      x1 += c.score * (c.box.x + c.box.width);
      y1 += c.score * (c.box.y + c.box.height);
      wx += c.score * c.wrist.x;
      wy += c.score * c.wrist.y;
      mx += c.score * c.middle.x;
      my += c.score * c.middle.y;
    }
    PalmDetection m;
    m.score = dets[0].score;
    if (wsum > 0)
    {
      m.box = cv::Rect2f((float)(x0 / wsum), (float)(y0 / wsum), (float)((x1 - x0) / wsum),
                         (float)((y1 - y0) / wsum));
      m.wrist = cv::Point2f((float)(wx / wsum), (float)(wy / wsum));
      m.middle = cv::Point2f((float)(mx / wsum), (float)(my / wsum));
    }
    else
      m = dets[0];
    out.push_back(m);
    dets = std::move(rest);
  }
  return out;
}

float uprightRotation(cv::Point2f from, cv::Point2f to)
{
  return normalizeRadians(kPi / 2 - std::atan2(-(to.y - from.y), to.x - from.x));
}

HandRect rectFromPalm(const cv::Rect2f &box, cv::Point2f wrist, cv::Point2f middle)
{
  const float r = uprightRotation(wrist, middle);
  const cv::Point2f centre(box.x + box.width / 2, box.y + box.height / 2);
  return {centre + rotate(cv::Point2f(0, -0.5f * box.height), r),
          2.6f * std::max(box.width, box.height), r};
}

HandRect rectFromLandmarks(const std::vector<cv::Point2f> &p)
{
  const int used[] = {0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18};
  const float r = uprightRotation(p[0], ((p[5] + p[13]) * 0.5f + p[9]) * 0.5f);

  float lox = std::numeric_limits<float>::max(), loy = lox;
  float hix = std::numeric_limits<float>::lowest(), hiy = hix;
  for (int i : used)
  {
    lox = std::min(lox, p[i].x);
    hix = std::max(hix, p[i].x);
    loy = std::min(loy, p[i].y);
    hiy = std::max(hiy, p[i].y);
  }
  const cv::Point2f ca((lox + hix) / 2, (loy + hiy) / 2);

  float qlx = std::numeric_limits<float>::max(), qly = qlx;
  float qhx = std::numeric_limits<float>::lowest(), qhy = qhx;
  for (int i : used)
  {
    const cv::Point2f q = rotate(p[i] - ca, -r);
    qlx = std::min(qlx, q.x);
    qhx = std::max(qhx, q.x);
    qly = std::min(qly, q.y);
    qhy = std::max(qhy, q.y);
  }
  const float w = qhx - qlx, h = qhy - qly;
  const cv::Point2f pc((qlx + qhx) / 2, (qly + qhy) / 2);
  return {rotate(pc, r) + ca + rotate(cv::Point2f(0, -0.1f * h), r), 2.0f * std::max(w, h), r};
}

cv::Matx23f cropToFrame(const HandRect &rect, int S)
{
  const float k = rect.side / S, c = std::cos(rect.rotation), s = std::sin(rect.rotation);
  const float half = rect.side / 2;
  return cv::Matx23f(k * c, -k * s, rect.centre.x - half * (c - s), k * s, k * c,
                     rect.centre.y - half * (s + c));
}

float squareIou(const HandRect &a, const HandRect &b)
{
  return iouOf(cv::Rect2f(a.centre.x - a.side / 2, a.centre.y - a.side / 2, a.side, a.side),
               cv::Rect2f(b.centre.x - b.side / 2, b.centre.y - b.side / 2, b.side, b.side));
}

std::vector<HandCandidate> chooseHands(const std::vector<HandCandidate> &tracked,
                                       const std::vector<HandCandidate> &detected, int max)
{
  std::vector<HandCandidate> kept;
  auto consider = [&](const HandCandidate &c)
  {
    if ((int)kept.size() >= max)
      return;
    for (const HandCandidate &k : kept)
      if (squareIou(k.rect, c.rect) > 0.5f)
        return;
    kept.push_back(c);
  };
  for (const HandCandidate &c : tracked)
    consider(c);
  for (const HandCandidate &c : detected)
    consider(c);
  return kept;
}

int handLabel(float handedness)
{
  return handedness > 0.5f ? 1 : 0;
}

// --- The kind ---

MediapipeHandKind::MediapipeHandKind(HandDescription d)
    : m_desc(std::move(d)),
      m_detector(
          "/cv/" + m_desc.name + "/detector", m_desc.name + ".detector", m_desc.detector.model,
          [this](cv::dnn::Net &net, const std::vector<std::string> &)
          {
            try
            {
              std::string why;
              const std::optional<ModelInput> in = readModelInput(net, m_desc.detector, true, why);
              if (!in)
              {
                m_detector_problem = why;
                return;
              }
              net.setInput(zeroBlob(*in));
              std::vector<cv::Mat> outs;
              if (!m_detector.forwardAll(net, outs))
              {
                m_detector_problem = "the test forward pass failed";
                return;
              }
              const std::vector<cv::Point2f> anchors = palmAnchors(in->size);
              const size_t N = anchors.size();
              auto isBoxes = [&](const cv::Mat &m)
              {
                return m.depth() == CV_32F && m.total() == N * 18 && m.dims >= 1 &&
                       m.size[m.dims - 1] == 18;
              };
              auto isScores = [&](const cv::Mat &m)
              { return m.depth() == CV_32F && m.total() == N; };
              int boxes = -1, scores = -1;
              if (outs.size() == 2)
              {
                if (isBoxes(outs[0]) && isScores(outs[1]))
                  boxes = 0, scores = 1;
                else if (isBoxes(outs[1]) && isScores(outs[0]))
                  boxes = 1, scores = 0;
              }
              if (boxes < 0)
              {
                m_detector_problem = "detector outputs are " + shapesStr(outs) +
                                     "; the mediapipe_hand decoder takes " + std::to_string(N) +
                                     "x18 and " + std::to_string(N) + "x1 (" + std::to_string(N) +
                                     " anchors)";
                return;
              }
              m_anchors = anchors;
              m_boxes_output = boxes;
              m_scores_output = scores;
              m_detector_input = *in;
              m_detector_problem.clear();
            }
            catch (const cv::Exception &e)
            {
              m_detector_problem = std::string("OpenCV: ") + e.what();
            }
          }),
      m_landmarks(
          "/cv/" + m_desc.name + "/landmarks", m_desc.name + ".landmarks", m_desc.landmarks.model,
          [this](cv::dnn::Net &net, const std::vector<std::string> &)
          {
            try
            {
              std::string why;
              const std::optional<ModelInput> in = readModelInput(net, m_desc.landmarks, true, why);
              if (!in)
              {
                m_landmarks_problem = why;
                return;
              }
              if (in->size.width != in->size.height)
              {
                m_landmarks_problem = "input is " + std::to_string(in->size.width) + "x" +
                                      std::to_string(in->size.height) + "; a hand crop is square";
                return;
              }
              net.setInput(zeroBlob(*in));
              std::vector<cv::Mat> outs;
              if (!m_landmarks.forwardAll(net, outs))
              {
                m_landmarks_problem = "the test forward pass failed";
                return;
              }
              const size_t P = m_desc.points.size();
              if (outs.size() < 3 || outs[0].depth() != CV_32F || outs[0].total() != 3 * P)
              {
                if (!outs.empty() && outs[0].depth() == CV_32F && outs[0].total() % 3 == 0)
                  m_landmarks_problem = "decoder.points has " + std::to_string(P) +
                                        " names; the landmark network gives " +
                                        std::to_string(outs[0].total() / 3) + " points";
                else
                  m_landmarks_problem = "landmark outputs are " + shapesStr(outs) +
                                        "; the mediapipe_hand decoder takes landmarks "
                                        "(3 x points), presence, handedness";
                return;
              }
              if (outs[1].depth() != CV_32F || outs[1].total() != 1 || outs[2].depth() != CV_32F ||
                  outs[2].total() != 1)
              {
                m_landmarks_problem = "landmark outputs are " + shapesStr(outs) +
                                      "; the second and third (presence, handedness) "
                                      "take one value each";
                return;
              }
              m_landmarks_input = *in;
              m_landmarks_problem.clear();
            }
            catch (const cv::Exception &e)
            {
              m_landmarks_problem = std::string("OpenCV: ") + e.what();
            }
          })
{
}

std::string MediapipeHandKind::problem() const
{
  if (!m_detector_problem.empty())
    return "detector: " + m_detector_problem;
  if (!m_landmarks_problem.empty())
    return "landmarks: " + m_landmarks_problem;
  return {};
}

PreparedFrame MediapipeHandKind::prepare(const cv::UMat &frame)
{
  PreparedFrame p;
  frame.copyTo(p.image);
  p.content = cv::Rect(0, 0, p.image.cols, p.image.rows);
  return p;
}

void MediapipeHandKind::reset()
{
  m_tracked.clear();
}

std::optional<PointSet> MediapipeHandKind::run(const PreparedFrame &frame, std::string &)
{
  const cv::Mat &image = frame.image;
  const cv::Point2f scale((float)image.cols, (float)image.rows);
  const int max = m_max_instances.load();

  // 1. The hands tracked from the last result.
  std::vector<HandCandidate> tracked;
  for (const TrackedHand &t : m_tracked)
  {
    std::vector<cv::Point2f> px(t.points.size());
    for (size_t k = 0; k < px.size(); ++k)
      px[k] = cv::Point2f(t.points[k].x * scale.x, t.points[k].y * scale.y);
    tracked.push_back({rectFromLandmarks(px), t.id});
  }
  std::vector<HandCandidate> kept = chooseHands(tracked, {}, max);

  // 2. The palm detector, while there is room.
  if ((int)kept.size() < max)
  {
    std::vector<HandCandidate> detected;
    bool ok = false;
    m_detector.tryRun(
        [&](cv::dnn::Net &net)
        {
          const cv::Size in = m_detector_input.size;
          const cv::Rect content = fitContent(m_desc.detector.pad, image.size(), in);
          const cv::Mat fitted = fitImage(image, m_desc.detector.pad, in);
          net.setInput(inputBlob(fitted, m_desc.detector, m_detector_input));
          std::vector<cv::Mat> outs;
          if (!m_detector.forwardAll(net, outs))
            return;
          cv::Mat keepBoxes, keepScores;
          const float *boxes = floats(outs[m_boxes_output], keepBoxes);
          const float *scores = floats(outs[m_scores_output], keepScores);
          const std::vector<PalmDetection> palms =
              weightedNms(decodePalms(boxes, scores, m_anchors, in, m_detect_score.load()), 0.3f);
          auto toFrame = [&](cv::Point2f p)
          {
            const cv::Point2f q = inputToImage(content, in, p);
            return cv::Point2f(q.x * scale.x, q.y * scale.y);
          };
          for (const PalmDetection &p : palms)
          {
            const cv::Point2f lo = toFrame(p.box.tl()), hi = toFrame(p.box.br());
            detected.push_back(
                {rectFromPalm(cv::Rect2f(lo, hi), toFrame(p.wrist), toFrame(p.middle)), -1});
          }
          ok = true;
        });
    if (!ok)
      return std::nullopt;
    kept = chooseHands(tracked, detected, max);
  }

  // 3. Landmarks for each kept hand.
  PointSet set;
  std::vector<TrackedHand> next;
  const size_t P = m_desc.points.size();
  const int S = m_landmarks_input.size.width;
  const int firstNewId = m_next_id;
  bool ran = false;
  bool failed = false;
  try
  {
    m_landmarks.tryRun(
        [&](cv::dnn::Net &net)
        {
          ran = true;
          for (const HandCandidate &c : kept)
          {
            const cv::Matx23f M = cropToFrame(c.rect, S);
            cv::Mat crop;
            cv::warpAffine(image, crop, M, cv::Size(S, S), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP,
                           cv::BORDER_CONSTANT, 0);
            net.setInput(inputBlob(crop, m_desc.landmarks, m_landmarks_input));
            std::vector<cv::Mat> outs;
            if (!m_landmarks.forwardAll(net, outs))
            {
              failed = true;
              return;
            }
            cv::Mat keepLm;
            const float *lm = floats(outs[0], keepLm);
            const float presence = outs[1].ptr<float>()[0];
            const float handedness = outs[2].ptr<float>()[0];
            if (presence < m_min_score.load())
              continue;

            TrackedHand hand;
            hand.id = c.id >= 0 ? c.id : m_next_id++;
            float lox = std::numeric_limits<float>::max(), loy = lox;
            float hix = std::numeric_limits<float>::lowest(), hiy = hix;
            for (size_t k = 0; k < P; ++k)
            {
              const float px = M(0, 0) * lm[3 * k] + M(0, 1) * lm[3 * k + 1] + M(0, 2);
              const float py = M(1, 0) * lm[3 * k] + M(1, 1) * lm[3 * k + 1] + M(1, 2);
              hand.points.emplace_back(px / scale.x, py / scale.y);
              set.x.push_back(px / scale.x);
              set.y.push_back(1.0f - py / scale.y);
              set.point_score.push_back(presence);
              lox = std::min(lox, px / scale.x);
              hix = std::max(hix, px / scale.x);
              loy = std::min(loy, 1.0f - py / scale.y);
              hiy = std::max(hiy, 1.0f - py / scale.y);
            }
            set.id.push_back(hand.id);
            set.score.push_back(presence);
            set.box.push_back(cv::Vec4f((lox + hix) / 2, (loy + hiy) / 2, hix - lox, hiy - loy));
            set.label.push_back(handLabel(handedness));
            next.push_back(std::move(hand));
          }
        });
  }
  catch (const cv::Exception &)
  {
    m_next_id = firstNewId; // the PointsModel prints it; no hand was reported
    throw;
  }
  if (!ran || failed)
  {
    m_next_id = firstNewId; // an id is spent only on a reported hand
    return std::nullopt;
  }
  m_tracked = std::move(next);
  return set;
}

std::vector<Parameter> MediapipeHandKind::parameters()
{
  const std::string p = "/cv/" + m_desc.name;
  return {param::Int(p + "/max_instances",
                     "The most hands of " + m_desc.name +
                         " to find: the palm detector runs only while fewer are tracked.",
                     m_max_instances, 1, 8),
          param::Float(p + "/min_score",
                       "A hand of " + m_desc.name +
                           " whose presence is under this is not reported and stops being "
                           "tracked.",
                       m_min_score, 0.0f, 1.0f),
          param::Float(p + "/detect_score",
                       "The palm detector's threshold for " + m_desc.name +
                           ": a palm scoring under this is not a new hand.",
                       m_detect_score, 0.0f, 1.0f)};
}

std::unique_ptr<PointsKind> makeMediapipeHand(const ModelFile &f, ModelProblem &p)
{
  std::optional<HandDescription> d = parseHandDescription(f, p.refused);
  if (!d || !networksPresent({d->detector.model, d->landmarks.model}, p))
    return nullptr;
  auto k = std::make_unique<MediapipeHandKind>(std::move(*d));
  if (!k->problem().empty())
  {
    p.refused = k->problem();
    return nullptr;
  }
  return k;
}
