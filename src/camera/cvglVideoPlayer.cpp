#include "cvglVideoPlayer.hpp"
#include <iostream>

using namespace std;

// Constructor definitions...
cvglVideoPlayer::cvglVideoPlayer() { m_type = "videoplayer"; }
cvglVideoPlayer::cvglVideoPlayer(const string& file) { m_type = "videoplayer"; loadFile(file); }

// The virtual destructor ensures stop() is called correctly.
cvglVideoPlayer::~cvglVideoPlayer()
{
    stop();
}

bool cvglVideoPlayer::loadFile(const string &file)
{
    cap.open(file);
    if(!cap.isOpened())
    {
        return false;
    }

    m_opencamera = true;
    m_width = cap.get(cv::CAP_PROP_FRAME_WIDTH);
    m_height = cap.get(cv::CAP_PROP_FRAME_HEIGHT);
    s_per_frame =  1.0 / cap.get(cv::CAP_PROP_FPS);
    nFrames = cap.get(cv::CAP_PROP_FRAME_COUNT);

    cout << "opened file " << file << " fps " << cap.get(cv::CAP_PROP_FPS) << " nframes " << nFrames << endl;
    return true;
}

void cvglVideoPlayer::setFrame(size_t frameNum)
{
    // This write is now thread-safe.
    manual_frame.store(frameNum);
}

void cvglVideoPlayer::cvCamLoop()
{
    cv::UMat _frame;
    auto prevTime = chrono::system_clock::now();

    while( cap.isOpened() && !m_stop_cv_loop.load() )
    {
        if( !m_paused.load() )
        {
            auto current_time = chrono::system_clock::now();
            chrono::duration<double> elapsed_seconds = current_time - prevTime;

            if( elapsed_seconds.count() >= s_per_frame )
            {
                bool do_callback = true;

                // This read is now thread-safe.
                bool seeked = false;
                long frame_to_set = manual_frame.load();
                if( frame_to_set >= 0 && frame_to_set < (long)nFrames )
                {
                    cap.set(cv::CAP_PROP_POS_FRAMES, frame_to_set);
                    manual_frame.store(-1); // Consume the manual frame request
                    seeked = true;
                }

                // Create a FRESH UMat for each frame to avoid OpenCL race conditions
                // when the previous frame is still being processed/uploaded by another thread.
                // Do NOT reuse _frame across iterations without explicit release/ensure logic.
                _frame.release(); 
                _frame = cv::UMat();

                const bool hold = m_hold.load();
                if( hold && !seeked && !m_heldFrame.empty() )
                {
                    // Deliver a copy every time: the CV pipeline moves the buffer it is given.
                    _frame = m_heldFrame.clone();
                }
                else
                {
                    if( !hold )
                        m_heldFrame.release();

                    if( !cap.read(_frame) )
                    {
                        if( m_loop )
                        {
                            cap.set(cv::CAP_PROP_POS_FRAMES, 0);
                            if( !cap.read(_frame) ){
                                do_callback = false;
                                stop();
                            }
                        }
                        else { do_callback = false; }
                    }

                    if( do_callback )
                    {
                        m_position.store((long)cap.get(cv::CAP_PROP_POS_FRAMES) - 1);
                        if( hold )
                            m_heldFrame = _frame.clone();
                    }
                }

                if( do_callback && m_processFrameCallback && !m_stop_cv_loop.load() )
                {
                    applyFlip( _frame );
                    m_processFrameCallback( _frame );
                }

                prevTime = current_time;
            }
        }
        else
        {
            // Avoid busy-waiting when paused
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    cout << "videoPlayerLoop end" << endl;
}

void cvglVideoPlayer::start()
{
    if (m_cvCam_thread.joinable()) return;
    m_cvCam_thread = thread(&cvglVideoPlayer::cvCamLoop, this);
}

void cvglVideoPlayer::pause(bool state)
{
    m_paused.store(state);
}

void cvglVideoPlayer::stop()
{
    m_stop_cv_loop.store(true);

    if( m_cvCam_thread.joinable() )
        m_cvCam_thread.join();

    if( cap.isOpened() )
        cap.release();
}

// Implementations for getCurrentFrame, getNumFrames, getFrameRate...
double cvglVideoPlayer::getCurrentFrame()
{
    return (double)m_position.load();
}

double cvglVideoPlayer::getNumFrames()
{
    return (double)nFrames;
}

double cvglVideoPlayer::getFrameRate()
{
    if( cap.isOpened() )
        return cap.get(cv::CAP_PROP_FPS);

    return -1;
}