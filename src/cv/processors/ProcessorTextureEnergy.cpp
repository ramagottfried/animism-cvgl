#include "cv/processors/ProcessorTextureEnergy.hpp"
#include "cvglTheadPool.hpp"
#include <iostream>

using namespace cv;
using namespace std;

ProcessorTextureEnergy::ProcessorTextureEnergy() {
}

std::vector<Parameter> ProcessorTextureEnergy::getParameters() {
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
        "/texture/sigma", "Gaussian sigma for texture scale (small=fine, large=coarse).", 
        [this](const auto& v) { m_sigma = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_sigma.load(); }, nullptr, 1.0f, 100.0f
    });

    params.push_back({
        "/thresh", "Variance threshold for texture detection.", 
        [this](const auto& v) { m_thresh = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_thresh.load(); }, nullptr, 0.0f, 255.0f
    });
    
    params.push_back({
        "/invert", "Invert the threshold (0=texture regions, 1=smooth regions).", 
        [this](const auto& v) { m_invert = v.getInt() > 0; },
        ::ParamType::BOOLEAN,
        [this]() { return m_invert.load() ? 1.0f : 0.0f; }
    });
    
    params.push_back({
        "/erosion", "Erosion size.", 
        [this](const auto& v) { m_erosion_size = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_erosion_size.load(); }, 0.0f, 10.0f
    });
    
    params.push_back({
        "/dilation", "Dilation size.", 
        [this](const auto& v) { m_dilation_size = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_dilation_size.load(); }, 0.0f, 10.0f
    });
    
    return params;
}

void ProcessorTextureEnergy::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    // 1. Cache the input
    input.copyTo(m_color_src);
    
    double t0 = (double)cv::getTickCount();

    // 2. Convert to grayscale
    cv::UMat gray;
    cvtColor(input, gray, COLOR_RGB2GRAY);
    
    // 3. Compute local variance: Var(I) = E[I²] - E[I]²
    cv::UMat gray_f;
    gray.convertTo(gray_f, CV_32F);
    
    float sigma = m_sigma.load();
    int ksize = (int)(sigma * 6) | 1; // ensure odd
    
    // E[I]
    cv::UMat mean_I;
    GaussianBlur(gray_f, mean_I, Size(ksize, ksize), sigma, sigma);
    
    // E[I²]
    cv::UMat gray_sq;
    multiply(gray_f, gray_f, gray_sq);
    cv::UMat mean_Isq;
    GaussianBlur(gray_sq, mean_Isq, Size(ksize, ksize), sigma, sigma);
    
    // Var = E[I²] - E[I]²
    cv::UMat mean_I_sq;
    multiply(mean_I, mean_I, mean_I_sq);
    
    cv::UMat variance;
    subtract(mean_Isq, mean_I_sq, variance);
    
    // Clamp negative values (numerical noise)
    max(variance, 0.0f, variance);
    
    // Take sqrt for standard deviation (more perceptually linear)
    cv::UMat stddev;
    cv::sqrt(variance, stddev);
    
    // Convert to 8-bit for display and threshold
    cv::UMat energy_8u;
    stddev.convertTo(energy_8u, CV_8U, 1.0);
    
    double t1 = (double)cv::getTickCount();

    // 4. Threshold
    cv::UMat thresh_out;
    if (m_invert.load()) {
        threshold(energy_8u, thresh_out, m_thresh.load(), 255, THRESH_BINARY_INV);
    } else {
        threshold(energy_8u, thresh_out, m_thresh.load(), 255, THRESH_BINARY);
    }
    
    // 5. Morphology
    int er_sz = m_erosion_size.load();
    int di_sz = m_dilation_size.load();
    
    if (er_sz > 0) {
        cv::Mat er_element = getStructuringElement(MORPH_RECT, 
            Size(2 * er_sz + 1, 2 * er_sz + 1), Point(er_sz, er_sz));
        erode(thresh_out, thresh_out, er_element);
    }
    if (di_sz > 0) {
        cv::Mat di_element = getStructuringElement(MORPH_RECT, 
            Size(2 * di_sz + 1, 2 * di_sz + 1), Point(di_sz, di_sz));
        dilate(thresh_out, thresh_out, di_element);
    }
    
    thresh_out.copyTo(m_threshold_output);
    
    double t2 = (double)cv::getTickCount();
    
    output = m_threshold_output;
    setMask(energy_8u); // show the raw texture energy map
    
    double t3 = (double)cv::getTickCount();
    double freq = cv::getTickFrequency();
    
    static auto last_print = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_print).count() >= 1000) {
        last_print = now;
        std::cout << "[TexEnergy] variance: " << (t1 - t0) / freq * 1000.0 << "ms"
                  << "  thresh+morph: " << (t2 - t1) / freq * 1000.0 << "ms"
                  << "  total: " << (t3 - t0) / freq * 1000.0 << "ms"
                  << "  (" << input.cols << "x" << input.rows << ")"
                  << std::endl;
    }
}

void ProcessorTextureEnergy::getPixStats(AnalysisData& data) {
    if (m_color_src.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    cv::UMat color_clone = m_color_src.clone();
    computeFeatureLayers(color_clone, m_color_mode.load(), layers, names);
    
    measureStats(data, layers, names);
}

void ProcessorTextureEnergy::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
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
