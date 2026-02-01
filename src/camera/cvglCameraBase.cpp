#include "cvglCameraBase.hpp"

void cvglCameraBase::applyFlip(cv::UMat& frame)
{
    int flip_mode = m_flip.load();
    if (flip_mode > 0 && !frame.empty())
    {
        int cv_flip_code = 1; // Default Horiz
        if (flip_mode == 2) cv_flip_code = 0; // Vert
        else if (flip_mode == 3) cv_flip_code = -1; // Both
        
        cv::flip(frame, frame, cv_flip_code);
    }
}
