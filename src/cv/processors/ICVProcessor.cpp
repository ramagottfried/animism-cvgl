#include "cv/processors/ICVProcessor.hpp"
#include <iostream>
#include <opencv2/imgproc.hpp>

using namespace cv;
using namespace std;

// This replaces the old generic "getStatsTemplate" logic
void ICVProcessor::measureStats(AnalysisData& data, const std::vector<cv::UMat>& layers, const std::vector<std::string>& names)
{
    if (layers.empty() || layers.size() != names.size()) {
        std::cerr << "ICVProcessor::measureStats: Layer mismatch or empty." << std::endl;
        return;
    }

    size_t num_contours = data.ncontours;
    data.layer_names = names; // Always populate names
    
    if (num_contours == 0) return;

    data.pix_channel_stats.assign(num_contours, std::vector<PixStats>(layers.size()));

    // Map the UMats to Mats once for pixel access
    std::vector<cv::Mat> layer_mats;
    layer_mats.reserve(layers.size());
    for(const auto& um : layers) {
        layer_mats.push_back(um.getMat(cv::ACCESS_READ));
    }

    // Parallelize per contour? Or iterate ROI?
    // Following old logic: iterate ROI of each contour.
    
    // We iterate contours, which is generally efficient enough unless we have huge single blobs.
    // The previous implementation iterated ROI and checked mask for every pixel.
    
    // Let's iterate over contours for clarity and direct access via points if possible?
    // Actually, the old implementation used `cv::Rect roi = boundRect` and checked mask. 
    // We don't have the mask here readily available unless passed.
    // Wait, `AnalysisData` stores `contours`.
    
    // BUT: accessing pixels by Point in contour is sparse. We need the filled body.
    // We typically used `drawContours` to a mask or used the bounding box with `pointPolygonTest` (slow).
    // The old implementation passed `mask` and `roi` to `getStatsTemplate`.
    
    // CRITICAL: We need the mask for stats!
    // The old `getStats` took `mask` and `roi` as arguments.
    // Here we only have `AnalysisData` which has vector<Point> contours.
    // We MUST regenerate the mask for each contour or one big mask?
    // Efficient approach:
    // 1. Draw all contours to a single mask ID map?
    // 2. Or draw each contour to a small ROI mask.
    
    // To match previous behavior and correctness:
    // We need to iterate pixels *inside* the contour.
    
    // Let's adopt the strategy:
    // For each contour:
    //   1. Get bounding rect.
    //   2. Create small mask for this contour in the ROI.
    //   3. Iterate ROI in source layers, check mask.
    //   4. Accumulate stats.
    
    for (size_t i = 0; i < num_contours; ++i) {
        const auto& contour = data.contours[data.contour_idx[i]]; // Use actual tracked contour
        if (contour.empty()) continue;
        
        cv::Rect roi = cv::boundingRect(contour);
        
        // Ensure ROI is within image bounds
        // We assume layers[0] size determines image size
        cv::Size imgSize = layer_mats[0].size();
        roi &= cv::Rect(0, 0, imgSize.width, imgSize.height);
        
        if (roi.area() == 0) continue;

        // Create mask for this specific contour
        cv::Mat mask = cv::Mat::zeros(roi.size(), CV_8UC1);
        std::vector<cv::Point> shifted_contour = contour;
        cv::Point offset(-roi.x, -roi.y);
        for(auto& pt : shifted_contour) pt += offset;
        
        std::vector<std::vector<cv::Point>> c_list = { shifted_contour };
        cv::drawContours(mask, c_list, 0, cv::Scalar(255), cv::FILLED);

        // Access layer pointers
        std::vector<const void*> ptrs(layers.size());
        
        // Accumulate stats
        // Initialize stats for this contour
        for(size_t l=0; l<layers.size(); ++l) {
            data.pix_channel_stats[i][l] = PixStats(); // Reset
            // We need to know type. UMat/Mat usually CV_8U or CV_32F.
            // We'll handle types dynamically or assume float for simplicity (convert?)
            // Or use template dispatch?
            // Since this is runtime polymorphic, let's check depth.
        }

        int n_pixels = 0;
        
        for (int r = 0; r < roi.height; ++r) {
            const uchar* m_ptr = mask.ptr<uchar>(r);
            
            for (int c = 0; c < roi.width; ++c) {
                if (m_ptr[c]) {
                    n_pixels++;
                    
                    // Sample all layers
                    for(size_t l=0; l<layers.size(); ++l) {
                        double val = 0;
                        int depth = layer_mats[l].depth();
                        
                        // Handle common types
                        if (depth == CV_8U) {
                            val = (double)layer_mats[l].at<uchar>(roi.y + r, roi.x + c);
                        } else if (depth == CV_32F) {
                            val = (double)layer_mats[l].at<float>(roi.y + r, roi.x + c);
                        } else if (depth == CV_8S) {
                             val = (double)layer_mats[l].at<char>(roi.y + r, roi.x + c);
                        }
                        
                        auto& s = data.pix_channel_stats[i][l];
                        if (val < s.min) s.min = val;
                        if (val > s.max) s.max = val;
                        s.sum += val;
                        s.dev_sum += val*val; // for variance later (E[x^2] - (E[x])^2)
                    }
                }
            }
        }
        
        if (n_pixels > 0) {
            for(size_t l=0; l<layers.size(); ++l) {
                auto& s = data.pix_channel_stats[i][l];
                s.mean = s.sum / n_pixels;
                double mean_sq = s.dev_sum / n_pixels;
                s.variance = mean_sq - (s.mean * s.mean);
                if(s.variance < 0) s.variance = 0; // Floating point drift
            }
        }
    }
}
