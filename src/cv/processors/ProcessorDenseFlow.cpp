#include "cv/processors/ProcessorDenseFlow.hpp"
#include <opencv2/imgproc.hpp>
#include <opencv2/highgui.hpp> // for drawing?
#include "cvglTheadPool.hpp"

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
    cvtColor(m_resized, gray, COLOR_RGB2GRAY);
    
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
        // Initialize output with black/zeros matching size
        output = UMat::zeros(flow_input.size(), CV_8U);
        m_display_output = output;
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
    
    // Sobel (Calculated on raw gray in legacy)
    Sobel(gray, m_sob, CV_32F, 1, 1);
    
    // Output for contours
    output = m_threshold_output;
    
    // Visualization: Draw flow?
    m_display_output = m_threshold_output;
    setMask(m_display_output);
}

void ProcessorDenseFlow::getPixStats(AnalysisData& data) {
    if (m_flow.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    // Split flow into x, y
    std::vector<cv::UMat> flow_vec;
    split(m_flow, flow_vec);
    
    layers.push_back(flow_vec[0]);
    names.push_back("flow_x");
    
    layers.push_back(flow_vec[1]);
    names.push_back("flow_y");
    
    // Also calculate magnitude for stats? 
    // Usually helpful.
    cv::UMat mag, angle;
    cartToPolar(flow_vec[0], flow_vec[1], mag, angle, true);
    layers.push_back(mag);
    names.push_back("magnitude");
    
    if (!m_sob.empty()) {
        layers.push_back(m_sob);
        names.push_back("sobel");
    }
    
    measureStats(data, layers, names);
}

void ProcessorDenseFlow::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    // Optimization: MOVE data instead of cloning.
    // m_prev_frame maintains history, so moving these results is safe.
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::UMat flow = std::move(m_flow);
    cv::UMat sob = std::move(m_sob);
    
    m_main_pool->enqueue([this, threshold_clone, flow, sob, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        if (!flow.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            std::vector<cv::UMat> flow_vec;
            cv::split(flow, flow_vec);
            
            layers.push_back(flow_vec[0]);
            names.push_back("flow_x");
            
            layers.push_back(flow_vec[1]);
            names.push_back("flow_y");
            
            cv::UMat mag, angle;
            cv::cartToPolar(flow_vec[0], flow_vec[1], mag, angle, true);
            layers.push_back(mag);
            names.push_back("magnitude");
            
            if (!sob.empty()) {
                layers.push_back(sob);
                names.push_back("sobel");
            }
            
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
