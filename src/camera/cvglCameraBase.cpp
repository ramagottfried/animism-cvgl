#include "cvglCameraBase.hpp"

void cvglCameraBase::applyFlip(cv::UMat& frame)
{
    const Flip flip = m_flip.load();
    if (flip == Flip::None || frame.empty())
        return;

    // cv::flip codes: 1 mirrors x, 0 mirrors y, -1 both
    const int cv_flip_code = flip == Flip::X ? 1 : flip == Flip::Y ? 0 : -1;
    cv::flip(frame, frame, cv_flip_code);
}
