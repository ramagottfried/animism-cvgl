#include <opencv2/opencv.hpp>
#include <opencv2/ximgproc/segmentation.hpp>
#include <iostream>

using namespace cv;
using namespace cv::ximgproc::segmentation;
using namespace std;

int main() {
    Mat img = Mat::zeros(100, 100, CV_8UC3);
    auto segmenter = createGraphSegmentation(0.5, 200, 50);
    Mat segments;
    segmenter->processImage(img, segments);
    cout << "Segments map size: " << segments.size() << " type: " << segments.type() << " depth: " << segments.depth() << endl;
    return 0;
}
