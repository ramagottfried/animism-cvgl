#pragma once

#include "gl/Renderer.hpp"
#include "opencv2/core.hpp"
#include <string>
#include <vector>
#include <optional>

struct DrawCommand {
    std::string command;
    std::string name;

    std::optional<DrawingStyle> style;
    std::optional<std::vector<float>> color;
    std::optional<bool> enabled;
    std::optional<bool> is_static;
    std::optional<int> order;
    std::optional<std::vector<cv::Point2f>> points;
    std::optional<float> width;
    std::optional<int> resolution; // for bezier
    std::optional<bool> closed;
};
