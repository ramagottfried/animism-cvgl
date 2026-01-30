#ifdef WITH_CUDA
#include "opencv2/cudaarithm.hpp"
#include "opencv2/cudaoptflow.hpp"
#endif

// #include "opencv2/video/tracking.hpp" // Now in ProcessorDenseFlow

#include "cvglCV.hpp"
#include "cvglHelperFunctions.hpp"
// #include "cvglMainProcess.hpp"
#include <chrono>

// Processors
#include "cv/processors/ProcessorBasic.hpp"
#include "cv/processors/ProcessorDifference.hpp"
#include "cv/processors/ProcessorCanny.hpp"
#include "cv/processors/ProcessorDenseFlow.hpp"
#include "cv/processors/ProcessorTextureSynthesis.hpp"

using namespace cv;
using namespace std;
using namespace Eigen;

// Constructor Implementation
cvglCV::cvglCV() : m_id_used(m_maxIDs)
{
  cv::ocl::setUseOpenCL(true);

  m_thread_pool = std::make_unique<ThreadPool>(4); // Frame-level parallelism
  m_contour_thread_pool =
      std::make_unique<ThreadPool>(8); // Contour-level parallelism

  printf("cv optimization %i\n", cv::useOptimized());

  // Initialize Processors
  m_processors.push_back(std::make_unique<ProcessorBasic>());
  m_processors.push_back(std::make_unique<ProcessorDifference>());
  m_processors.push_back(std::make_unique<ProcessorCanny>());
  m_processors.push_back(std::make_unique<ProcessorDenseFlow>());
  m_processors.push_back(std::make_unique<ProcessorTextureSynthesis>());

  // Set default active processor
  m_active_processor = m_processors[0].get();
}

void cvglCV::swapFrameBuffers()
{
  // This is called by the GL thread.
  // It acquires the lock and, if a new frame is ready, swaps the buffers.
  std::unique_lock<std::mutex> lock(m_frame_lock);
  if (m_frame_ready_to_swap.exchange(false))
  {
    std::swap(m_frame_front, m_frame_back);
  }
}

const cv::UMat &cvglCV::getDisplayFrame() const
{
  // The GL thread reads from the front buffer, which it now owns.
  return m_frame_front;
}

cv::UMat &cvglCV::getCaptureFrame()
{
  // The camera thread gets a reference to the back buffer to write into.
  return m_frame_back;
}

void cvglCV::signalFrameReady()
{
  // The camera thread calls this (lock-free) to signal it's done writing.
  m_frame_ready_to_swap = true;
}

std::vector<Parameter> cvglCV::getStrategyParams()
{
  std::vector<Parameter> params;
  params.push_back(
      {"/use/preprocess", "Set CV preprocessing mode (0-3).", 
      [this](const auto &m) { 
        int mode = m.getInt();
        if (mode < 0) mode = 0;
        if (mode > 4) mode = 4;
        m_use_preprocess = mode;
        // Logic to switch active processor
        switch(mode) {
           case 0: m_active_processor = (m_processors.size() > 0) ? m_processors[0].get() : nullptr; break;
           case 1: m_active_processor = (m_processors.size() > 1) ? m_processors[1].get() : nullptr; break;
           case 2: m_active_processor = (m_processors.size() > 2) ? m_processors[2].get() : nullptr; break;
           case 3: m_active_processor = (m_processors.size() > 3) ? m_processors[3].get() : nullptr; break;
           case 4: m_active_processor = (m_processors.size() > 4) ? m_processors[4].get() : nullptr; break;
        }
      },
      ::ParamType::INT, // Type
      nullptr,        // Getter Float
      [this](){ return m_use_preprocess.load(); }, // Getter Int
      0.0f, 4.0f // Min/Max
      });
  return params;
}

std::vector<Parameter> cvglCV::getParameters()
{
  std::vector<Parameter> params;

  params.push_back({"/track_radius", "Set tracking radius.", 
    [this](const auto &m) { m_track_radius = m.getFloat(); },
    ::ParamType::FLOAT,
    [this](){ return (float)m_track_radius; }, nullptr,
    0.0f, 1.0f // Min/Max
  });

  params.push_back({"/min_size", "Set min contour area (0-1).", 
    [this](const auto &m) { m_minsize = m.getFloat(); },
    ::ParamType::FLOAT,
    [this](){ return (float)m_minsize; }, nullptr,
    0.0f, 1.0f 
  });

  params.push_back({"/max_size", "Set max contour area (0-1).", 
    [this](const auto &m) { m_maxsize = m.getFloat(); },
    ::ParamType::FLOAT,
    [this](){ return (float)m_maxsize; }, nullptr,
    0.0f, 1.0f 
  });

  return params;
}

std::pair<cv::UMat, cv::UMat> cvglCV::preprocess(const cv::UMat &input_frame)
{
    // 1. Resize input centrally
    float scale = m_resize.load();
    if (scale <= 0.0f) scale = 1.0f;
    
    cv::UMat resized_input;
    if (scale < 0.99f) { // Float epsilon safeish check
        cv::resize(input_frame, resized_input, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        resized_input = input_frame;
    }

    // Need a local handle to ensure thread safety
    ICVProcessor* proc = m_active_processor;

    cv::UMat output;
    cv::UMat display_ret;
    
    if (proc) {
        // Pass the ALREADY RESIZED image to the processor.
        proc->process(resized_input, output);

        // Update display output (what the user sees in Inspector / Mask)
        cv::UMat disp = proc->getDisplayImage();
        
        if(!disp.empty()) {
            setMaskFrame(disp);
        }
    }
    
    // Always return the FULL RESOLUTION input frame for the main video display.
    // The processor output is routed to the Mask/Inspector via setDisplayOutput.
    display_ret = input_frame;
    
    return {output, display_ret};
}
// Removed legacy comments



// Legacy methods removed.
// preprocessBasic, preprocessDifference, preprocessCanny, preprocessDenseFlow
// and getFlow allow replaced by ICVProcessor implementations.


void cvglCV::analyzeContour(cv::UMat threshold_img,
                            std::chrono::time_point<std::chrono::system_clock> timestamp)
{
  if (threshold_img.empty())
  {
    // Ensure we still signal an empty frame to clear old overlays
    AnalysisData empty_data;
    empty_data.frame_time = timestamp; // Pass timestamp even for empty
    processGeometry(empty_data);
    return;
  }

  AnalysisData data;
  data.frame_time = timestamp;

  // Extract contours from threshold image
  findContours(threshold_img, data.contours, data.hierarchy, cv::RETR_CCOMP,
               cv::CHAIN_APPROX_SIMPLE);

  data.halfW = threshold_img.cols / 2.0f;
  data.halfH = threshold_img.rows / 2.0f;

  // --- Fast loop for essential geometry ---
  vector<double> contour_area_vec;
  for (size_t i = 0; i < data.contours.size(); i++)
  {
    double area = contourArea(data.contours[i]) / (double)(threshold_img.rows * threshold_img.cols);
    if ((area < m_minsize) || (area > m_maxsize) ||
        ((m_parents_only && (data.hierarchy[i][3] != -1))))
      continue;

    contour_area_vec.emplace_back(area);
    data.contour_idx.emplace_back(i);

    Mat hullP, hullI;
    cv::RotatedRect minRect;
    vector<Vec4i> defects;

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

  // --- FIX: Perform a safe, deep copy to eliminate the dangling pointer ---
  // The previous use of Eigen::Map created a view into the temporary `contour_area_vec`,
  // which was destroyed when this function returned. This created a dangling pointer
  // that would corrupt the heap on subsequent frames.
  //
  // This new approach is robust: we explicitly resize the destination Eigen array
  // and then perform a direct memory copy. This guarantees that the AnalysisData
  // object owns its own memory and is safe to pass between threads.
  if (!contour_area_vec.empty())
  {
    data.contour_area.resize(contour_area_vec.size());
    memcpy(data.contour_area.data(), contour_area_vec.data(),
           contour_area_vec.size() * sizeof(double));
  }
  else
  {
    data.contour_area.resize(0);
  }

  // Calculate Pixel Stats directly from Processor (Synchronous)
  // Must be done AFTER contour_idx is populated and initSizeFromIdx is called.
  if (m_active_processor) {
      m_active_processor->getPixStats(data);
  }

  // --- Make a safe, deep copy for the slow path BEFORE launching the thread ---
  AnalysisData data_for_mapping = data;

  // --- SLOW PATH ---
  // Launch the expensive analysis, moving the *copy* into the lambda.
  // Congestion Control: processMapping (Lua) can be slow. If the queue is backing up,
  // drop this frame's analysis to prevents latency accumulation and stale data.
  if (m_thread_pool && m_thread_pool->queue_size() < 2)
  {
    m_thread_pool->enqueue(
        [this, data_for_mapping = std::move(data_for_mapping)]() mutable
        {
          // This thread now has its own unique data object.
          analysisThread(data_for_mapping);
          processMapping(data_for_mapping);
        });
  }

  // --- FAST PATH ---
  // Immediately process the original geometry data for rendering.
  // This function will also make its own copy, but now it's safe.
  processGeometry(data);
}

void cvglCV::analysisThread(AnalysisData &data)
{

  AnalysisData prev_data_local;
  vector<int> id_used = m_id_used;

  {
    unique_lock<mutex> lock(m_lock);
    prev_data_local = m_prev_data;
    id_used = m_id_used;
    data.prev_id = prev_data_local.id;
  } 

  double src_width = data.halfW * 2.0;
  double src_height = data.halfH * 2.0;
  double npix = src_width * src_height; // Used for hull_area normalization

  data.centroids.resize(data.ncontours);

  // Find index of "sobel" layer for focus metric
  int focus_idx = -1;
  for(size_t k=0; k<data.layer_names.size(); ++k) {
      if(data.layer_names[k] == "sobel") {
          focus_idx = (int)k;
          break;
      }
  }

  // Use a SEPARATE thread pool for per-contour work to avoid deadlock.
  std::vector<std::future<void>> futures;
  futures.reserve(data.ncontours);

  for (size_t i = 0; i < data.ncontours; i++)
  {
    futures.emplace_back(m_contour_thread_pool->enqueue(
        [this, &data, i, src_width, src_height, npix, focus_idx]()
        {
          const Mat &contour = data.contours[data.contour_idx[i]];

          // Note: Pixel stats are already computed in analyzeContour via getPixStats

          // Populate focus metric from stats if available
          if (focus_idx >= 0 && i < data.pix_channel_stats.size() && focus_idx < data.pix_channel_stats[i].size()) {
               data.focus(i) = data.pix_channel_stats[i][focus_idx].variance;
          } else {
               data.focus(i) = 0.0;
          }

          data.parent(i) = data.hierarchy[data.contour_idx[i]][3];
          data.parimeter(i) = arcLength(contour, true);

          cv::RotatedRect &minRect = data.minRect_vec[i];
          cv::Rect boundRect = minRect.boundingRect(); // approx?
          // Actually minRect_vec is populated in analyzeContour.
          
          // Re-calculate some geometric features that depend on normalized coords
          // (Legacy logic)

          double hh = minRect.size.height / src_height;
          double ww = minRect.size.width / src_width;

          double major = max(hh, ww);
          double minor = min(hh, ww);

          data.rotrect_minor(i) = minor;
          data.rotrect_major(i) = major;

          double centerx = minRect.center.x;
          double centery = minRect.center.y;

          data.center_x(i) = centerx / src_width;
          data.center_y(i) = 1. - (centery / src_height);

          double _a = major / 2.;
          double _b = minor / 2.;
          double ecc = sqrt(1 - pow(_b / _a, 2));

          data.eccentricity(i) = ecc;

          double r_angle = minRect.angle;
          double out_angle = 0.0;
          if (minRect.size.height > minRect.size.width)
          {
            out_angle = -r_angle + 90.0;
          }
          else
          {
            out_angle = -r_angle;
          }

          data.angle(i) = out_angle;

          // Use standard boundingRect instead of minRect.boundingRect().
          // minRect.boundingRect() calculates the AABB of the *rotated rectangle*, which
          // is often larger ("looser") than the tight AABB of the actual contour points.
          // We want the precise extents of the shape here.
          cv::Rect straightRect = cv::boundingRect(contour);
          data.size_x(i) = (double)straightRect.width / src_width;
          data.size_y(i) = (double)straightRect.height / src_height;

          // Moments
          double ctrdx = -1;
          double ctrdy = -1;

          Moments moms = moments(contour);

          // Hu momemnts
          double hu[7];
          HuMoments(moms, hu);

          if (moms.m00 != 0.0)
          {
            ctrdx = moms.m10 / moms.m00;
            ctrdy = moms.m01 / moms.m00;
          }

          double scaled_centroidX = ctrdx / src_width;
          double scaled_centroidY = 1. - (ctrdy / src_height);

          data.centroids[i] = cv::Point2f(scaled_centroidX, scaled_centroidY);

          data.centroid_x(i) = scaled_centroidX;
          data.centroid_y(i) = scaled_centroidY;

          data.convex(i) = cvgl::isContourConvex(contour);

          Mat convexcontour;
          approxPolyDP(data.hullP_vec[i], convexcontour, 0.001, true);

          data.hull_area(i) = contourArea(convexcontour) / npix;

          // --- New Shape Metrics ---
          // solidity = contourArea / hullArea (1.0 = convex)
          double contour_area_raw = data.contour_area(i) * npix; // Un-normalize for ratio
          double hull_area_raw = data.hull_area(i) * npix;
          data.solidity(i) = (hull_area_raw > 0) ? (contour_area_raw / hull_area_raw) : 0.0;
          
          // extent = contourArea / bboxArea (fill ratio within bounding box)
          cv::Rect bbox = cv::boundingRect(contour);
          double bbox_area = bbox.width * bbox.height;
          data.extent(i) = (bbox_area > 0) ? (contour_area_raw / bbox_area) : 0.0;
          
          // fill_ratio = maskPixels / contourArea (requires mask, set to 1.0 for now)
          // TODO: Implement with blob-first approach when mask is available
          data.fill_ratio(i) = 1.0;

          data.defect_count(i) = (int)data.defects_vec[i].size();

          data.hull_count(i) = (int)data.hullI_vec[i].rows * (int)data.hullI_vec[i].cols;

          double graph_centroid_x = cvgl::scale(data.centroid_x(i), 0., 1., -1., 1.);
          double graph_centroid_y = cvgl::scale(data.centroid_y(i), 0., 1., -1., 1.);

          data.centroid_dist(i) =
              sqrt(graph_centroid_x * graph_centroid_x + graph_centroid_y * graph_centroid_y);
          data.centroid_angle(i) = atan2(graph_centroid_y, graph_centroid_y) * 57.2957795131;

          double aspect = src_width / src_height;

          data.elongation(i) = (data.size_x(i) * aspect) / data.size_y(i);
          data.verticality(i) = sin(data.angle(i) * 0.01745329252);

          double dist_sum = 0;
          
          ArrayXd defect_x(data.defects_vec[i].size());
          ArrayXd defect_y(data.defects_vec[i].size());
          ArrayXd defect_depth(data.defects_vec[i].size());

          size_t n_defects = data.defects_vec[i].size();

          for (size_t j = 0; j < n_defects; ++j)
          {
            Vec4i &v = data.defects_vec[i][j];

            if (v[2] < contour.rows)
            {
              const cv::Point2i *ptFar = contour.ptr<const cv::Point2i>(v[2]);

              defect_x(j) = (double)ptFar->x / src_width;
              defect_y(j) = (double)ptFar->y / src_height;
              defect_depth(j) = (double)v[3] / 256.;

              dist_sum += defect_depth(j);
            }
            else
            {
              defect_x(j) = 0;
              defect_y(j) = 0;
              defect_depth(j) = 0;
            }
          }

          ArrayXd rel_x = defect_x - data.centroid_x(i);
          ArrayXd rel_y = defect_y - data.centroid_y(i);
          ArrayXd defect_theta =
              rel_y.binaryExpr(rel_x, [](double a, double b) { return std::atan2(a, b); });
          if (dist_sum > 0)
          {
            ArrayXd defect_depthweight = defect_depth / dist_sum;

            ArrayXd defect_w_x = (defect_depthweight * defect_theta.sin());
            ArrayXd defect_w_y = (defect_depthweight * defect_theta.cos());

            data.defect_rel_mean_angle(i) =
                std::atan2(defect_w_x.sum(), defect_w_y.sum()) * 57.2957795131;
            data.defect_rel_depthweight(i) = defect_depthweight.mean();
            data.defect_dist_sum(i) = dist_sum;
          }
          else
          {
            data.defect_rel_mean_angle(i) = 0;
            data.defect_rel_depthweight(i) = 0;
            data.defect_dist_sum(i) = 0;
          }
        }));
  }

  // Wait for all contour processing to complete
  for (auto &f : futures)
  {
    f.get();
  }

  // id tracking ... (unchanged below)

  // ID Tracking: Match current centroids to previous frame within track_radius.
  // TODO: For better tracking when regions cross paths, implement velocity prediction:
  //   cv::Point2f predicted = prev_centroid + delta_velocity;
  //   double delta = norm(data.centroids[i] - predicted);
  // This would match against predicted position rather than current position.

  if (prev_data_local.centroids.size() == 0)
  {
    data.noteOn_idx.reserve(data.centroids.size());

    for (size_t i = 0; i < data.centroids.size(); i++)
    {
      id_used[i] = 1;
      data.id.emplace_back(i);
      data.noteOn_idx.emplace_back(i);
      data.id_idx.emplace(i, i);
    }
  }
  else
  {
    // if prev centroids are accounted for, then keep the same ids, if not found release id for prev
    // centroid
    data.id = vector<int>(data.centroids.size(), -1);

    int closest_idx = -1;
    double radius_max = m_track_radius * src_height;
    double min = radius_max;
    int debug_count = 0;

    data.sustain_idx.reserve(data.centroids.size());
    data.noteOn_idx.reserve(data.centroids.size());
    data.noteOff_prev_idx.reserve(prev_data_local.centroids.size());

    // get delta movement between tracked contours

    // fist check if previous points are found
    for (size_t j = 0; j < prev_data_local.centroids.size(); j++)
    {

      min = radius_max;
      closest_idx = -1;
      debug_count = 0;

      for (size_t i = 0; i < data.centroids.size(); i++)
      {

        double delta = norm(data.centroids[i] - prev_data_local.centroids[j]);

        // if within range and if not yet assigned, do assignment
        if (delta <= radius_max && data.id[i] == -1)
        {
          if (min >= delta)
          {
            min = delta;
            closest_idx = i;
            // could maybe break here once we find something within the range,
            // but currnetly we look through *every* possibility and find the closest
          }
        }
      }

      // -1 if not sustained (was in closest > -1 if a minute ago
      data.sustain_idx.emplace_back(closest_idx);

      if (closest_idx > -1)
      {
        // selected a closest match index
        data.id[closest_idx] = prev_data_local.id[j];
        data.id_idx.emplace(prev_data_local.id[j], closest_idx);
      }
      else
      {
        // not found, so fee the id slot
        id_used[prev_data_local.id[j]] = 0;
        data.noteOff_prev_idx.emplace_back(j);
        /*
        std::cout << "\n note off id " << prev_data.id[j] << " idx " << j << std::endl;
        // debug check prev ids
        cout << "prev ids (" << prev_data.id.size() << ") ";
        for( auto i : prev_data.id )
            cout << i << " ";
        cout << endl;

        cout << "prev length " << prev_data.ncontours << " or " << prev_data.contour_idx.size() <<
        endl;
         */
      }
    }

    // check for unassigned new_ids, and then find the first unused id number:
    for (size_t i = 0; i < data.centroids.size(); i++)
    {
      if (data.id[i] == -1)
      {
        for (size_t n = 0; n < m_maxIDs; n++)
        {
          if (id_used[n] == 0)
          {
            data.id[i] = n;
            data.id_idx.emplace(n, i);
            data.noteOn_idx.emplace_back(i);

            id_used[n] = 1;
            break;
          }
        }
      }
    }
  }

  /*
  for( int i = 0; i < data.id.size(); i++)
  {
      cout << data.id[i] << " " << i << " " << data.id_idx[ data.id[i] ] << endl;
  }*/

  // >> should now be possible to do deltas between data, using id_idx to look up index based on
  // tracked ids

  analysisTracking(data, prev_data_local);

  // 1. First, update m_prev_data for the *next* frame.
  //    We do this with a copy, as `data` is still needed.
  {
    unique_lock<mutex> lock(m_lock);
    m_prev_data = data;
    m_id_used = id_used;
  }

  // 2. Now, efficiently MOVE the completed data to the rendering pipeline.
  //    This avoids a copy and transfers ownership.
  // processAnalysis(std::move(data));

  /*
  {
      const auto now = std::chrono::system_clock::now();
      auto duration = now.time_since_epoch();
      auto milliseconds = chrono::duration_cast<chrono::milliseconds>(duration).count();
      printf("frame %p end \t%ld \n", &data, milliseconds );
  }
   */
}

// typedef std::chrono::milliseconds ms_t;

void cvglCV::analysisTracking(AnalysisData &data, const AnalysisData &prev_data)
{

  auto time_now = std::chrono::system_clock::now();

  // note: preset delta varaibles to zero in init function in case there are no matching ids from
  // prev frame
  for (size_t i = 0; i < data.ncontours; ++i)
  {
    auto prev_ref = prev_data.id_idx.find(data.id[i]);
    if (prev_ref != prev_data.id_idx.end() && prev_data.ncontours > 0)
    {

      // found id in previous frame, can be used to get delta
      int prev_idx = prev_ref->second;

      double dx = data.centroid_x(i) - prev_data.centroid_x(prev_idx);
      double dy = data.centroid_y(i) - prev_data.centroid_y(prev_idx);

      data.delta_centroid_x(i) = dx;
      data.delta_centroid_y(i) = dy;
      data.delta_centroid_dist(i) = sqrt(dx * dx + dy * dy);
      data.start_centroid_x(i) = prev_data.start_centroid_x(prev_idx);
      data.start_centroid_y(i) = prev_data.start_centroid_y(prev_idx);
      data.start_time[i] = prev_data.start_time[prev_idx];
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
}

// --- Mask Frame Management ---
// Used for displaying the processor's output (e.g. threshold, flow) as a mask overlay

void cvglCV::getMaskFrame(cv::OutputArray out)
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (!m_mask_frame.empty())
  {
    m_mask_frame.copyTo(out);
  }
}

void cvglCV::setMaskFrame(const cv::UMat &input)
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (input.empty())
    return;

  // Convert to 3-channel BGR for consistent texture upload
  if (input.channels() == 1)
  {
    cv::cvtColor(input, m_mask_frame, cv::COLOR_GRAY2BGR);
  }
  else if (input.channels() == 3)
  {
    input.copyTo(m_mask_frame);
  }
  else if (input.channels() == 4)
  {
    cv::cvtColor(input, m_mask_frame, cv::COLOR_BGRA2BGR);
  }
}

void cvglCV::setMaskFrame(const cv::Mat &input)
{
  if (input.empty())
    return;
  cv::UMat umat;
  input.copyTo(umat);
  setMaskFrame(umat); // Calling the UMat overload which handles locking
}
