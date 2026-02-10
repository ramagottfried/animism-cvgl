#pragma once

#include "cvglCameraBase.hpp"
#include "opencv2/highgui.hpp"
#include <thread>
#include <chrono>
#include <atomic> // Required for std::atomic

class cvglVideoPlayer : public cvglCameraBase
{
public:
    cvglVideoPlayer();
    cvglVideoPlayer(const std::string& file);
    virtual ~cvglVideoPlayer() override;

    void start() override;
    void pause(bool state) override;
    void stop() override;

    void setLoop(bool loop) { m_loop.store(loop); }
    bool getLoop() { return m_loop.load(); }

    void setFrame(size_t frameNum);
    bool loadFile(const std::string &file);

    double getCurrentFrame();
    double getNumFrames();
    double getFrameRate();

private:
    void cvCamLoop();

    cv::VideoCapture cap;
    std::thread m_cvCam_thread;

    // Use std::atomic for all thread-shared variables.
    std::atomic<bool> m_stop_cv_loop{false};
    std::atomic<bool> m_paused{false};
    std::atomic<long> manual_frame{-1};

    std::atomic<bool> m_loop{false};
    double fps = 0.0, s_per_frame = 0.0;
    size_t nFrames = 0;
};
