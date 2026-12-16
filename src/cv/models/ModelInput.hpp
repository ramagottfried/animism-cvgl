#pragma once

#include "cv/models/ModelDescription.hpp"
#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <optional>
#include <sstream>
#include <string>

// The network input a description feeds, read from the loaded network (R7, R9).
struct ModelInput
{
  cv::Size size;      // W x H fed
  bool nhwc = false;  // layout 1xHxWx3 (else 1x3xHxW)
  int depth = CV_32F; // CV_32F or CV_32S
};

inline std::string shapeStr(const cv::MatShape &s)
{
  std::ostringstream o;
  for (size_t i = 0; i < s.size(); ++i)
    o << (i ? "x" : "") << s[i];
  return o.str();
}

inline std::string matShapeStr(const cv::Mat &m)
{
  std::ostringstream o;
  for (int i = 0; i < m.dims; ++i)
    o << (i ? "x" : "") << m.size[i];
  return o.str();
}

// Checks the network's one input against its block. nullopt + `why` on a refusal. An NHWC input
// is refused (as "an image model takes NCHW") unless nhwcAllowed.
std::optional<ModelInput> readModelInput(cv::dnn::Net &net, const NetworkBlock &b, bool nhwcAllowed,
                                         std::string &why);
// Where an image of size `image` lands in an input of size `net`. stretch: the whole input. pad:
// scaled by s = min(net.w / image.w, net.h / image.h) to (int(image.w * s), int(image.h * s)),
// each at least 1, centred at ((net.w - w) / 2, (net.h - h) / 2) (integer division).
cv::Rect fitContent(bool pad, cv::Size image, cv::Size net);
// `image` (8UC3, Mat or UMat) resized into fitContent's rect of a net-sized 8UC3 cv::Mat, the rest
// 0. INTER_AREA when the rect's area is smaller than the image's, else INTER_LINEAR.
cv::Mat fitImage(cv::InputArray image, bool pad, cv::Size net);
// The blob for a fitted image: blobFromImageWithParams(fitted, imageBlobParams(b, in.size)) with
// datalayout cv::DNN_LAYOUT_NHWC when in.nhwc, then convertTo CV_32S (rounding) when in.depth is.
cv::Mat inputBlob(const cv::Mat &fitted, const NetworkBlock &b, const ModelInput &in);
// A zero blob of the input's shape and depth, for the boot forward pass.
cv::Mat zeroBlob(const ModelInput &in);
// A position in 0-1 of the network input back to 0-1 of the image (y down): undoes fitContent.
// One in the padding lies outside 0-1; it is not clamped.
cv::Point2f inputToImage(const cv::Rect &content, cv::Size net, cv::Point2f p);
// fitContent's rect scaled from the input's size to an output map's size (cvRound each of x, y,
// w, h), clipped to the map: the part of an image model's output that is the image.
cv::Rect outputContent(const cv::Rect &content, cv::Size net, cv::Size out);
