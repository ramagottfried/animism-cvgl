#pragma once

#include "IControllable.hpp"
#include "cvglAnalysisData.hpp"
#include "cv/CvTexSet.hpp"
#include <opencv2/core.hpp>
#include <string>
#include <functional>
#include <chrono>
#include <set>
#include <vector>

class ThreadPool;

/**
 * @class ICVProcessor
 * @brief Interface for computer vision preprocessing strategies.
 * 
 * Each processor implements a specific algorithm (Standard, Background Diff, Canny, Optical Flow)
 * and manages its own parameters and state.
 */
class ICVProcessor : public IControllable {
public:
    virtual ~ICVProcessor() = default;

    /**
     * @brief Apply the processing algorithm to the input frame.
     * @param input The raw input frame (usually grayscale or color, depending on needs).
     * @param output The processed frame (usually binary or grayscale) ready for contour analysis.
     */
    virtual void process(const cv::UMat& input, cv::UMat& output) = 0;

    /**
     * @brief Get the unique name of this processor (e.g. "Basic", "Difference").
     */
    virtual std::string getName() const = 0;

    /**
     * @brief Optional reset for stateful processors (e.g. background subtraction).
     */
    virtual void reset() {}

    /**
     * @brief The textures this processor may publish besides "mask" (names without "cv_").
     */
    virtual std::vector<std::string> texNames() const { return {"display"}; }

    /**
     * @brief Calls process(), then returns the in-use textures it published. `out` is also
     * published as "mask" when in use. Each tex is a fresh copy, so it is never overwritten by a
     * later frame.
     */
    CvTexMap run(const cv::UMat& in, cv::UMat& out, const std::set<std::string>& texturesInUse);

protected:
    /**
     * @brief Publish a named image from inside process(). Does nothing outside run(), when `name`
     * is not in use, or when `img` is empty. An undeclared name or an image that is not
     * CV_8UC1 / CV_8UC3 is refused with a warning (once per name).
     */
    void publish(const std::string& name, const cv::UMat& img);

private:
    void publishImpl(const std::string& name, const cv::UMat& img, bool declared);
    // Set by run() for the duration of process(); null otherwise. Camera thread only.
    const std::set<std::string>* m_publish_in_use = nullptr;
    CvTexMap* m_publish_out = nullptr;
    std::set<std::string> m_publish_warned; // read only by publish()

protected:
    /**
     * @brief Per-contour statistics of each layer over the contour's filled area.
     * @param mask optional CV_8U, same size as the layers. A layer whose masked[l] is true counts
     *        only the contour's pixels where mask != 0 (its stats are 0 if there are none); every
     *        other layer counts the whole filled contour. masked empty = no layer masked.
     */
    void measureStats(AnalysisData& data, const std::vector<cv::UMat>& layers,
                      const std::vector<std::string>& names, const cv::UMat& mask = cv::UMat(),
                      const std::vector<bool>& masked = {});
    
    /**
     * @brief Feature layers for measureStats: the three channels of `color`, named for the space
     * `color_mode` says it is ALREADY in (0=BGR, 1=HLS, 2=Lab), then the focus layers of `gray`
     * (appendFocusLayers). Converts nothing: colorStats converts on the analysis worker, and a
     * processor that already works in a color space passes the image it has.
     */
    void computeFeatureLayers(const cv::UMat& color, const cv::UMat& gray, int color_mode,
                              std::vector<cv::UMat>& out_layers, std::vector<std::string>& out_names);

    /**
     * @brief Appends the two layers focus(i) is computed from: "edge_strength" (Gx^2 + Gy^2,
     * per-pixel derivatives) and "intensity" (gray itself). gray must be unblurred, single channel.
     */
    static void appendFocusLayers(const cv::UMat& gray, std::vector<cv::UMat>& out_layers, std::vector<std::string>& out_names);

public:
    /**
     * @brief Analyze the frame last handed to process(), on the main thread pool.
     *
     * Takes the processor's job (takeAnalysisJob), then on a worker: finds contours in the job's
     * threshold image, runs the job's stats callback, and calls onComplete with the result.
     * Does nothing when there is no pool or no threshold image.
     */
    void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete);

    /**
     * @brief "Slow Path" analysis running on worker thread.
     * Performs parallel geometry extraction (Moments, Hull) and ID tracking.
     */
    void analysisThread(AnalysisData& data);

    /**
     * @brief Inject thread pools for async and parallel processing.
     */
    void setThreadPools(ThreadPool* main_pool, ThreadPool* contour_pool);

    /**
     * @brief Set the tracking radius for object association.
     * @param radius The new tracking radius.
     */
    virtual void setTrackRadius(double radius) { m_track_radius = radius; }

    /**
     * @brief Reset tracking history.
     */
    void resetTracking();

protected:
    /**
     * @brief What one frame's analysis needs, handed from the processor to the worker thread.
     */
    struct AnalysisJob {
        cv::UMat threshold;                        // contours are found in this; empty = nothing to do
        std::function<void(AnalysisData &)> stats; // fills pixel stats, runs on the worker
    };

    /**
     * @brief Hand over this frame's buffers. Called on the thread that calls analyzeAsync.
     *
     * Return an empty job (`{}`) when there is no threshold image, WITHOUT moving any other
     * member out: a skipped frame must leave the processor's buffers as they were.
     */
    virtual AnalysisJob takeAnalysisJob() = 0;

    /**
     * @brief The usual stats callback: converts the BGR color_src to color_mode's space and its
     * gray on the analysis worker, then measures computeFeatureLayers per contour. A no-op when
     * color_src is empty.
     */
    std::function<void(AnalysisData &)> colorStats(cv::UMat color_src, int color_mode);

    /**
     * @brief Shared analysis logic - derived classes can call this.
     * Performs findContours, hull, defects, etc.
     */
    AnalysisData analyzeContour(
        cv::UMat threshold,
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only);

    // Thread Pools (Injected)
    ThreadPool* m_main_pool = nullptr;
    ThreadPool* m_contour_pool = nullptr;

    // Tracking State
    AnalysisData m_prev_data;
    std::vector<int> m_id_used;
    std::mutex m_track_lock;
    
    // Tracking Parameters (Internal default for now, could be exposed)
    double m_track_radius = 0.2;
    const size_t m_maxIDs = 2048;
};
