#include "cv/processors/ProcessorImageModel.hpp"
#include "cv/models/ModelInput.hpp"
#include <iostream>
#include <opencv2/core/check.hpp>
#include <opencv2/imgproc.hpp>

namespace
{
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

std::optional<ImageDescription> parseImageDescription(const ModelFile &f, std::string &error)
{
  ImageDescription d;
  d.name = f.name;
  if (!parseNetworkBlock(f.json, "", true, {"decoder"}, f, d.net, error))
    return std::nullopt;
  const nlohmann::json &dec = f.json["decoder"];
  if (!checkDecoderKeys(dec, {"channel"}, error))
    return std::nullopt;
  if (!dec["channel"].is_number_integer() || dec["channel"].get<long long>() < 0)
  {
    error = "\"decoder.channel\" must be an integer >= 0";
    return std::nullopt;
  }
  d.channel = dec["channel"].get<int>();
  return d;
}

ProcessorImageModel::ProcessorImageModel(ImageDescription d)
    : m_desc(std::move(d)),
      m_runner("/cv/" + m_desc.name, m_desc.name, m_desc.net.model,
               [this](cv::dnn::Net &net, const std::vector<std::string> &)
               {
                 try
                 {
                   std::string why;
                   const std::optional<ModelInput> in = readModelInput(net, m_desc.net, false, why);
                   if (!in)
                   {
                     m_problem = why;
                     return;
                   }
                   net.setInput(zeroBlob(*in));
                   cv::Mat out;
                   if (!m_runner.forward(net, "", out))
                   {
                     m_problem = "the test forward pass failed";
                     return;
                   }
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
                   m_input = *in;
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
        const cv::Mat fitted = fitImage(input, m_desc.net.pad, m_input.size);
        net.setInput(inputBlob(fitted, m_desc.net, m_input));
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
        if (m_desc.net.pad)
          plane = plane(outputContent(fitContent(true, input.size(), m_input.size), m_input.size,
                                      cv::Size(W, H)));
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

std::unique_ptr<ICVProcessor> makeImageModel(const ModelFile &f, ModelProblem &p)
{
  std::optional<ImageDescription> d = parseImageDescription(f, p.refused);
  if (!d || !networksPresent({d->net.model}, p))
    return nullptr;
  auto proc = std::make_unique<ProcessorImageModel>(std::move(*d));
  if (!proc->problem().empty())
  {
    p.refused = proc->problem();
    return nullptr;
  }
  return proc;
}
