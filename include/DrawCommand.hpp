#pragma once

#include "cvglRenderer.hpp" // For DrawingStyle enum
#include "opencv2/core.hpp" // For cv::Point2f
#include <string>
#include <vector>
#include <optional>

// A simple C++ struct to hold a fully parsed command from Lua.
struct DrawCommand {
    std::string command;
    std::string name;

    // Use std::optional for parameters that may or may not exist.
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
