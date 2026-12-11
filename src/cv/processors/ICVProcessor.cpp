#include "cv/processors/ICVProcessor.hpp"
#include <algorithm>
#include <iostream>
#include <opencv2/imgproc.hpp>

CvTexMap ICVProcessor::run(const cv::UMat& in, cv::UMat& out,
                           const std::set<std::string>& texturesInUse)
{
    CvTexMap textures;
    m_publish_in_use = &texturesInUse;
    m_publish_out = &textures;
    process(in, out);
    publishImpl("mask", out, true);
    m_publish_in_use = nullptr;
    m_publish_out = nullptr;
    return textures;
}

void ICVProcessor::publish(const std::string& name, const cv::UMat& img)
{
    publishImpl(name, img, false);
}

void ICVProcessor::publishImpl(const std::string& name, const cv::UMat& img, bool isMask)
{
    if (!m_publish_out || !m_publish_in_use || m_publish_in_use->count(name) == 0 || img.empty())
        return;
    bool refused = false;
    if (!isMask)
    {
        const auto names = texNames();
        refused = std::find(names.begin(), names.end(), name) == names.end();
    }
    if (img.type() != CV_8UC1 && img.type() != CV_8UC3) refused = true;
    if (refused)
    {
        if (m_publish_warned.insert(name).second)
            std::cerr << "\033[1;33m[" << getName() << "] tex \"" << name
                      << "\" refused: not declared in texNames() or not CV_8UC1/CV_8UC3\033[0m"
                      << std::endl;
        return;
    }
    cv::UMat fresh;
    img.copyTo(fresh);
    (*m_publish_out)[name] = std::move(fresh);
}

std::vector<StatLayer> ICVProcessor::colorLayers(const cv::UMat& bgr, int color_mode)
{
    if (bgr.empty()) return {};

    cv::UMat gray, color;
    cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    if (color_mode == 1)      cv::cvtColor(bgr, color, cv::COLOR_BGR2HLS_FULL);
    else if (color_mode == 2) cv::cvtColor(bgr, color, cv::COLOR_BGR2Lab);
    else                      color = bgr;

    std::vector<cv::UMat> channels;
    cv::split(color, channels);
    const char* names = color_mode == 1 ? "hls" : color_mode == 2 ? "lab" : "bgr";

    std::vector<StatLayer> layers;
    for (size_t c = 0; c < channels.size(); ++c)
        layers.push_back({std::string(1, names[c]), channels[c], {}});

    appendFocusLayers(gray, layers);
    return layers;
}

void ICVProcessor::appendFocusLayers(const cv::UMat& gray, std::vector<StatLayer>& layers)
{
    // Tenengrad: squared gradient magnitude. ksize 3 with scale 1/8 is a per-pixel derivative.
    cv::UMat gx, gy, energy;
    cv::Sobel(gray, gx, CV_32F, 1, 0, 3, 1.0 / 8);
    cv::Sobel(gray, gy, CV_32F, 0, 1, 3, 1.0 / 8);
    cv::multiply(gx, gx, gx);
    cv::multiply(gy, gy, gy);
    cv::add(gx, gy, energy);

    layers.push_back({"edge_strength", energy, {}});
    layers.push_back({"intensity", gray, {}});
}
