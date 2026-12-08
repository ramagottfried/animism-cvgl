#pragma once

#include <opencv2/core/utility.hpp>
#include <string>
#include <functional>
#include <atomic>

#include "Transform2D.hpp"

class cvglCameraBase
{
public:
    // A virtual destructor is ESSENTIAL for any base class
    // with virtual functions. This prevents resource leaks when a derived
    // object is deleted via a base class pointer.
    virtual ~cvglCameraBase() = default;

    inline bool hasCamera() const { return m_opencamera; }
    inline int getWidth() const { return m_width; }
    inline int getHeight() const { return m_height; }

    inline void setProcessFrameCallback( std::function<void (cv::UMat&)> cb )
    {
        m_processFrameCallback = cb;
    }

    inline const std::string& getTypeName() const { return m_type; }
    
    inline void setFlip(Flip flip) { m_flip = flip; }
    inline Flip getFlip() const { return m_flip; }

    // These methods should all be virtual to allow for polymorphic control.
    // We use a consistent signature for pause() across all cameras.
    virtual void start() {}
    virtual void stop() {}
    virtual void pause(bool should_pause) {}

protected:
    std::function<void (cv::UMat&)> m_processFrameCallback;
    
    // Turns the frame by m_flip; nothing for None or an empty frame
    void applyFlip(cv::UMat& frame);

    int m_width = 0;
    int m_height = 0;

    bool m_opencamera = false;

    std::string m_type = "none";
    
    std::atomic<Flip> m_flip{Flip::None};
};
