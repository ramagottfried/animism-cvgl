#include "cv/processors/ProcessorImageModel.hpp"
#include <iostream>
#include <opencv2/core/check.hpp>
#include <opencv2/imgproc.hpp>
#include <sstream>

namespace
{
std::string shapeStr(const cv::MatShape &s)
{
  std::ostringstream o;
  for (size_t i = 0; i < s.size(); ++i)
    o << (i ? "x" : "") << s[i];
  return o.str();
}

std::string matShapeStr(const cv::Mat &m)
{
  std::ostringstream o;
  for (int i = 0; i < m.dims; ++i)
    o << (i ? "x" : "") << m.size[i];
  return o.str();
}

// 1xCxHxW float, else why not.
bool outputFits(const cv::Mat &out, std::string &why)
{
  if (out.dims == 4 && out.size[0] == 1 && out.size[2] > 0 && out.size[3] > 0 &&
      out.depth() == CV_32F)
    return true;
  why = "output is " + matShapeStr(out) + "; an image decoder takes 1xCxHxW float";
  return false;
}
} // namespace

ProcessorImageModel::ProcessorImageModel(ModelDescription d)
    : m_desc(std::move(d)),
      m_runner("/cv/" + m_desc.name, m_desc.name, m_desc.model,
               [this](cv::dnn::Net &net, const std::vector<std::string> &)
               {
                 try
                 {
                   cv::Ptr<cv::dnn::Graph> graph = net.getMainGraph();
                   if (!graph || graph->inputs().size() != 1)
                   {
                     m_problem = "has " + std::to_string(graph ? graph->inputs().size() : 0) +
                                 " inputs; an image model takes one";
                     return;
                   }
                   const cv::dnn::ArgData &a = net.argData(graph->inputs()[0]);
                   const cv::MatShape &s = a.shape;
                   if (!(s.size() == 4 && s[0] == 1 && s[1] == 3 && s[2] > 0 && s[3] > 0))
                   {
                     const bool nhwc = s.size() == 4 && s[3] == 3;
                     bool unsized = false;
                     for (size_t i = 0; i < s.size(); ++i)
                       if (s[i] <= 0)
                         unsized = true;
                     if (nhwc)
                       m_problem = "input is NHWC " + shapeStr(s) + "; not handled yet";
                     else if (unsized)
                       m_problem = "input " + shapeStr(s) + " has no fixed size";
                     else
                       m_problem = "input is " + shapeStr(s) + "; an image model takes 1x3xHxW";
                     return;
                   }
                   if (CV_MAT_DEPTH(a.type) != CV_32F)
                   {
                     m_problem = "input type is " +
                                 (a.type < 0 ? std::string("?") : cv::typeToString(a.type)) +
                                 "; only CV_32F is handled";
                     return;
                   }
                   const int H = s[2], W = s[3];

                   const int dims[4] = {1, 3, H, W};
                   cv::Mat zero(4, dims, CV_32F, cv::Scalar(0));
                   net.setInput(zero);
                   cv::Mat out;
                   if (!m_runner.forward(net, "", out))
                   {
                     m_problem = "the test forward pass failed";
                     return;
                   }
                   std::string why;
                   if (!outputFits(out, why))
                   {
                     m_problem = why;
                     return;
                   }
                   if (m_desc.channel >= out.size[1])
                   {
                     m_problem = "decoder.channel " + std::to_string(m_desc.channel) +
                                 ", but the output has " + std::to_string(out.size[1]) +
                                 " channels";
                     return;
                   }
                   m_blob = imageBlobParams(m_desc, cv::Size(W, H));
                   m_problem.clear();
                 }
                 catch (const cv::Exception &e)
                 {
                   m_problem = std::string("OpenCV: ") + e.what();
                 }
               })
{
}

void ProcessorImageModel::process(const cv::UMat &input, cv::UMat &output)
{
  m_runner.tryRun(
      [&](cv::dnn::Net &net)
      {
        if (!m_problem.empty())
          return;
        // At most once a second.
        auto warn = [&](const std::string &what)
        {
          const auto now = std::chrono::steady_clock::now();
          if (now - m_last_warn >= std::chrono::seconds(1))
          {
            std::cerr << "\033[1;33m[" << m_desc.name << "] " << what << "\033[0m" << std::endl;
            m_last_warn = now;
          }
        };
        if (input.type() != CV_8UC3)
        {
          warn("input is not an 8-bit BGR image");
          return;
        }
        cv::Mat blob = cv::dnn::blobFromImageWithParams(input, m_blob);
        net.setInput(blob);
        cv::Mat out;
        if (!m_runner.forward(net, "", out))
          return;
        std::string why;
        if (!outputFits(out, why))
        {
          warn(why);
          return;
        }
        if (m_desc.channel >= out.size[1])
        {
          warn("decoder.channel " + std::to_string(m_desc.channel) + ", but the output has " +
               std::to_string(out.size[1]) + " channels");
          return;
        }
        const int H = out.size[2], W = out.size[3];
        cv::Mat plane(H, W, CV_32F, out.ptr<float>() + (size_t)m_desc.channel * H * W);
        cv::Mat plane8;
        plane.convertTo(plane8, CV_8U, 255.0); // saturates
        cv::resize(plane8, m_mask, input.size(), 0, 0, cv::INTER_LINEAR);
        cv::threshold(m_mask, m_threshold_output, m_threshold.load(), 255, cv::THRESH_BINARY);
        output = m_threshold_output;
        publish("display", m_mask);
      });
}

ICVProcessor::AnalysisInput ProcessorImageModel::analysisInput()
{
  if (m_threshold_output.empty())
    return {};
  return {std::move(m_threshold_output), [layer = std::move(m_mask), n = m_desc.name](int)
          { return std::vector<StatLayer>{{n, layer, {}}}; }};
}
