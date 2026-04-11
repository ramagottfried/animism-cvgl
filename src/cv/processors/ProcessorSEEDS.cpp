#include "cv/processors/ProcessorSEEDS.hpp"
#include "cvglTheadPool.hpp"
#include <iostream>

using namespace cv;
using namespace std;

ProcessorSEEDS::ProcessorSEEDS() {
}

std::vector<Parameter> ProcessorSEEDS::getParameters() {
    std::vector<Parameter> params;
    
    params.push_back({
        "/analysis/color_mode", 
        "Set color space (0=BGR, 1=HLS, 2=Lab)", 
        [this](const auto& v) { m_color_mode = v.getInt(); },
        ::ParamType::INT,
        nullptr,
        [this]() { return m_color_mode.load(); },
        0.0f, 2.0f
    });
    
    params.push_back({
        "/seeds/num_superpixels", "Target number of superpixels.", 
        [this](const auto& v) { m_num_superpixels = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_num_superpixels.load(); }, 10.0f, 2000.0f
    });

    params.push_back({
        "/seeds/num_levels", "Number of block levels (higher = better but slower).", 
        [this](const auto& v) { m_num_levels = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_num_levels.load(); }, 1.0f, 10.0f
    });
    
    params.push_back({
        "/seeds/iterations", "Number of pixel-level iterations.", 
        [this](const auto& v) { m_num_iterations = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_num_iterations.load(); }, 1.0f, 20.0f
    });
    
    // RAG Parameters
    params.push_back({
        "/seeds/merge_thresh", "Euclidean distance threshold to merge adjacent superpixels.", 
        [this](const auto& v) { m_merge_thresh = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_merge_thresh.load(); }, nullptr, 0.0f, 255.0f
    });
    
    params.push_back({
        "/seeds/weight_color", "Weight of color distance in merging.", 
        [this](const auto& v) { m_weight_color = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_weight_color.load(); }, nullptr, 0.0f, 10.0f
    });
    
    params.push_back({
        "/seeds/weight_texture", "Weight of directional texture (GOH) in merging.", 
        [this](const auto& v) { m_weight_texture = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_weight_texture.load(); }, nullptr, 0.0f, 10.0f
    });
    
    return params;
}

void ProcessorSEEDS::process(const UMat& input, UMat& output) 
{
    if (input.empty()) return;

    // 1. Cache the input
    input.copyTo(m_color_src);
    
    cv::Mat input_mat = input.getMat(cv::ACCESS_READ);
    int w = input_mat.cols;
    int h = input_mat.rows;
    int ch = input_mat.channels();
    int num_sp = m_num_superpixels.load();
    int num_lev = m_num_levels.load();
    
    // --- Timing ---
    double t0 = (double)cv::getTickCount();

    // 1. Calculate Lab Color
    cv::Mat lab_img;
    cv::cvtColor(input_mat, lab_img, cv::COLOR_BGR2Lab);
    
    // 2. CLAHE on L-channel to boost local contrast in dark regions
    cv::Mat l_channel;
    cv::extractChannel(lab_img, l_channel, 0);
    
    if (!m_clahe) 
        m_clahe = cv::createCLAHE(2.0, cv::Size(8, 8));
    
    cv::Mat l_enhanced;
    m_clahe->apply(l_channel, l_enhanced);
    
    // Build CLAHE-enhanced Lab for SEEDS input
    cv::Mat lab_enhanced;
    lab_img.copyTo(lab_enhanced);
    cv::insertChannel(l_enhanced, lab_enhanced, 0);
    
    cv::Mat seeds_input;
    cv::cvtColor(lab_enhanced, seeds_input, cv::COLOR_Lab2BGR);
    
    // --- Determine feature layers for Async Stats Override ---
    int mode = m_color_mode.load();
    cv::Mat feat_img;
    std::vector<std::string> names;
    if (mode == 0) {
        feat_img = input_mat;
        names = {"b", "g", "r", "sobel"};
    } else if (mode == 1) {
        cv::cvtColor(input_mat, feat_img, cv::COLOR_BGR2HLS_FULL);
        names = {"h", "l", "s", "sobel"};
    } else {
        feat_img = lab_img;
        names = {"l", "a", "b", "sobel"};
    }
    m_cached_names = names;
    
    // 3. Calculate Gradients from L-channel (use enhanced for better dark-range edges)
    cv::Mat grad_x, grad_y;
    cv::Sobel(l_enhanced, grad_x, CV_16S, 1, 0, 3);
    cv::Sobel(l_enhanced, grad_y, CV_16S, 0, 1, 3);

    double t1 = (double)cv::getTickCount();

    // Recreate SEEDS object only when dimensions or key params change
    if (!m_seeds || w != m_cached_width || h != m_cached_height || ch != m_cached_channels || num_sp != m_cached_num_superpixels || num_lev != m_cached_num_levels) 
    {
        m_seeds = cv::ximgproc::createSuperpixelSEEDS(w, h, ch, num_sp, num_lev);
        m_cached_width = w;
        m_cached_height = h;
        m_cached_channels = ch;
        m_cached_num_superpixels = num_sp;
        m_cached_num_levels = num_lev;
    }
    
    // Run SEEDS on contrast-enhanced image
    m_seeds->iterate(seeds_input, m_num_iterations.load());
    
    double t_seeds = (double)cv::getTickCount();

    // Get superpixel labels
    cv::Mat labels_mat;
    m_seeds->getLabels(labels_mat); // CV_32SC1
    
    int actual_num_sp = m_seeds->getNumberOfSuperpixels();
    
    // --- RAG Merging ---
    
    struct SpNode {
        double l = 0, a = 0, b = 0;
        double bins[4] = {0, 0, 0, 0}; // 4 orientation bins
        int count = 0;
    };
    
    // A strict weak ordering struct for edge sorting
    struct SpEdge {
        int u, v;
        float weight;
        bool operator<(const SpEdge& other) const { return weight < other.weight; }
    };
    
    // Flat seam accumulator: for 144 superpixels this is only 144*144*16 = 331KB (fits L2)
    struct SeamAccum {
        float sum_dl = 0, sum_da = 0, sum_db = 0;
        int count = 0;
    };
    
    std::vector<SpNode> nodes(actual_num_sp);
    std::vector<SpStats> stats(actual_num_sp);
    std::vector<SeamAccum> seam_flat(actual_num_sp * actual_num_sp);
    
    // Determine stripe count for parallel pixel loop
    int n_stripes = cv::getNumThreads();
    if (n_stripes < 1) n_stripes = 1;
    if (n_stripes > h) n_stripes = h;
    
    int rows_per_stripe = (h + n_stripes - 1) / n_stripes;
    
    // Per-stripe accumulators
    std::vector<std::vector<SpNode>> t_nodes(n_stripes, std::vector<SpNode>(actual_num_sp));
    std::vector<std::vector<SpStats>> t_stats(n_stripes, std::vector<SpStats>(actual_num_sp));
    std::vector<std::vector<SeamAccum>> t_seam(n_stripes, std::vector<SeamAccum>(actual_num_sp * actual_num_sp));
    
    // Parallel pixel loop: one stripe per parallel_for_ chunk
    cv::parallel_for_(cv::Range(0, n_stripes), [&](const cv::Range& range) {
        for (int stripe = range.start; stripe < range.end; stripe++)
        {
            auto& ln = t_nodes[stripe];
            auto& ls = t_stats[stripe];
            auto& lseam = t_seam[stripe];
            
            int y_start = stripe * rows_per_stripe;
            int y_end = std::min(y_start + rows_per_stripe, h);
            
            for (int y = y_start; y < y_end; y++) 
            {
                const int* label_ptr = labels_mat.ptr<int>(y);
                const cv::Vec3b* lab_ptr = lab_img.ptr<cv::Vec3b>(y);
                const cv::Vec3b* feat_ptr = feat_img.ptr<cv::Vec3b>(y);
                const short* gx_ptr = grad_x.ptr<short>(y);
                const short* gy_ptr = grad_y.ptr<short>(y);
                
                const int* label_down_ptr = (y < h - 1) ? labels_mat.ptr<int>(y + 1) : nullptr;
                const cv::Vec3b* lab_down_ptr = (y < h - 1) ? lab_img.ptr<cv::Vec3b>(y + 1) : nullptr;
                
                for (int x = 0; x < w; x++) 
                {
                    int lbl = label_ptr[x];
                    if (lbl < 0 || lbl >= actual_num_sp) 
                        continue;
                    
                    ln[lbl].l += lab_ptr[x][0];
                    ln[lbl].a += lab_ptr[x][1];
                    ln[lbl].b += lab_ptr[x][2];
                    
                    float gx = (float)gx_ptr[x];
                    float gy = (float)gy_ptr[x];
                    float agx = std::abs(gx);
                    float agy = std::abs(gy);
                    float m = agx + agy;
                    
                    int bin;
                    if (agx > 2.41f * agy)       bin = 0;
                    else if (agy > 2.41f * agx)  bin = 2;
                    else if ((gx > 0) == (gy > 0)) bin = 1;
                    else                          bin = 3;
                    
                    ln[lbl].bins[bin] += m;
                    ln[lbl].count++;
                    
                    double vals[4] = { (double)feat_ptr[x][0], (double)feat_ptr[x][1], (double)feat_ptr[x][2], (double)m };
                    ls[lbl].count += 1;
                    for(int c=0; c<4; c++) {
                        ls[lbl].sum[c] += vals[c];
                        ls[lbl].sq_sum[c] += vals[c] * vals[c];
                        if(vals[c] < ls[lbl].min_val[c]) ls[lbl].min_val[c] = vals[c];
                        if(vals[c] > ls[lbl].max_val[c]) ls[lbl].max_val[c] = vals[c];
                    }
                    
                    // Boundary seam: flat array indexed by (min_lbl * N + max_lbl)
                    if (x < w - 1) 
                    {
                        int right_lbl = label_ptr[x + 1];
                        if (lbl != right_lbl && right_lbl >= 0 && right_lbl < actual_num_sp) 
                        {
                            int u = std::min(lbl, right_lbl);
                            int v = std::max(lbl, right_lbl);
                            auto& sa = lseam[u * actual_num_sp + v];
                            sa.sum_dl += std::abs((float)lab_ptr[x][0] - (float)lab_ptr[x+1][0]);
                            sa.sum_da += std::abs((float)lab_ptr[x][1] - (float)lab_ptr[x+1][1]);
                            sa.sum_db += std::abs((float)lab_ptr[x][2] - (float)lab_ptr[x+1][2]);
                            sa.count++;
                        }
                    }
                    
                    if (label_down_ptr) 
                    {
                        int down_lbl = label_down_ptr[x];
                        if (lbl != down_lbl && down_lbl >= 0 && down_lbl < actual_num_sp) 
                        {
                            int u = std::min(lbl, down_lbl);
                            int v = std::max(lbl, down_lbl);
                            auto& sa = lseam[u * actual_num_sp + v];
                            sa.sum_dl += std::abs((float)lab_ptr[x][0] - (float)lab_down_ptr[x][0]);
                            sa.sum_da += std::abs((float)lab_ptr[x][1] - (float)lab_down_ptr[x][1]);
                            sa.sum_db += std::abs((float)lab_ptr[x][2] - (float)lab_down_ptr[x][2]);
                            sa.count++;
                        }
                    }
                }
            }
        }
    });
    
    // Merge per-stripe accumulators
    for (int t = 0; t < n_stripes; t++) 
    {
        for (int i = 0; i < actual_num_sp; i++) 
        {
            nodes[i].l += t_nodes[t][i].l;
            nodes[i].a += t_nodes[t][i].a;
            nodes[i].b += t_nodes[t][i].b;
            for(int b=0; b<4; ++b)
                nodes[i].bins[b] += t_nodes[t][i].bins[b];
            nodes[i].count += t_nodes[t][i].count;
            
            stats[i].count += t_stats[t][i].count;
            for(int c=0; c<4; c++) {
                stats[i].sum[c] += t_stats[t][i].sum[c];
                stats[i].sq_sum[c] += t_stats[t][i].sq_sum[c];
                if(t_stats[t][i].min_val[c] < stats[i].min_val[c]) stats[i].min_val[c] = t_stats[t][i].min_val[c];
                if(t_stats[t][i].max_val[c] > stats[i].max_val[c]) stats[i].max_val[c] = t_stats[t][i].max_val[c];
            }
        }
        
        // Merge seam (only upper triangle matters)
        for (int u = 0; u < actual_num_sp; u++) 
        {
            for (int v = u + 1; v < actual_num_sp; v++) 
            {
                int idx = u * actual_num_sp + v;
                seam_flat[idx].sum_dl += t_seam[t][idx].sum_dl;
                seam_flat[idx].sum_da += t_seam[t][idx].sum_da;
                seam_flat[idx].sum_db += t_seam[t][idx].sum_db;
                seam_flat[idx].count += t_seam[t][idx].count;
            }
        }
    }
    
    // Normalize nodes
    for (int i = 0; i < actual_num_sp; i++) 
    {
        if (nodes[i].count > 0) 
        {
            double inv_c = 1.0 / nodes[i].count;
            nodes[i].l *= inv_c;
            nodes[i].a *= inv_c;
            nodes[i].b *= inv_c;
            for(int b=0; b<4; ++b) 
                nodes[i].bins[b] *= inv_c;
        }
    }
    
    // --- Temporal smoothing of seam distances ---
    // Blend current boundary distances with previous frame to reduce flickering
    int seam_total = actual_num_sp * actual_num_sp;
    bool has_prev = (m_prev_seam_size == actual_num_sp && !m_prev_seam_dl.empty());
    
    const float alpha = 0.6f; // Current frame weight (0.6 = moderate smoothing)
    const float beta = 1.0f - alpha;
    
    if (has_prev) 
    {
        for (int u = 0; u < actual_num_sp; u++) 
        {
            for (int v = u + 1; v < actual_num_sp; v++) 
            {
                int idx = u * actual_num_sp + v;
                auto& sa = seam_flat[idx];
                
                if (sa.count > 0 && m_prev_seam_count[idx] > 0) 
                {
                    // Normalize current, blend with previous normalized values
                    float inv_cnt = 1.0f / sa.count;
                    float cur_dl = sa.sum_dl * inv_cnt;
                    float cur_da = sa.sum_da * inv_cnt;
                    float cur_db = sa.sum_db * inv_cnt;
                    
                    // Blend: store blended normalized values back
                    float blended_dl = alpha * cur_dl + beta * m_prev_seam_dl[idx];
                    float blended_da = alpha * cur_da + beta * m_prev_seam_da[idx];
                    float blended_db = alpha * cur_db + beta * m_prev_seam_db[idx];
                    
                    // Write back as sum with count=1 so edge builder sees normalized values
                    sa.sum_dl = blended_dl;
                    sa.sum_da = blended_da;
                    sa.sum_db = blended_db;
                    sa.count = 1;
                    
                    m_prev_seam_dl[idx] = blended_dl;
                    m_prev_seam_da[idx] = blended_da;
                    m_prev_seam_db[idx] = blended_db;
                    m_prev_seam_count[idx] = 1;
                }
                else if (sa.count > 0) 
                {
                    // No previous data for this edge, just normalize and cache
                    float inv_cnt = 1.0f / sa.count;
                    m_prev_seam_dl[idx] = sa.sum_dl * inv_cnt;
                    m_prev_seam_da[idx] = sa.sum_da * inv_cnt;
                    m_prev_seam_db[idx] = sa.sum_db * inv_cnt;
                    m_prev_seam_count[idx] = 1;
                    sa.sum_dl = m_prev_seam_dl[idx];
                    sa.sum_da = m_prev_seam_da[idx];
                    sa.sum_db = m_prev_seam_db[idx];
                    sa.count = 1;
                }
                else 
                {
                    m_prev_seam_count[idx] = 0;
                }
            }
        }
    } 
    else 
    {
        // First frame or dimension change: initialize cache
        m_prev_seam_dl.assign(seam_total, 0);
        m_prev_seam_da.assign(seam_total, 0);
        m_prev_seam_db.assign(seam_total, 0);
        m_prev_seam_count.assign(seam_total, 0);
        
        for (int u = 0; u < actual_num_sp; u++) 
        {
            for (int v = u + 1; v < actual_num_sp; v++) 
            {
                int idx = u * actual_num_sp + v;
                auto& sa = seam_flat[idx];
                if (sa.count > 0) 
                {
                    float inv_cnt = 1.0f / sa.count;
                    m_prev_seam_dl[idx] = sa.sum_dl * inv_cnt;
                    m_prev_seam_da[idx] = sa.sum_da * inv_cnt;
                    m_prev_seam_db[idx] = sa.sum_db * inv_cnt;
                    m_prev_seam_count[idx] = 1;
                    sa.sum_dl = m_prev_seam_dl[idx];
                    sa.sum_da = m_prev_seam_da[idx];
                    sa.sum_db = m_prev_seam_db[idx];
                    sa.count = 1;
                }
            }
        }
        m_prev_seam_size = actual_num_sp;
    }
    
    // Build edges from flat seam array (scan upper triangle only)
    std::vector<SpEdge> edges;
    edges.reserve(actual_num_sp * 6);
    
    float w_col = m_weight_color.load();
    float w_tex = m_weight_texture.load();
    float inv_scale_l = 100.0f / 255.0f;

    for (int u = 0; u < actual_num_sp; u++) 
    {
        for (int v = u + 1; v < actual_num_sp; v++) 
        {
            const auto& sa = seam_flat[u * actual_num_sp + v];
            if (sa.count == 0) continue;
            
            float inv_cnt = 1.0f / sa.count;
            float avg_dl = sa.sum_dl * inv_cnt * inv_scale_l;
            float avg_da = sa.sum_da * inv_cnt;
            float avg_db = sa.sum_db * inv_cnt;
            
            float color_dist = std::sqrt(avg_dl*avg_dl + avg_da*avg_da + avg_db*avg_db);
            
            float hist_dist_sq = 0;
            for(int b=0; b<4; ++b) 
            {
                float dbin = nodes[u].bins[b] - nodes[v].bins[b];
                hist_dist_sq += dbin * dbin;
            }
            
            float tex_dist = std::sqrt(hist_dist_sq);
            float weight = (w_col * color_dist) + (w_tex * tex_dist);
            edges.push_back({u, v, weight});
        }
    }
    
    // Sort edges by weight
    std::sort(edges.begin(), edges.end());
    
    // Felzenszwalb-style adaptive Union-Find
    std::vector<int> parent(actual_num_sp);
    std::vector<float> internal_diff(actual_num_sp, 0.0f); // max edge weight within component
    std::vector<int> comp_size(actual_num_sp, 1);
    for (int i = 0; i < actual_num_sp; i++) parent[i] = i;
    
    auto find_parent = [&parent](int i) {
        int root = i;
        while (root != parent[root]) root = parent[root];
        // Path compression
        int curr = i;
        while (curr != root) {
            int nxt = parent[curr];
            parent[curr] = root;
            curr = nxt;
        }
        return root;
    };
    
    // Merge with adaptive threshold (Felzenszwalb criterion)
    // k controls merge aggressiveness: larger k = more merging
    // A component's threshold = internal_diff + k / component_size
    // This means small/uniform components are strict, large/gradient components are tolerant
    float k = m_merge_thresh.load();
    for (const auto& edge : edges) 
    {
        int r_u = find_parent(edge.u);
        int r_v = find_parent(edge.v);
        if (r_u == r_v) continue;
        
        float tau_u = internal_diff[r_u] + k / comp_size[r_u];
        float tau_v = internal_diff[r_v] + k / comp_size[r_v];
        float min_tau = std::min(tau_u, tau_v);
        
        if (edge.weight <= min_tau) 
        {
            // Merge: update parent, size, and internal diff
            parent[r_u] = r_v;
            comp_size[r_v] += comp_size[r_u];
            internal_diff[r_v] = std::max({internal_diff[r_v], internal_diff[r_u], edge.weight});
            
            // Merge Stats
            stats[r_v].count += stats[r_u].count;
            for(int c=0; c<4; c++) {
                stats[r_v].sum[c] += stats[r_u].sum[c];
                stats[r_v].sq_sum[c] += stats[r_u].sq_sum[c];
                if(stats[r_u].min_val[c] < stats[r_v].min_val[c]) stats[r_v].min_val[c] = stats[r_u].min_val[c];
                if(stats[r_u].max_val[c] > stats[r_v].max_val[c]) stats[r_v].max_val[c] = stats[r_u].max_val[c];
            }
        }
    }
    
    // Flatten parents map
    for (int i = 0; i < actual_num_sp; i++) 
    {
        parent[i] = find_parent(i);
    }
    
    // Save state for async stats override
    m_cached_stats = std::move(stats);
    m_cached_parent = parent;
    m_cached_labels = labels_mat.clone();
    
    double t_rag = (double)cv::getTickCount();

    // 4. Render output boundary mask
    // We want regions to be white (255) and boundaries to be black (0) for contour extraction
    cv::Mat out_mask(h, w, CV_8UC1, cv::Scalar(255));
    
    for (int y = 0; y < h - 1; y++) 
    {
        const int* label_ptr = labels_mat.ptr<int>(y);
        const int* label_down_ptr = labels_mat.ptr<int>(y + 1);
        uchar* out_ptr = out_mask.ptr<uchar>(y);
        uchar* out_down_ptr = out_mask.ptr<uchar>(y + 1);
        
        for (int x = 0; x < w - 1; x++) 
        {
            int lbl = label_ptr[x];
            int p_lbl = parent[lbl];
            
            int right_lbl = label_ptr[x + 1];
            int down_lbl = label_down_ptr[x];
            
            // Check right
            if (p_lbl != parent[right_lbl]) {
                out_ptr[x] = 0;
                out_ptr[x + 1] = 0;
            }
            // Check down
            if (p_lbl != parent[down_lbl]) {
                out_ptr[x] = 0;
                out_down_ptr[x] = 0;
            }
        }
    }
    
    // Handle the last row and column boundaries if we want true solid borders
    // (A slight shortcut above misses the very last pixel but is usually fine for contours)

    out_mask.copyTo(m_threshold_output);
    
    double t_render = (double)cv::getTickCount();
    
    output = m_threshold_output;
    setMask(m_threshold_output);

    double t_total = (double)cv::getTickCount();
    double freq = cv::getTickFrequency();
    
    // Throttled timing output (once per second)
    static auto last_print = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_print).count() >= 1000) 
    {
        last_print = now;
        
        // Count final unique regions
        std::vector<int> unique_parents = parent;
        std::sort(unique_parents.begin(), unique_parents.end());
        int final_regions = std::unique(unique_parents.begin(), unique_parents.end()) - unique_parents.begin();

        std::cout << "[SEEDS+RAG] feat: " << (t1 - t0) / freq * 1000.0 << "ms"
                  << " seeds: " << (t_seeds - t1) / freq * 1000.0 << "ms"
                  << " rag: " << (t_rag - t_seeds) / freq * 1000.0 << "ms"
                  << " draw: " << (t_render - t_rag) / freq * 1000.0 << "ms"
                  << " total: " << (t_total - t0) / freq * 1000.0 << "ms"
                  << " (" << w << "x" << h << ") -> " << actual_num_sp << " merged to " << final_regions 
                  << std::endl;
    }
}

void ProcessorSEEDS::getPixStats(AnalysisData& data) 
{
    if (m_cached_labels.empty()) return;

    data.layer_names = m_cached_names;
    data.pix_channel_stats.assign(data.ncontours, std::vector<PixStats>(m_cached_names.size()));
    
    for (int i = 0; i < (int)data.ncontours; i++) 
    {
        int c_idx = data.contour_idx[i];
        if (data.contours[c_idx].empty()) continue;
        
        cv::Point pt = data.contours[c_idx].at<cv::Point>(0);
        pt.x = std::clamp(pt.x, 0, m_cached_labels.cols - 1);
        pt.y = std::clamp(pt.y, 0, m_cached_labels.rows - 1);
        
        int lbl = m_cached_labels.at<int>(pt.y, pt.x);
        if (lbl >= 0 && lbl < (int)m_cached_parent.size()) 
        {
            int p_lbl = m_cached_parent[lbl];
            const auto& s = m_cached_stats[p_lbl];
            for (size_t c = 0; c < m_cached_names.size(); c++) 
            {
                auto& ps = data.pix_channel_stats[i][c];
                ps.count = s.count;
                ps.sum = s.sum[c];
                ps.dev_sum = s.sq_sum[c];
                ps.min = s.min_val[c];
                ps.max = s.max_val[c];
                
                if (ps.count > 0) 
                {
                    ps.mean = ps.sum / ps.count;
                    double mean_sq = ps.dev_sum / ps.count;
                    ps.variance = mean_sq - (ps.mean * ps.mean);
                    if(ps.variance < 0) ps.variance = 0;
                }
            }
        }
    }
}

void ProcessorSEEDS::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::Mat labels_mat = m_cached_labels;
    std::vector<SpStats> stats = m_cached_stats;
    std::vector<int> parent = m_cached_parent;
    std::vector<std::string> names = m_cached_names;
    
    m_main_pool->enqueue([this, threshold_clone, labels_mat, stats, parent, names, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        data.layer_names = names;
        data.pix_channel_stats.assign(data.ncontours, std::vector<PixStats>(names.size()));
        
        for (int i = 0; i < (int)data.ncontours; i++) 
        {
            int c_idx = data.contour_idx[i];
            if (data.contours[c_idx].empty()) continue;
            
            cv::Point pt = data.contours[c_idx].at<cv::Point>(0);
            pt.x = std::clamp(pt.x, 0, labels_mat.cols - 1);
            pt.y = std::clamp(pt.y, 0, labels_mat.rows - 1);
            
            int lbl = labels_mat.at<int>(pt.y, pt.x);
            if(lbl >= 0 && lbl < (int)parent.size()) 
            {
                int p_lbl = parent[lbl];
                const auto& s = stats[p_lbl];
                for (size_t c = 0; c < names.size(); c++) 
                {
                    auto& ps = data.pix_channel_stats[i][c];
                    ps.count = s.count;
                    ps.sum = s.sum[c];
                    ps.dev_sum = s.sq_sum[c];
                    ps.min = s.min_val[c];
                    ps.max = s.max_val[c];
                    
                    if (ps.count > 0) 
                    {
                        ps.mean = ps.sum / ps.count;
                        double mean_sq = ps.dev_sum / ps.count;
                        ps.variance = mean_sq - (ps.mean * ps.mean);
                        if(ps.variance < 0) ps.variance = 0;
                    }
                }
            }
        }
        
        if (onComplete) onComplete(data);
    });
}
