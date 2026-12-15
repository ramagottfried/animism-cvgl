#include "cv/processors/ProcessorTextureSynthesis.hpp"
#include <iostream>
#include <opencv2/imgproc.hpp>

using namespace cv;
using namespace cv::dnn;
using namespace std;

ProcessorTextureSynthesis::ProcessorTextureSynthesis()
    : m_runner("/cv/texturesynthesis", "TextureSynthesis", "models/mobilenet_v3_features.onnx",
               [this](cv::dnn::Net &, const std::vector<std::string> &outputs)
               {
                 std::cout << "Outputs (" << outputs.size() << "): ";
                 for (size_t i = 0; i < outputs.size(); ++i)
                   std::cout << outputs[i] << std::endl;
                 std::cout << std::endl;

                 m_layer_index = 0;
                 if (!outputs.empty())
                 {
                   m_layer_name = outputs[0];
                 }
               })
{
}

void ProcessorTextureSynthesis::reset()
{
}

void ProcessorTextureSynthesis::process(const UMat &input, UMat &output)
{
  m_runner.tryRun(
      [&](cv::dnn::Net &net)
      {
        if (input.empty())
        {
          std::cerr << "\033[1;33m[ONNX] Input is empty\033[0m" << std::endl;
          return;
        }

        // Preprocessing
        int w = m_input_width;
        int h = m_input_height;

        // Resize to model input size
        cv::UMat resized_input;
        cv::resize(input, resized_input, Size(w, h));

        // Create Blob (NCHW)
        // Scaled 1/255 to 0-1.
        Mat blob =
            blobFromImage(resized_input, 1.0 / 255.0, Size(w, h), Scalar(0, 0, 0), false, false);

        net.setInput(blob);

        // Forward Pass
        Mat resultBlob;
        if (!m_runner.forward(net, m_layer_name, resultBlob))
          return;

        // Post Processing: Convert Blob back to UMat
        if (resultBlob.empty())
        {
          std::cerr << "\033[1;33m[ONNX] Empty result blob\033[0m" << std::endl;
          return;
        }

        // Check dimensions
        // NCHW: [1, Channels, Height, Width]
        if (resultBlob.dims != 4)
        {
          // Not a standard 4D blob - skip
          return;
        }

        int channels = resultBlob.size[1];
        int outH = resultBlob.size[2];
        int outW = resultBlob.size[3];

        // Validate
        if (channels <= 0 || outH <= 0 || outW <= 0)
        {
          return;
        }

        try
        {
          // Reshape to [C, H, W]
          Mat blob3d = resultBlob.reshape(1, {channels, outH, outW});

          int ch = m_channel.load();
          int mode = m_combine_mode.load();

          Mat out_f; // CV_32F output

          if (ch >= 0 && ch < channels)
          {
            // Single channel mode
            out_f = Mat(outH, outW, CV_32F, blob3d.ptr<float>(ch)).clone();
          }
          else
          {
            // Combined mode
            if (mode == 2)
            {
              // Argmax: which channel fires strongest per pixel
              Mat argmax_map = Mat::zeros(outH, outW, CV_32S);
              Mat max_val = Mat(outH, outW, CV_32F, blob3d.ptr<float>(0)).clone();

              for (int c = 1; c < channels; c++)
              {
                Mat channel_slice(outH, outW, CV_32F, blob3d.ptr<float>(c));
                for (int y = 0; y < outH; y++)
                {
                  float *max_ptr = max_val.ptr<float>(y);
                  int *arg_ptr = argmax_map.ptr<int>(y);
                  const float *ch_ptr = channel_slice.ptr<float>(y);
                  for (int x = 0; x < outW; x++)
                  {
                    if (ch_ptr[x] > max_ptr[x])
                    {
                      max_ptr[x] = ch_ptr[x];
                      arg_ptr[x] = c;
                    }
                  }
                }
              }
              // Normalize argmax to 0-1 range
              argmax_map.convertTo(out_f, CV_32F, 1.0 / std::max(1, channels - 1));
            }
            else if (mode == 1)
            {
              // Mean across channels
              out_f = Mat::zeros(outH, outW, CV_32F);
              for (int c = 0; c < channels; c++)
              {
                Mat channel_slice(outH, outW, CV_32F, blob3d.ptr<float>(c));
                out_f += channel_slice;
              }
              out_f /= (float)channels;
            }
            else
            {
              // Max across channels
              out_f = Mat::zeros(outH, outW, CV_32F);
              for (int c = 0; c < channels; c++)
              {
                Mat channel_slice(outH, outW, CV_32F, blob3d.ptr<float>(c));
                cv::max(out_f, channel_slice, out_f);
              }
            }
          }

          // Spatial blur
          float blur_s = m_blur_sigma.load();
          if (blur_s > 0.5f)
          {
            int ksize = (int)(blur_s * 6) | 1;
            cv::GaussianBlur(out_f, out_f, cv::Size(ksize, ksize), blur_s, blur_s);
          }

          // Normalize to 0-255
          double minVal, maxVal;
          cv::minMaxLoc(out_f, &minVal, &maxVal);

          Mat out8u;
          if (maxVal - minVal > 1e-6)
          {
            double scale = 255.0 / (maxVal - minVal);
            out_f.convertTo(out8u, CV_8U, scale, -minVal * scale);
          }
          else
          {
            out_f.convertTo(out8u, CV_8U, 255.0);
          }

          // Apply histogram equalization for auto-contrast boost
          cv::equalizeHist(out8u, out8u);

          // Apply output scale as a contrast boost
          if (m_output_scale != 1.0f)
          {
            out8u.convertTo(out8u, CV_8U, m_output_scale.load());
          }

          // Resize to input dimensions for display AND contour compatibility
          cv::resize(out8u, out8u, cv::Size(m_input_width, m_input_height), 0, 0, cv::INTER_LINEAR);

          out8u.copyTo(m_display_output);
          m_display_output.copyTo(m_last_output);

          // Threshold for Contour Detection
          int thresh = m_threshold.load();
          if (thresh > 0)
          {
            cv::threshold(m_display_output, m_threshold_output, thresh, 255, cv::THRESH_BINARY);
          }
          else
          {
            m_display_output.copyTo(m_threshold_output);
          }
          output = m_threshold_output;
          publish("display", m_display_output);
        }
        catch (const cv::Exception &e)
        {
          std::cerr << "\033[1;33m[TextureSynthesis] Layer output error: " << e.what() << "\033[0m"
                    << std::endl;
        }
      });
}

ICVProcessor::AnalysisInput ProcessorTextureSynthesis::analysisInput()
{
  if (m_threshold_output.empty())
    return {};

  cv::UMat threshold_clone = m_threshold_output.clone();

  return {threshold_clone, [threshold_clone](int)
          { return std::vector<StatLayer>{{"synthesis_thresh", threshold_clone, {}}}; }};
}
