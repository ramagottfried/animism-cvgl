#pragma once

#include "params/IControllable.hpp"
#include "cv/AnalysisData.hpp"
#include <opencv2/core.hpp>
#include <string>
#include <functional>
#include <set>
#include <vector>

/**
 * @class ICVProcessor
 * @brief One CV analysis strategy (ProcessorBasic, ProcessorCanny, ProcessorDenseFlow, ...): turns
 * each camera frame into the image contours are found in and the layers their pixel stats are
 * measured over (analysisInput), and owns its own parameters and state. Finding, measuring and
 * tracking the contours is ContourSet's.
 */
class ICVProcessor : public IControllable {
    friend class CVPipeline;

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
     * @brief True when /cv/process refuses this processor beside others: its image is not the
     * camera frame's size, so its layers fit no other processor's contours.
     */
    virtual bool runsAlone() const { return false; }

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

public:
    /**
     * @brief The three channels of `bgr` in color_mode's space (0 = BGR, 1 = HLS, 2 = Lab), then the
     * focus layers of its gray. Empty when `bgr` is. Converts, so it belongs in
     * AnalysisInput::layers.
     */
    static std::vector<StatLayer> colorLayers(const cv::UMat& bgr, int color_mode);

protected:
    /**
     * @brief Appends the two layers focus(i) is computed from: "edge_strength" (Gx^2 + Gy^2,
     * per-pixel derivatives) and "intensity" (gray itself). gray must be unblurred, single channel.
     */
    static void appendFocusLayers(const cv::UMat& gray, std::vector<StatLayer>& layers);

    /**
     * @brief What one frame's analysis needs, handed from the processor to the worker thread.
     */
    struct AnalysisInput {
        cv::UMat threshold; // contours are found in this; empty = nothing to do
        // Makes the layers the contours' pixel stats are measured over, on the analysis thread;
        // empty = no stats. color_mode is /cv/color_mode, for a processor with color
        // layers (colorLayers).
        std::function<std::vector<StatLayer>(int color_mode)> layers;
    };

    /**
     * @brief Hand over this frame's buffers. Called by CVPipeline::analyzeFrame on the submitting
     * (camera) thread, under CVPipeline's submit lock, right after preprocess.
     *
     * Return an empty input (`{}`) when there is no threshold image, WITHOUT moving any other
     * member out: a skipped frame must leave the processor's buffers as they were.
     */
    virtual AnalysisInput analysisInput() = 0;
};
