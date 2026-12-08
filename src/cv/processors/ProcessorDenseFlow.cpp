#include "cv/processors/ProcessorDenseFlow.hpp"
#include <opencv2/imgproc.hpp>
#include <opencv2/highgui.hpp> // for drawing?
#include "utils/ThreadPool.hpp"

using namespace cv;
using namespace std;

ProcessorDenseFlow::ProcessorDenseFlow() {
    m_dense_flow = DISOpticalFlow::create(DISOpticalFlow::PRESET_ULTRAFAST);
    m_current_preset = 0;
    
    int er = m_erosion_size.load();
    int di = m_dilation_size.load();

    m_er_element = getStructuringElement(MORPH_RECT, 
        Size(2 * er + 1, 2 * er + 1), Point(er, er));
        
    m_di_element = getStructuringElement(MORPH_RECT, 
        Size(2 * di + 1, 2 * di + 1), Point(di, di));
}

void ProcessorDenseFlow::reset() {
    m_prev_frame.release();
}

void ProcessorDenseFlow::setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size) {
    if (new_size < 0) new_size = 0;
    if (new_size > 20) new_size = 20;

    if (target_size_atomic.load() == new_size) return;

    target_size_atomic = new_size;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    target_mat = getStructuringElement(MORPH_RECT, 
        Size(2 * new_size + 1, 2 * new_size + 1), Point(new_size, new_size));
}

void ProcessorDenseFlow::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    input.copyTo(m_resized);
    cv::UMat gray;
    cvtColor(m_resized, gray, COLOR_BGR2GRAY);
    
    // Blur handles noise which optical flow hates
    cv::UMat blur;
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; 
    GaussianBlur(gray, blur, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());

    // 4. Morphology on input?
    // 5. Morphology
    int er_sz = m_erosion_size.load();
    int di_sz = m_dilation_size.load();
    
    cv::Mat local_er, local_di;

    {
        // Lock for morphology kernel usage
        std::lock_guard<std::mutex> lock(m_mutex);
        if (er_sz > 0) local_er = m_er_element;
        if (di_sz > 0) local_di = m_di_element;
    }
    
    // Perform operations OUTSIDE the lock to decrease contention
    if (er_sz > 0) erode(blur, blur, local_er);
    if (di_sz > 0) dilate(blur, blur, local_di);

    // Use blurred image for better flow stability
    cv::UMat flow_input = blur;
    
    // Handle Preset Change
    int desired_preset = m_preset.load();
    if (desired_preset != m_current_preset) {
        if (m_dense_flow) {
            // Re-create to apply preset
            m_dense_flow = DISOpticalFlow::create(desired_preset);
            m_current_preset = desired_preset;
            // Also need to reset history usually for DIS?
            m_prev_frame.release(); 
        }
    }
    
    // Fix Crash: Resolution Change detection
    if (m_prev_frame.empty() || m_prev_frame.size() != flow_input.size()) {
        m_prev_frame = flow_input.clone();
        // Cannot compute flow on first frame or size mismatch
        output = UMat::zeros(flow_input.size(), CV_8U);
        m_display_output = output;
        m_threshold_output = output;
        return;
    }

    // Calc Flow
    // Use member m_flow
    m_dense_flow->calc(m_prev_frame, flow_input, m_flow);
    m_prev_frame = flow_input.clone();

    // Calculate Magnitude for thresholding (Motion Segmentation)
    vector<UMat> flow_vec;
    split(m_flow, flow_vec);
    
    UMat dist, angle;
    cartToPolar(flow_vec[0], flow_vec[1], dist, angle, true);
    
    // Scale for visualization/thresholding?
    // dist is float. Convert to 8U for thresholding.
    cv::UMat mag_gray;
    dist.convertTo(mag_gray, CV_8U, 1.0); 
    
    // Apply threshold to magnitude to get binary mask of "moving things"
    threshold(mag_gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    // Unblurred gray, for the focus layers
    m_gray = gray;
    
    // Output for contours
    output = m_threshold_output;
    
    // Visualization: Draw flow?
    m_display_output = m_threshold_output;
    publish("display", m_display_output);
}

ICVProcessor::AnalysisInput ProcessorDenseFlow::analysisInput()
{
    if (m_threshold_output.empty()) return {};

    cv::UMat flow = std::move(m_flow);
    cv::UMat gray = std::move(m_gray);
    // The motion mask the contours are found in (magnitude above /thresh). A contour is measured
    // filled, so without it a moving outline's still interior (smooth surfaces show almost no
    // flow) would dilute the flow stats. Shared, not copied: process() allocates a new one.
    cv::UMat moving = m_threshold_output;

    return {std::move(m_threshold_output), [this, flow, gray, moving](AnalysisData &data) mutable {
        if (!flow.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            computeFlowLayers(flow, layers, names);

            // The five flow layers average over the moving pixels only; the focus layers over the
            // whole contour.
            const size_t n_flow = layers.size();
            if (!gray.empty()) appendFocusLayers(gray, layers, names);
            std::vector<bool> masked(layers.size(), false);
            std::fill(masked.begin(), masked.begin() + n_flow, true);

            measureStats(data, layers, names, moving, masked);
        }
    }};
}

void ProcessorDenseFlow::computeFlowLayers(const cv::UMat& flow, std::vector<cv::UMat>& out_layers,
                                           std::vector<std::string>& out_names)
{
    std::vector<cv::UMat> flow_vec;
    cv::split(flow, flow_vec);

    // Flow in the contours' frame: fraction of the frame per frame, y up (centroid_x/y are
    // x / width and 1 - y / height). A blob translating as one piece then has mean flow
    // equal to its delta_centroid_x/y.
    const double w = flow.cols, h = flow.rows;
    cv::UMat flow_x, flow_y;
    flow_vec[0].convertTo(flow_x, -1, 1.0 / w);
    flow_vec[1].convertTo(flow_y, -1, -1.0 / h);
    out_layers.push_back(flow_x);
    out_names.push_back("flow_x");
    out_layers.push_back(flow_y);
    out_names.push_back("flow_y");

    // Same units as delta_centroid_dist.
    cv::UMat mag;
    cv::magnitude(flow_x, flow_y, mag);
    out_layers.push_back(mag);
    out_names.push_back("magnitude");

    // Divergence and curl, from the pixel-space flow so they are isotropic whatever the
    // frame's aspect. Both are per frame and independent of the CV resolution. Sobel
    // ksize 3 with scale 1/8 is a per-pixel derivative. Image y is down, so in the y-up
    // frame curl = dfx/dy - dfy/dx (image derivatives): positive = counter-clockwise.
    cv::UMat dfx_dx, dfx_dy, dfy_dx, dfy_dy;
    cv::Sobel(flow_vec[0], dfx_dx, CV_32F, 1, 0, 3, 1.0 / 8);
    cv::Sobel(flow_vec[0], dfx_dy, CV_32F, 0, 1, 3, 1.0 / 8);
    cv::Sobel(flow_vec[1], dfy_dx, CV_32F, 1, 0, 3, 1.0 / 8);
    cv::Sobel(flow_vec[1], dfy_dy, CV_32F, 0, 1, 3, 1.0 / 8);
    cv::UMat divergence, curl;
    cv::add(dfx_dx, dfy_dy, divergence);
    cv::subtract(dfx_dy, dfy_dx, curl);
    out_layers.push_back(divergence);
    out_names.push_back("divergence");
    out_layers.push_back(curl);
    out_names.push_back("curl");
}
