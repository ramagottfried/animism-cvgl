#include "cv/processors/ProcessorTextureSynthesis.hpp"
#include <cstdlib>
#include <iostream>
#include <opencv2/imgproc.hpp>
#include "cvglTheadPool.hpp"

using namespace cv;
using namespace cv::dnn;
using namespace std;

ProcessorTextureSynthesis::ProcessorTextureSynthesis() {
    // The default model ships in the repo; resolve it against the repo root the launcher exports.
    const char* root = std::getenv("ANIMISM_ROOT");
    if (root && *root && !m_model_path.empty() && m_model_path[0] != '/') {
        m_model_path = std::string(root) + "/" + m_model_path;
    }
    if (!m_model_path.empty()) {
        loadModel(m_model_path);
    }
}

void ProcessorTextureSynthesis::reset() {
    // Clear history? 
}

void ProcessorTextureSynthesis::loadModel(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_net_mutex);
    m_model_loaded = false;
    try {
        if (path.empty()) {
            std::cerr << "\033[1;31m[TextureSynthesis] Error: Empty model path!\033[0m" << std::endl;
            return;
        }
        m_net = readNetFromONNX(path);
        m_net.setPreferableBackend(DNN_BACKEND_OPENCV);
        m_net.setPreferableTarget(DNN_TARGET_CPU); // Or OPENCL if available/stable
        
        m_model_path = path;
        m_model_loaded = true;
        std::cout << "\033[1;32m[TextureSynthesis] Loaded model: " << path << "\033[0m" << std::endl;
        
        // List layers for debug
        m_layer_names = m_net.getLayerNames();
        
        std::cout << "Layers (" << m_layer_names.size() << "): ";
        for(size_t i = 0; i < m_layer_names.size(); ++i) 
            std::cout << m_layer_names[i]  << std::endl;
        std::cout << std::endl;

        // Reset index if valid
        m_layer_index = 0;
        if (!m_layer_names.empty()) {
            m_layer_name = m_layer_names[0];
        }
        
    } catch (const cv::Exception& e) {
        std::cerr << "\033[1;31m[TextureSynthesis] Error loading model: " << e.what() << "\033[0m" << std::endl;
    }
}

void ProcessorTextureSynthesis::process(const UMat& input, UMat& output) {
    // Handle Model Reload
    if (m_reload_model) {
        loadModel(m_model_path_pending);
        m_reload_model = false;
    }
    
    std::unique_lock<std::mutex> lock(m_net_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        // std::cerr << "[ONNX] Mutex contention - skip frame" << std::endl;
        return;
    }
    
    if (m_net.empty()) {
        // Only print once per second to avoid spam
        static auto last_print = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_print).count() >= 1) {
            std::cerr << "\033[1;33m[ONNX] Network is empty - no model loaded\033[0m" << std::endl;
            last_print = now;
        }
        return;
    }

    if (input.empty()) {
        std::cerr << "\033[1;33m[ONNX] Input is empty\033[0m" << std::endl;
        return;
    }

    // Preprocessing
    int w = m_input_width;
    int h = m_input_height;
    
    // Resize to model input size
    cv::UMat resized_input;
    cv::resize(input, resized_input, Size(w, h));
    
    // Create Blob (NCHW)
    // Scale: 1/255.0 to normalize to 0-1 if that's what model expects?
    // User didn't specify, but typical StyleTransfer/TextureSynth models expect floats 0-1 or 0-255.
    // Let's assume standard 0-1 normalization for now or just pass raw if it handles it.
    // Actually, blobFromImage defaults to no scaling if scalefactor=1.0. 
    // Let's use 1.0 (0-255 range) first. If typical PyTorch, might need 1/255.
    // Let's default to Normalization [0,1].
    Mat blob = blobFromImage(resized_input, 1.0/255.0, Size(w, h), Scalar(0,0,0), false, false);
    
    m_net.setInput(blob);
    
    // Forward Pass
    Mat resultBlob;
    try {
        if (!m_layer_name.empty()) {
            // Debug: uncomment to trace layer issues
            // std::cout << "[ONNX] Forward layer: " << m_layer_name << std::endl;
            resultBlob = m_net.forward(m_layer_name);
        } else {
            resultBlob = m_net.forward();
        }
    } catch (const cv::Exception& e) {
        // Log the error so we know what's happening
        std::cerr << "\033[1;33m[ONNX] Forward failed for layer '" << m_layer_name << "': " << e.what() << "\033[0m" << std::endl;
        return;
    }
    
    // Post Processing: Convert Blob back to UMat
    if (resultBlob.empty()) {
        std::cerr << "\033[1;33m[ONNX] Empty result blob\033[0m" << std::endl;
        return;
    }
    
    // Check dimensions
    // NCHW: [1, Channels, Height, Width]
    if (resultBlob.dims != 4) {
        // Not a standard 4D blob - skip
        return;
    }
    
    int channels = resultBlob.size[1];
    int outH = resultBlob.size[2];
    int outW = resultBlob.size[3];
    
    // Validate
    if (channels <= 0 || outH <= 0 || outW <= 0) {
        return;
    }
    
    try {
        // Reshape to [C, H, W]
        Mat blob3d = resultBlob.reshape(1, {channels, outH, outW});
        
        int ch = m_channel.load();
        int mode = m_combine_mode.load();
        
        Mat out_f; // CV_32F output
        
        if (ch >= 0 && ch < channels) {
            // Single channel mode
            out_f = Mat(outH, outW, CV_32F, blob3d.ptr<float>(ch)).clone();
        } else {
            // Combined mode
            if (mode == 2) {
                // Argmax: which channel fires strongest per pixel
                Mat argmax_map = Mat::zeros(outH, outW, CV_32S);
                Mat max_val = Mat(outH, outW, CV_32F, blob3d.ptr<float>(0)).clone();
                
                for (int c = 1; c < channels; c++) {
                    Mat channel_slice(outH, outW, CV_32F, blob3d.ptr<float>(c));
                    for (int y = 0; y < outH; y++) {
                        float* max_ptr = max_val.ptr<float>(y);
                        int* arg_ptr = argmax_map.ptr<int>(y);
                        const float* ch_ptr = channel_slice.ptr<float>(y);
                        for (int x = 0; x < outW; x++) {
                            if (ch_ptr[x] > max_ptr[x]) {
                                max_ptr[x] = ch_ptr[x];
                                arg_ptr[x] = c;
                            }
                        }
                    }
                }
                // Normalize argmax to 0-1 range
                argmax_map.convertTo(out_f, CV_32F, 1.0 / std::max(1, channels - 1));
            } else if (mode == 1) {
                // Mean across channels
                out_f = Mat::zeros(outH, outW, CV_32F);
                for (int c = 0; c < channels; c++) {
                    Mat channel_slice(outH, outW, CV_32F, blob3d.ptr<float>(c));
                    out_f += channel_slice;
                }
                out_f /= (float)channels;
            } else {
                // Max across channels (original behavior)
                out_f = Mat::zeros(outH, outW, CV_32F);
                for (int c = 0; c < channels; c++) {
                    Mat channel_slice(outH, outW, CV_32F, blob3d.ptr<float>(c));
                    cv::max(out_f, channel_slice, out_f);
                }
            }
        }
        
        // Spatial blur
        float blur_s = m_blur_sigma.load();
        if (blur_s > 0.5f) {
            int ksize = (int)(blur_s * 6) | 1;
            cv::GaussianBlur(out_f, out_f, cv::Size(ksize, ksize), blur_s, blur_s);
        }
        
        // Normalize to 0-255
        double minVal, maxVal;
        cv::minMaxLoc(out_f, &minVal, &maxVal);
        
        Mat out8u;
        if (maxVal - minVal > 1e-6) {
            double scale = 255.0 / (maxVal - minVal);
            out_f.convertTo(out8u, CV_8U, scale, -minVal * scale);
        } else {
            out_f.convertTo(out8u, CV_8U, 255.0);
        }
        
        // Apply histogram equalization for auto-contrast boost
        cv::equalizeHist(out8u, out8u);
        
        // Apply output scale as a contrast boost
        if (m_output_scale != 1.0f) {
            out8u.convertTo(out8u, CV_8U, m_output_scale.load());
        }
        
        // Resize to input dimensions for display AND contour compatibility
        cv::resize(out8u, out8u, cv::Size(m_input_width, m_input_height), 0, 0, cv::INTER_LINEAR);
        
        out8u.copyTo(m_display_output);
        m_display_output.copyTo(m_last_output);

        // Threshold for Contour Detection
        int thresh = m_threshold.load();
        if (thresh > 0) {
            cv::threshold(m_display_output, m_threshold_output, thresh, 255, cv::THRESH_BINARY);
        } else {
            m_display_output.copyTo(m_threshold_output);
        }
        output = m_threshold_output;
        setMask(m_display_output);
    } catch (const cv::Exception& e) {
        std::cerr << "\033[1;33m[TextureSynthesis] Layer output error: " << e.what() << "\033[0m" << std::endl;
    }
}

void ProcessorTextureSynthesis::getPixStats(AnalysisData& data) {
    if (m_last_output.empty()) return;
    
    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    layers.push_back(m_last_output);
    names.push_back("synthesis");
    
    measureStats(data, layers, names);
}

void ProcessorTextureSynthesis::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    cv::UMat threshold_clone = m_threshold_output.clone();
    
    m_main_pool->enqueue([this, threshold_clone, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        std::vector<cv::UMat> layers = { threshold_clone }; 
        std::vector<std::string> names = { "synthesis_thresh" };
        measureStats(data, layers, names);
        
        if (onComplete) onComplete(data);
    });
}
