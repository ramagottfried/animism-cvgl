#pragma once

#include "camera/CameraBase.hpp"
#include "opencv2/highgui.hpp"
#include <thread>
#include <atomic> // Required for std::atomic

class CVCamera : public CameraBase
{
public:
    CVCamera(int index);
    virtual ~CVCamera() override;

    void start() override;
    void pause(bool state) override;
    void stop() override;

private:
    void cvCamLoop();

    cv::VideoCapture cap;
    std::thread m_cvCam_thread;

    // Use std::atomic for thread-safe flags.
    std::atomic<bool> m_stop_cv_loop{false};
    std::atomic<bool> m_paused{false};
};
