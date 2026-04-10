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

    // 1. Calculate Lab Color (only conversion needed)
    cv::Mat lab_img;
    cv::cvtColor(input_mat, lab_img, cv::COLOR_BGR2Lab);
    
    // 2. Calculate Gradients from Lab L-channel (skip separate gray conversion)
    cv::Mat l_channel, grad_x, grad_y;
    cv::extractChannel(lab_img, l_channel, 0);
    cv::Sobel(l_channel, grad_x, CV_16S, 1, 0, 3);
    cv::Sobel(l_channel, grad_y, CV_16S, 0, 1, 3);
    // No cartToPolar — we compute bins directly from grad_x/grad_y in the pixel loop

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
    
    // Run SEEDS (needs 3-channel input)
    m_seeds->iterate(input_mat, m_num_iterations.load());
    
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
    
    std::vector<SpNode> nodes(actual_num_sp);
    
    // A strict weak ordering struct for edge sorting
    struct SpEdge {
        int u, v;
        float weight;
        bool operator<(const SpEdge& other) const { return weight < other.weight; }
    };
    
    // Accumulate raw edges to avoid an O(V^2) adjacency matrix sweep
    std::vector<uint32_t> raw_edges;
    raw_edges.reserve(130000); // Heuristic pre-allocation to prevent reallocs
    
    // Single pass to accumulate features and get adjacency
    for (int y = 0; y < h; y++) 
    {
        const int* label_ptr = labels_mat.ptr<int>(y);
        const cv::Vec3b* lab_ptr = lab_img.ptr<cv::Vec3b>(y);
        const short* gx_ptr = grad_x.ptr<short>(y);
        const short* gy_ptr = grad_y.ptr<short>(y);
        
        const int* label_down_ptr = (y < h - 1) ? labels_mat.ptr<int>(y + 1) : nullptr;
        
        for (int x = 0; x < w; x++) 
        {
            int lbl = label_ptr[x];
            if (lbl < 0 || lbl >= actual_num_sp) 
                continue;
            
            nodes[lbl].l += lab_ptr[x][0];
            nodes[lbl].a += lab_ptr[x][1];
            nodes[lbl].b += lab_ptr[x][2];
            
            // Compute magnitude (L1 norm, no sqrt) and orientation bin directly from Sobel
            float gx = (float)gx_ptr[x];
            float gy = (float)gy_ptr[x];
            float agx = std::abs(gx);
            float agy = std::abs(gy);

            float m = agx + agy; // L1 norm: avoids 914K sqrt calls
            
            // Fast 4-bin orientation: use abs(gx) vs abs(gy) and sign
            int bin;
            if (agx > 2.41f * agy)       bin = 0; // ~horizontal gradient (0°)
            else if (agy > 2.41f * agx)  bin = 2; // ~vertical gradient (90°)
            else if ((gx > 0) == (gy > 0)) bin = 1; // 45°
            else                          bin = 3; // 135°
            
            nodes[lbl].bins[bin] += m;
            
            nodes[lbl].count++;
            
            // Topologically, we just record all adjacent pairs.
            if (x < w - 1) 
            {
                int right_lbl = label_ptr[x + 1];
                if (lbl != right_lbl && right_lbl >= 0 && right_lbl < actual_num_sp) 
                {
                    int u = std::min(lbl, right_lbl);
                    int v = std::max(lbl, right_lbl);
                    raw_edges.push_back((uint32_t(u) << 16) | uint32_t(v));
                }
            }
            
            if (label_down_ptr) 
            {
                int down_lbl = label_down_ptr[x];
                if (lbl != down_lbl && down_lbl >= 0 && down_lbl < actual_num_sp) 
                {
                    int u = std::min(lbl, down_lbl);
                    int v = std::max(lbl, down_lbl);
                    raw_edges.push_back((uint32_t(u) << 16) | uint32_t(v));
                }
            }
        }
    }
    
    // Normalize nodes (using multiplication for speed)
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
    
    // Sort and deduplicate raw edges
    std::sort(raw_edges.begin(), raw_edges.end());
    raw_edges.erase(std::unique(raw_edges.begin(), raw_edges.end()), raw_edges.end());

    // Build unique edges 
    std::vector<SpEdge> edges;
    edges.reserve(raw_edges.size());
    
    float w_col = m_weight_color.load();
    float w_tex = m_weight_texture.load();
    float inv_scale_l = 100.0f / 255.0f;

    for (uint32_t e : raw_edges) 
    {
        int u = e >> 16;
        int v = e & 0xFFFF;
        
        // Euclidean distance of features
        // OpenCV's 8-bit Lab space scales L by 255/100. We must unscale dl 
        // to get a perceptually uniform Euclidean distance (Delta E 76).
        float dl = (nodes[u].l - nodes[v].l) * inv_scale_l;
        float da = nodes[u].a - nodes[v].a;
        float db = nodes[u].b - nodes[v].b;
        
        float hist_dist_sq = 0;
        for(int b=0; b<4; ++b) 
        {
            float dbin = nodes[u].bins[b] - nodes[v].bins[b];
            hist_dist_sq += dbin * dbin;
        }
        
        float color_dist = std::sqrt(dl*dl + da*da + db*db);
        float tex_dist = std::sqrt(hist_dist_sq);
        
        float weight = (w_col * color_dist) + (w_tex * tex_dist);
        edges.push_back({u, v, weight});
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
        }
    }
    
    // Flatten parents map
    for (int i = 0; i < actual_num_sp; i++) 
    {
        parent[i] = find_parent(i);
    }
    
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

void ProcessorSEEDS::getPixStats(AnalysisData& data) {
    if (m_color_src.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    cv::UMat color_clone = m_color_src.clone();
    computeFeatureLayers(color_clone, m_color_mode.load(), layers, names);
    
    measureStats(data, layers, names);
}

void ProcessorSEEDS::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    // Optimization: MOVE data instead of cloning
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::UMat color_src = std::move(m_color_src);
    
    int mode = m_color_mode.load();
    
    m_main_pool->enqueue([this, threshold_clone, color_src, mode, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        if (!color_src.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            computeFeatureLayers(color_src, mode, layers, names);
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
