#include "cv/models/ModelInput.hpp"
#include <algorithm>
#include <opencv2/core/check.hpp>
#include <opencv2/imgproc.hpp>

std::optional<ModelInput> readModelInput(cv::dnn::Net &net, const ModelDescription &d,
                                         std::string &why)
{
  cv::Ptr<cv::dnn::Graph> graph = net.getMainGraph();
  if (!graph || graph->inputs().size() != 1)
  {
    why = "has " + std::to_string(graph ? graph->inputs().size() : 0) +
          " inputs; a described model takes one";
    return std::nullopt;
  }
  const cv::dnn::ArgData &a = net.argData(graph->inputs()[0]);
  const cv::MatShape &s = a.shape;

  ModelInput in;
  int H = 0, W = 0;
  if (s.size() == 4 && (s[0] == 1 || s[0] < 0) && s[1] == 3)
  {
    H = s[2];
    W = s[3];
  }
  else if (s.size() == 4 && (s[0] == 1 || s[0] < 0) && s[3] == 3)
  {
    if (d.kind == ModelDescription::Kind::Image)
    {
      why = "input is NHWC " + shapeStr(s) + "; an image model takes NCHW";
      return std::nullopt;
    }
    in.nhwc = true;
    H = s[1];
    W = s[2];
  }
  else
  {
    why = "input is " + shapeStr(s) + "; a described model takes 1x3xHxW or 1xHxWx3";
    return std::nullopt;
  }

  if (H > 0 && W > 0)
  {
    if (d.size)
    {
      why = "\"size\" is given, but the network's input is fixed at " + std::to_string(W) + "x" +
            std::to_string(H);
      return std::nullopt;
    }
    in.size = cv::Size(W, H);
  }
  else
  {
    if (!d.size)
    {
      why = "input " + shapeStr(s) +
            " has no fixed size; the description needs \"size\": [width, height]";
      return std::nullopt;
    }
    if ((W > 0 && W != d.size->width) || (H > 0 && H != d.size->height))
    {
      why = "\"size\" " + std::to_string(d.size->width) + "x" + std::to_string(d.size->height) +
            " does not fit the network's input " + shapeStr(s);
      return std::nullopt;
    }
    in.size = *d.size;
  }

  const int depth = a.type < 0 ? -1 : CV_MAT_DEPTH(a.type);
  if (depth != CV_32F && depth != CV_32S)
  {
    why = "input type is " + (a.type < 0 ? std::string("?") : cv::typeToString(a.type)) +
          "; CV_32F and CV_32S are handled";
    return std::nullopt;
  }
  in.depth = depth;
  return in;
}

cv::Rect fitContent(bool pad, cv::Size image, cv::Size net)
{
  if (!pad || image.width <= 0 || image.height <= 0)
    return cv::Rect(0, 0, net.width, net.height);
  // s = min(net.w / image.w, net.h / image.h), kept in integers so an exact fit is exact.
  int w, h;
  if ((long long)net.width * image.height <= (long long)net.height * image.width)
  {
    w = net.width;
    h = (int)((long long)image.height * net.width / image.width);
  }
  else
  {
    h = net.height;
    w = (int)((long long)image.width * net.height / image.height);
  }
  w = std::max(1, w);
  h = std::max(1, h);
  return cv::Rect((net.width - w) / 2, (net.height - h) / 2, w, h);
}

cv::Mat fitImage(cv::InputArray image, bool pad, cv::Size net)
{
  const cv::Rect content = fitContent(pad, image.size(), net);
  cv::Mat fitted = cv::Mat::zeros(net, CV_8UC3);
  cv::Mat dst = fitted(content);
  const bool shrink = (long long)content.width * content.height <
                      (long long)image.size().width * image.size().height;
  cv::resize(image, dst, content.size(), 0, 0, shrink ? cv::INTER_AREA : cv::INTER_LINEAR);
  return fitted;
}

cv::Mat inputBlob(const cv::Mat &fitted, const ModelDescription &d, const ModelInput &in)
{
  cv::dnn::Image2BlobParams p = imageBlobParams(d, in.size);
  if (in.nhwc)
    p.datalayout = cv::DNN_LAYOUT_NHWC;
  cv::Mat blob = cv::dnn::blobFromImageWithParams(fitted, p);
  if (in.depth == CV_32S)
  {
    cv::Mat as_int;
    blob.convertTo(as_int, CV_32S);
    return as_int;
  }
  return blob;
}

cv::Mat zeroBlob(const ModelInput &in)
{
  const int dims[4] = {1, in.nhwc ? in.size.height : 3, in.nhwc ? in.size.width : in.size.height,
                       in.nhwc ? 3 : in.size.width};
  return cv::Mat(4, dims, in.depth, cv::Scalar(0));
}

cv::Point2f inputToImage(const cv::Rect &content, cv::Size net, cv::Point2f p)
{
  return cv::Point2f((p.x * net.width - content.x) / content.width,
                     (p.y * net.height - content.y) / content.height);
}

cv::Rect outputContent(const cv::Rect &content, cv::Size net, cv::Size out)
{
  const double sx = (double)out.width / net.width, sy = (double)out.height / net.height;
  const cv::Rect r(cvRound(content.x * sx), cvRound(content.y * sy), cvRound(content.width * sx),
                   cvRound(content.height * sy));
  return r & cv::Rect(0, 0, out.width, out.height);
}
