#include "cvglCVCamera.hpp"
#include <iostream>

using namespace std;

cvglCVCamera::cvglCVCamera(int index)
{
    cap.open(index);
    if(!cap.isOpened())
    {
        return;
    }

    m_opencamera = true;
    m_type = "openCV";

    // It's good practice to request formats, but be aware they are not always honored.
    cap.set(cv::CAP_PROP_FPS, 30);
    cap.set(cv::CAP_PROP_FRAME_WIDTH, 1920);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, 1080);

    m_width = cap.get(cv::CAP_PROP_FRAME_WIDTH);
    m_height = cap.get(cv::CAP_PROP_FRAME_HEIGHT);

    cout << "cv cam size " << m_width << " " << m_height << endl;
}

// The virtual destructor ensures stop() is called correctly.
cvglCVCamera::~cvglCVCamera()
{
    stop();
}

void cvglCVCamera::cvCamLoop()
{
    cv::UMat _frame;

    // The read from m_stop_cv_loop is now thread-safe.
    while( cap.isOpened() && !m_stop_cv_loop.load() )
    {
        // The read from m_paused is also thread-safe.
        if( !m_paused.load() )
        {
            cap >> _frame;

            if( m_processFrameCallback && !_frame.empty() )
                m_processFrameCallback( _frame );
        }
        else
        {
            // Avoid busy-waiting when paused
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    cout << "cameraLoop end" << endl;
}

void cvglCVCamera::start()
{
    if (m_cvCam_thread.joinable()) return; // Prevent starting multiple threads
    m_cvCam_thread = thread(&cvglCVCamera::cvCamLoop, this);
}

void cvglCVCamera::pause(bool state)
{
    // The write to m_paused is now thread-safe.
    m_paused.store(state);
}

void cvglCVCamera::stop()
{
    // The write to m_stop_cv_loop is now thread-safe.
    m_stop_cv_loop.store(true);

    if( m_cvCam_thread.joinable() )
        m_cvCam_thread.join();

    if( cap.isOpened() )
        cap.release();
}
