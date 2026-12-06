#include "cv/processors/ICVProcessor.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <opencv2/imgproc.hpp>
#include <opencv2/geometry.hpp>
#include "cvglConvexHull.hpp"
#include "cvglTheadPool.hpp"
#include "cvglHelperFunctions.hpp"

using namespace cv;
using namespace std;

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

// This replaces the old generic "getStatsTemplate" logic
void ICVProcessor::measureStats(AnalysisData& data, const std::vector<cv::UMat>& layers,
                                const std::vector<std::string>& names, const cv::UMat& mask,
                                const std::vector<bool>& masked)
{
    if (layers.empty() || layers.size() != names.size() ||
        (!masked.empty() && masked.size() != layers.size())) {
        std::cerr << "ICVProcessor::measureStats: Layer mismatch or empty." << std::endl;
        return;
    }

    size_t num_contours = data.ncontours;
    data.layer_names = names; // Always populate names
    
    if (num_contours == 0) return;

    data.pix_channel_stats.assign(num_contours, std::vector<PixStats>(layers.size()));

    // 0. Pre-calculation & Allocation
    // ---------------------------------------------------------
    struct LayerInfo {
        const uchar* ptr_u8 = nullptr;
        const float* ptr_f32 = nullptr;
        const char* ptr_s8 = nullptr;
        int depth = 0;
    };

    std::vector<cv::Mat> layer_mats;
    layer_mats.reserve(layers.size());
    
    std::vector<LayerInfo> layer_infos_template(layers.size());

    for(size_t l=0; l<layers.size(); ++l) {
        layer_mats.push_back(layers[l].getMat(cv::ACCESS_READ));
        layer_infos_template[l].depth = layer_mats.back().depth();
    }

    // Access imgSize from the first layer
    const cv::Size& imgSize = layer_mats[0].size();

    // The mask applies only to the layers flagged in `masked`.
    cv::Mat mask_mat;
    const bool use_mask = !mask.empty() && std::find(masked.begin(), masked.end(), true) != masked.end();
    if (use_mask) {
        mask_mat = mask.getMat(cv::ACCESS_READ);
        if (mask_mat.size() != imgSize || mask_mat.type() != CV_8UC1) {
            std::cerr << "ICVProcessor::measureStats: mask must be CV_8UC1 at the layers' size." << std::endl;
            return;
        }
    }



    
    // 1. One-Pass Label Map (CV_32S)
    // ---------------------------------------------------------
    cv::Mat labelMap = cv::Mat::zeros(imgSize, CV_32S);
    
    // Draw all valid contours with index+1
    // This allows O(1) lookup of "which contour owns this pixel"
    // Use the existing num_contours variable.
    for (int i = 0; i < (int)num_contours; ++i) {
        // Optimization: Pass the full list and index to avoid creating a temporary "c_list" vector (which copies points).
        // data.contours is a vector<Mat>, which drawContours accepts as InputArrayOfArrays.
        cv::drawContours(labelMap, data.contours, data.contour_idx[i], cv::Scalar((double)(i + 1)), cv::FILLED);
    }

    // 3. Hybrid Scan: Iterate ROIs of each contour, check Label Map
    // This avoids scanning the entire image (which is slow for sparse contours)
    // while still benefiting from the single-allocation Label Map.


    // Parallelize the stats accumulation
    cv::parallel_for_(cv::Range(0, (int)num_contours), [&](const cv::Range& range) {
        // Each thread gets its own working copy of layer pointers
        std::vector<LayerInfo> layer_infos = layer_infos_template;

        for (int i = range.start; i < range.end; ++i) {
            // Skip if contour was filtered or empty
            if (data.contours[data.contour_idx[i]].empty()) continue;
            
            // Get pre-calculated ROI
            cv::Rect roi = cv::boundingRect(data.contours[data.contour_idx[i]]);
            
            // Clip ROI to image bounds
            roi &= cv::Rect(0, 0, imgSize.width, imgSize.height);
            if (roi.area() == 0) continue;

            // Target stats for this contour
            int target_label = (int)(i + 1);
            int n_pixels = 0;

            // Iterate ROI
            for (int r = roi.y; r < roi.y + roi.height; ++r) {
                const int* label_ptr = labelMap.ptr<int>(r);
                const uchar* mask_ptr = use_mask ? mask_mat.ptr<uchar>(r) : nullptr;
                
                // Update layer pointers for this ROW (thread-local)
                for(size_t l=0; l<layers.size(); ++l) {
                    int d = layer_infos[l].depth;
                    if (d == CV_8U) layer_infos[l].ptr_u8 = layer_mats[l].ptr<uchar>(r);
                    else if (d == CV_32F) layer_infos[l].ptr_f32 = layer_mats[l].ptr<float>(r);
                    else if (d == CV_8S) layer_infos[l].ptr_s8 = layer_mats[l].ptr<char>(r);
                }

                for (int c = roi.x; c < roi.x + roi.width; ++c) {
                    if (label_ptr[c] == target_label) {
                        n_pixels++;
                        
                        const bool in_mask = !mask_ptr || mask_ptr[c] != 0;
                        for(size_t l=0; l<layers.size(); ++l) {
                            if (!in_mask && masked[l]) continue;
                            double val = 0;
                            const auto& info = layer_infos[l];
                            
                            // Bounds check? 'c' is absolute column index, valid for row pointer.
                            if (info.depth == CV_8U) val = (double)info.ptr_u8[c];
                            else if (info.depth == CV_32F) val = (double)info.ptr_f32[c];
                            else if (info.depth == CV_8S) val = (double)info.ptr_s8[c];
                            
                            auto& s = data.pix_channel_stats[i][l]; // Direct access by 'i', safe since range is partitioned
                            
                            if (s.count == 0) { 
                                s.min = val; 
                                s.max = val; 
                            } else {
                                if (val < s.min) s.min = val;
                                if (val > s.max) s.max = val;
                            }
                            s.sum += val;
                            s.dev_sum += val*val;
                            s.count++;
                        }
                    }
                }
            }
        }
    });
    
    // 4. Finalize stats (calculate mean/variance)
    for (size_t i = 0; i < num_contours; ++i) {
        if (data.pix_channel_stats[i].empty()) continue;
        
        // Per layer: a masked layer counts fewer pixels than the rest.
        for(size_t l=0; l<layers.size(); ++l) {
            auto& s = data.pix_channel_stats[i][l];
            if (s.count == 0) { s.min = 0; s.max = 0; continue; }
            s.mean = s.sum / s.count;
            double mean_sq = s.dev_sum / s.count;
            s.variance = mean_sq - (s.mean * s.mean);
            if(s.variance < 0) s.variance = 0;
        }
    }
}

void ICVProcessor::computeFeatureLayers(cv::UMat& color_src, int color_mode, std::vector<cv::UMat>& out_layers, std::vector<std::string>& out_names)
{
    if (color_src.empty()) return;

    // 1. Gray for the focus layers, taken BEFORE the color conversion below replaces color_src.
    cv::UMat gray;
    if (color_src.channels() == 3) cv::cvtColor(color_src, gray, cv::COLOR_RGB2GRAY);
    else gray = color_src.clone();

    // 2. Perform deferred color conversion (in place: color_src is this job's own copy)
    if (color_mode == 1) cv::cvtColor(color_src, color_src, cv::COLOR_BGR2HLS_FULL);
    else if (color_mode == 2) cv::cvtColor(color_src, color_src, cv::COLOR_BGR2Lab);

    // 3. Color channel layers
    std::vector<cv::UMat> channels;
    cv::split(color_src, channels);
    for(const auto& c : channels) out_layers.push_back(c);

    if (color_mode == 0)      out_names = {"b", "g", "r"};
    else if (color_mode == 1) out_names = {"h", "l", "s"};
    else                      out_names = {"l", "a", "b"};

    // 4. Focus layers
    appendFocusLayers(gray, out_layers, out_names);
}

void ICVProcessor::appendFocusLayers(const cv::UMat& gray, std::vector<cv::UMat>& out_layers, std::vector<std::string>& out_names)
{
    // Tenengrad: squared gradient magnitude. ksize 3 with scale 1/8 is a per-pixel derivative.
    cv::UMat gx, gy, energy;
    cv::Sobel(gray, gx, CV_32F, 1, 0, 3, 1.0 / 8);
    cv::Sobel(gray, gy, CV_32F, 0, 1, 3, 1.0 / 8);
    cv::multiply(gx, gx, gx);
    cv::multiply(gy, gy, gy);
    cv::add(gx, gy, energy);

    out_layers.push_back(energy);
    out_names.push_back("edge_strength");
    out_layers.push_back(gray);
    out_names.push_back("intensity");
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

void ICVProcessor::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (!m_main_pool) return;

    AnalysisJob job = takeAnalysisJob();
    if (job.threshold.empty()) return;

    m_main_pool->enqueue([this, job = std::move(job), timestamp, minsize, maxsize, parents_only,
                          onComplete = std::move(onComplete)]() mutable {
        AnalysisData data = analyzeContour(job.threshold, timestamp, minsize, maxsize, parents_only);
        if (job.stats) job.stats(data);
        if (onComplete) onComplete(data);
    });
}

std::function<void(AnalysisData &)> ICVProcessor::colorStats(cv::UMat color_src, int color_mode)
{
    return [this, color_src = std::move(color_src), color_mode](AnalysisData &data) mutable {
        if (color_src.empty()) return;
        std::vector<cv::UMat> layers;
        std::vector<std::string> names;
        computeFeatureLayers(color_src, color_mode, layers, names);
        measureStats(data, layers, names);
    };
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

    // Layers the focus metric is computed from (appendFocusLayers)
    int energy_idx = -1, intensity_idx = -1;
    for(size_t k=0; k<data.layer_names.size(); ++k) {
        if(data.layer_names[k] == "edge_strength") energy_idx = (int)k;
        else if(data.layer_names[k] == "intensity") intensity_idx = (int)k;
    }

    // Parallel Geometry Calculation
    // Use m_contour_pool if available, otherwise serial
    if (m_contour_pool) {
        std::vector<std::future<void>> futures;
        futures.reserve(data.ncontours);

        for (size_t i = 0; i < data.ncontours; i++)
        {
            futures.emplace_back(m_contour_pool->enqueue(
                [this, &data, i, src_width, src_height, npix, energy_idx, intensity_idx]()
                {
                    const Mat &contour = data.contours[data.contour_idx[i]];

                    // Focus: contrast-normalized Tenengrad, RMS gradient / mean intensity over the
                    // contour, so it does not scale with lighting or the material's brightness.
                    // Near-black regions (mean below 1 of 255) read 0 rather than dividing by ~0.
                    data.focus(i) = 0.0;
                    if (energy_idx >= 0 && intensity_idx >= 0 && i < data.pix_channel_stats.size()
                        && std::max(energy_idx, intensity_idx) < (int)data.pix_channel_stats[i].size()) {
                        const double e = data.pix_channel_stats[i][energy_idx].mean;
                        const double m = data.pix_channel_stats[i][intensity_idx].mean;
                        if (m >= 1.0) data.focus(i) = std::sqrt(e) / m;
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
    // prev_match[i]: the previous frame's index of the contour i continues, -1 for a new one. The
    // delta loop reads this rather than looking data.id[i] up in the previous frame, because an id
    // freed by a vanished contour is handed to a new contour in the same frame, and the lookup
    // would find the vanished one.
    vector<int> prev_match(data.centroids.size(), -1);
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
         // In the centroids' units, fractions of the frame (x of its width, y of its height)
         double radius_max = m_track_radius;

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
                 prev_match[closest_idx] = static_cast<int>(j);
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
        int prev_idx = i < prev_match.size() ? prev_match[i] : -1;
        if (prev_idx >= 0)
        {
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
