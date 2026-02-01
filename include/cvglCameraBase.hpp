#pragma once

#include <opencv2/core/utility.hpp>
#include <string>
#include <functional>
#include <atomic>
#include "IControllable.hpp"

class cvglCameraBase : public IControllable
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
    
    inline void setFlip(int mode) { m_flip = mode; }
    inline int getFlip() const { return m_flip; }

    // These methods should all be virtual to allow for polymorphic control.
    // We use a consistent signature for pause() across all cameras.
    virtual void start() {}
    virtual void stop() {}
    virtual void pause(bool should_pause) {}

    // Implement IControllable
    virtual std::vector<Parameter> getParameters() override
    {
        std::vector<Parameter> params;
        params.push_back(Parameter("/camera/flip", "Flip mode: 0=None, 1=Horiz, 2=Vert, 3=Both",
            [this](const auto &m) { 
                int v = m.getInt();
                if(v < 0) v = 0; if(v > 3) v = 3;
                m_flip = v;
            },
            ::ParamType::INT, 
            [this](){ return (float)m_flip.load(); }, 
            nullptr, 
            0.0f, 3.0f));
        return params;
    }

protected:
    std::function<void (cv::UMat&)> m_processFrameCallback;
    
    // Helper to apply flip based on m_flip state
    void applyFlip(cv::UMat& frame);

    int m_width = 0;
    int m_height = 0;

    bool m_opencamera = false;

    std::string m_type = "none";
    
    std::atomic<int> m_flip{0}; // 0=None, 1=H, 2=V, 3=Both
};
