#include <opencv2/opencv.hpp>
#include <opencv2/ximgproc/segmentation.hpp>
#include <iostream>

int main() {
    auto seg = cv::ximgproc::segmentation::createGraphSegmentation();
    std::cout << "Success!" << std::endl;
    return 0;
}
