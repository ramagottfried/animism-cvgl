#include "cv/processors/ICVProcessor.hpp"
#include <iostream>
#include <opencv2/imgproc.hpp>
#include "cvglConvexHull.hpp"
#include "cvglTheadPool.hpp"
#include "cvglHelperFunctions.hpp"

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

void ICVProcessor::computeFeatureLayers(cv::UMat& color_src, int color_mode, std::vector<cv::UMat>& out_layers, std::vector<std::string>& out_names)
{
    if (color_src.empty()) return;

    // 1. Perform deferred color conversion (in-place if safely movable, but here we modify the ref)
    if (color_mode == 1) cv::cvtColor(color_src, color_src, cv::COLOR_BGR2HLS_FULL);
    else if (color_mode == 2) cv::cvtColor(color_src, color_src, cv::COLOR_BGR2Lab);

    // 2. Compute deferred Sobel
    cv::UMat sob_async;
    cv::UMat gray_for_sob;
    if (color_src.channels() == 3) cv::cvtColor(color_src, gray_for_sob, cv::COLOR_RGB2GRAY);
    else gray_for_sob = color_src;
    
    cv::Sobel(gray_for_sob, sob_async, CV_32F, 1, 1);

    // 3. Populate Layers
    std::vector<cv::UMat> channels;
    cv::split(color_src, channels);

    for(const auto& c : channels) out_layers.push_back(c);
    out_layers.push_back(sob_async);

    // 4. Populate Names
    if (color_mode == 0)      out_names = {"b", "g", "r"};
    else if (color_mode == 1) out_names = {"h", "l", "s"};
    else                      out_names = {"l", "a", "b"};
    
    out_names.push_back("sobel");
}

AnalysisData ICVProcessor::analyzeContour(
    cv::UMat threshold_img,
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only)
{
    AnalysisData data;
    data.frame_time = timestamp;

    if (threshold_img.empty()) return data;

    // Extract contours from threshold image
    cv::findContours(threshold_img, data.contours, data.hierarchy, cv::RETR_CCOMP,
                     cv::CHAIN_APPROX_SIMPLE);

    data.halfW = threshold_img.cols / 2.0f;
    data.halfH = threshold_img.rows / 2.0f;

    // --- Fast loop for essential geometry ---
    for (size_t i = 0; i < data.contours.size(); i++)
    {
        double area = cv::contourArea(data.contours[i]) / (double)(threshold_img.rows * threshold_img.cols);
        
        // Filter based on criteria
        if ((area < minsize) || (area > maxsize) ||
            ((parents_only && (data.hierarchy[i][3] != -1))))
            continue;

        data.contour_idx.emplace_back(i);

        cv::Mat hullP, hullI;
        cv::RotatedRect minRect;
        std::vector<cv::Vec4i> defects;

        cvgl::minAreaRectHull(data.contours[i], minRect, hullP, hullI);

        size_t hullI_size = hullI.total();
        if (hullI_size > 3)
            cvgl::convexityDefects(data.contours[i], hullI, defects);

        data.hullP_vec.emplace_back(hullP);
        data.hullI_vec.emplace_back(hullI);
        data.defects_vec.emplace_back(defects);
        data.minRect_vec.emplace_back(minRect);
    }

    data.initSizeFromIdx();

    // Zero-init is now handled in initSizeFromIdx()

    return data;
}

void ICVProcessor::setThreadPools(ThreadPool* main_pool, ThreadPool* contour_pool)
{
    m_main_pool = main_pool;
    m_contour_pool = contour_pool;
    m_id_used.resize(m_maxIDs, 0); // Initialize ID vector
}

void ICVProcessor::resetTracking()
{
    std::lock_guard<std::mutex> lock(m_track_lock);
    m_prev_data = AnalysisData(); // Reset history
    std::fill(m_id_used.begin(), m_id_used.end(), 0); // Reset IDs
}

void ICVProcessor::analysisThread(AnalysisData& data)
{
    // Need prev data for tracking
    AnalysisData prev_data_local;
    vector<int> id_used_local;
    
    {
        std::lock_guard<std::mutex> lock(m_track_lock);
        prev_data_local = m_prev_data;
        // Make a copy of id usage to modify locally then write back
        id_used_local = m_id_used;
        data.prev_id = prev_data_local.id;
    }

    double src_width = data.halfW * 2.0;
    double src_height = data.halfH * 2.0;
    double npix = src_width * src_height; 

    data.centroids.resize(data.ncontours);

    // Find index of "sobel" layer for focus metric
    int focus_idx = -1;
    for(size_t k=0; k<data.layer_names.size(); ++k) {
        if(data.layer_names[k] == "sobel") {
            focus_idx = (int)k;
            break;
        }
    }

    // Parallel Geometry Calculation
    // Use m_contour_pool if available, otherwise serial
    if (m_contour_pool) {
        std::vector<std::future<void>> futures;
        futures.reserve(data.ncontours);

        for (size_t i = 0; i < data.ncontours; i++)
        {
            futures.emplace_back(m_contour_pool->enqueue(
                [this, &data, i, src_width, src_height, npix, focus_idx]()
                {
                    const Mat &contour = data.contours[data.contour_idx[i]];

                    // Focus metric from stats
                    if (focus_idx >= 0 && i < data.pix_channel_stats.size() && focus_idx < data.pix_channel_stats[i].size()) {
                        data.focus(i) = data.pix_channel_stats[i][focus_idx].variance;
                    } else {
                        data.focus(i) = 0.0;
                    }

                    data.parent(i) = data.hierarchy[data.contour_idx[i]][3];
                    data.parimeter(i) = arcLength(contour, true);

                    // --- Extended Geometry (Moved from analyzeContour) ---
                    // Re-calculate contour area (normalized)
                    double contour_a = cv::contourArea(contour) / npix;
                    data.contour_area(i) = contour_a;
                    
                    // Hull Area (normalized)
                    double hull_a = 0;
                    if (!data.hullP_vec.empty()) { // Should match size of ncontours?
                       // hullP_vec is pushed in sync with contour_idx in analyzeContour
                       hull_a = cv::contourArea(data.hullP_vec[i]) / npix;
                    }
                    data.hull_area(i) = hull_a;

                    // Solidity = contour_area / hull_area
                    if (hull_a > 0)
                        data.solidity(i) = contour_a / hull_a;
                    else
                        data.solidity(i) = 0;

                    // Extent = contour_area / bounding_rect_area
                    cv::RotatedRect &minRect = data.minRect_vec[i];
                    double rect_area = minRect.size.area() / npix;
                    if (rect_area > 0)
                        data.extent(i) = contour_a / rect_area;
                    else
                        data.extent(i) = 0;

                    // Fill Ratio (placeholder)
                    data.fill_ratio(i) = 0;

                    // Re-calculate features
                    
                    double hh = minRect.size.height / src_height;
                    double ww = minRect.size.width / src_width;
                    double major = std::max(hh, ww);
                    double minor = std::min(hh, ww);

                    data.rotrect_minor(i) = minor;
                    data.rotrect_major(i) = major;

                    double centerx = minRect.center.x;
                    double centery = minRect.center.y;

                    data.center_x(i) = centerx / src_width;
                    data.center_y(i) = 1. - (centery / src_height);

                    double _a = major / 2.;
                    double _b = minor / 2.;
                    double ecc = 0;
                    if (_a > 0) ecc = sqrt(1 - pow(_b / _a, 2));

                    data.eccentricity(i) = ecc;

                    double r_angle = minRect.angle;
                    double out_angle = 0.0;
                    if (minRect.size.height > minRect.size.width)
                        out_angle = -r_angle + 90.0;
                    else
                        out_angle = -r_angle;

                    data.angle(i) = out_angle;

                    cv::Rect straightRect = cv::boundingRect(contour);
                    data.size_x(i) = (double)straightRect.width / src_width;
                    data.size_y(i) = (double)straightRect.height / src_height;

                    // Moments
                    double ctrdx = -1, ctrdy = -1;
                    Moments moms = moments(contour);
                    // HuMoments not stored in AnalysisData currently? cvglCV calculated but didn't store.

                    if (moms.m00 != 0.0) {
                        ctrdx = moms.m10 / moms.m00;
                        ctrdy = moms.m01 / moms.m00;
                    }

                    double scaled_centroidX = ctrdx / src_width;
                    double scaled_centroidY = 1. - (ctrdy / src_height);

                    data.centroids[i] = cv::Point2f(scaled_centroidX, scaled_centroidY);
                    data.centroid_x(i) = scaled_centroidX;
                    data.centroid_y(i) = scaled_centroidY;

                    data.convex(i) = cvgl::isContourConvex(contour);

                    // Hull Area override?
                    // analyzeContour calculated hull_area based on hullP.
                    // This re-does approxPolyDP? 
                    // Let's stick to analyzeContour's hull unless we need this.
                    // cvglCV did: approxPolyDP(data.hullP_vec[i], convexcontour, 0.001, true);
                    // data.hull_area(i) = contourArea(convexcontour) / npix;
                    
                    // Defect Stats
                    data.defect_count(i) = (int)data.defects_vec[i].size();
                    data.hull_count(i) = (int)data.hullI_vec[i].rows * (int)data.hullI_vec[i].cols;

                    double graph_centroid_x = cvgl::scale(data.centroid_x(i), 0., 1., -1., 1.);
                    double graph_centroid_y = cvgl::scale(data.centroid_y(i), 0., 1., -1., 1.);

                    data.centroid_dist(i) = sqrt(graph_centroid_x * graph_centroid_x + graph_centroid_y * graph_centroid_y);
                    data.centroid_angle(i) = atan2(graph_centroid_y, graph_centroid_x) * 57.2957795131; // Fix: args were (y,y) in cvglCV??

                    double aspect = src_width / src_height;
                    if(data.size_y(i) > 0)
                        data.elongation(i) = (data.size_x(i) * aspect) / data.size_y(i);
                    else data.elongation(i) = 0;
                        
                    data.verticality(i) = sin(data.angle(i) * 0.01745329252);

                    // Defect relative stats
                    double dist_sum = 0;
                    size_t n_defects = data.defects_vec[i].size();
                    
                    Eigen::ArrayXd defect_depth(n_defects);
                    Eigen::ArrayXd defect_theta(n_defects);

                    for (size_t j = 0; j < n_defects; ++j)
                    {
                        Vec4i &v = data.defects_vec[i][j];
                        if (v[2] < contour.rows) {
                             const cv::Point2i *ptFar = contour.ptr<const cv::Point2i>(v[2]);
                             double dx = ((double)ptFar->x / src_width) - data.centroid_x(i);
                             double dy = ((double)ptFar->y / src_height) - data.centroid_y(i);
                             defect_depth(j) = (double)v[3] / 256.;
                             defect_theta(j) = std::atan2(dy, dx);
                             dist_sum += defect_depth(j);
                        } else {
                             defect_depth(j) = 0;
                             defect_theta(j) = 0;
                        }
                    }

                    if (dist_sum > 0) {
                        Eigen::ArrayXd defect_depthweight = defect_depth / dist_sum;
                        Eigen::ArrayXd defect_w_x = (defect_depthweight * defect_theta.sin());
                        Eigen::ArrayXd defect_w_y = (defect_depthweight * defect_theta.cos());
                        data.defect_rel_mean_angle(i) = std::atan2(defect_w_x.sum(), defect_w_y.sum()) * 57.2957795131;
                        data.defect_rel_depthweight(i) = defect_depthweight.mean();
                        data.defect_dist_sum(i) = dist_sum;
                    } else {
                        data.defect_rel_mean_angle(i) = 0;
                        data.defect_rel_depthweight(i) = 0;
                        data.defect_dist_sum(i) = 0;
                    }
                }
            ));
        }
        for(auto& f : futures) f.get();
    } 

    // Tracker Logic
    if (prev_data_local.centroids.size() == 0)
    {
        data.noteOn_idx.reserve(data.centroids.size());
        for (size_t i = 0; i < data.centroids.size(); i++)
        {
            if(i < m_maxIDs) {
                id_used_local[i] = 1;
                data.id.emplace_back(i);
                data.noteOn_idx.emplace_back(i);
                data.id_idx.emplace(i, i);
            } else {
                data.id.emplace_back(-1); // Out of IDs
            }
        }
    }
    else
    {
         data.id = vector<int>(data.centroids.size(), -1);
         double radius_max = m_track_radius * src_height; // Use member radius

         // Match with prev
         for (size_t j = 0; j < prev_data_local.centroids.size(); j++)
         {
             double min_dist = radius_max;
             int closest_idx = -1;

             for (size_t i = 0; i < data.centroids.size(); i++)
             {
                 double delta = norm(data.centroids[i] - prev_data_local.centroids[j]);
                 if (delta <= radius_max && data.id[i] == -1)
                 {
                     if (min_dist >= delta) {
                         min_dist = delta;
                         closest_idx = i;
                     }
                 }
             }

             if (closest_idx > -1) {
                 data.id[closest_idx] = prev_data_local.id[j];
                 data.id_idx.emplace(prev_data_local.id[j], closest_idx);
                 data.sustain_idx.emplace_back(closest_idx); // Only add if matched
             } else {
                 if(prev_data_local.id[j] >= 0 && prev_data_local.id[j] < m_maxIDs)
                    id_used_local[prev_data_local.id[j]] = 0;
                 data.noteOff_prev_idx.emplace_back(j);
             }
         }

         // Assign new IDs
         for (size_t i = 0; i < data.centroids.size(); i++)
         {
             if (data.id[i] == -1)
             {
                 for (size_t n = 0; n < m_maxIDs; n++) {
                     if (id_used_local[n] == 0) {
                         data.id[i] = n;
                         data.id_idx.emplace(n, i);
                         data.noteOn_idx.emplace_back(i);
                         id_used_local[n] = 1;
                         break;
                     }
                 }
             }
         }
    }

    // Delta / Tracking Stats
    auto time_now = std::chrono::system_clock::now();
    for (size_t i = 0; i < data.ncontours; ++i)
    {
        auto prev_ref = prev_data_local.id_idx.find(data.id[i]);
        if (prev_ref != prev_data_local.id_idx.end())
        {
            int prev_idx = prev_ref->second;
            double dx = data.centroid_x(i) - prev_data_local.centroid_x(prev_idx);
            double dy = data.centroid_y(i) - prev_data_local.centroid_y(prev_idx);

            data.delta_centroid_x(i) = dx;
            data.delta_centroid_y(i) = dy;
            data.delta_centroid_dist(i) = sqrt(dx * dx + dy * dy);
            data.start_centroid_x(i) = prev_data_local.start_centroid_x(prev_idx);
            data.start_centroid_y(i) = prev_data_local.start_centroid_y(prev_idx);
            data.start_time[i] = prev_data_local.start_time[prev_idx];
            std::chrono::duration<float> dur = time_now - data.start_time[i];
            data.elapsed_contour(i) = dur.count();
        }
        else
        {
            data.start_centroid_x(i) = data.centroid_x(i);
            data.start_centroid_y(i) = data.centroid_y(i);
            data.delta_centroid_dist(i) = 0;
            data.delta_centroid_x(i) = 0;
            data.delta_centroid_y(i) = 0;
            data.start_time[i] = time_now;
            data.elapsed_contour(i) = 0;
        }
    }

    // Update History
    {
        std::lock_guard<std::mutex> lock(m_track_lock);
        m_prev_data = data;
        m_id_used = id_used_local;
    }
}
