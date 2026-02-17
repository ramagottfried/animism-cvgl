#pragma once

#include "cvglObject.hpp"
#include "MapOSC.hpp"
#include <glm/glm.hpp>


namespace cvgl
{

    // Helper: Convert OpenCV point (0..width, 0..height) to OpenGL NDC (-1..1, -1..1)
    // Vertical coordinate is flipped (CV y=0 is top, GL y=1 is top).
    inline glm::vec2 toNDC(const cv::Point2f& p, const float half_w, const float half_h) {
        return glm::vec2((p.x - half_w) / half_w, (half_h - p.y) / half_h);
    }

    template<typename T>
    void pointMatToVertex(const cv::Mat& points, cvglObject& vertexObj, const float halfScreenW, const float halfScreenH );
    void pointMatToVertex(const cv::Mat& points, cvglObject& vertexObj, const float halfScreenW, const float halfScreenH );
    void rotatedRectToVertex(const cv::RotatedRect& rect, cvglObject& vertexObj, const float halfScreenW, const float halfScreenH );
    
    template<typename T>
    void pointMatToVertex(const cv::Mat& points, std::unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH );
    void pointMatToVertex(const cv::Mat& points, std::unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH );
    void rotatedRectToVertex(const cv::RotatedRect& rect, std::unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH );
    
    template<typename ptT, typename outT>
    void pointMatToXYBundle(const cv::Mat& points, MapOSC& b, const float halfScreenW, const float halfScreenH );
    void pointMatToXYBundle(const cv::Mat& points, MapOSC& b, const float halfScreenW, const float halfScreenH );
    
    void linePointsToPolygon(const std::vector<cv::Point2f>& points, std::unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH, const float thickness, const bool closed );
    
    void pointsToPolygonLineVertex(const std::vector<cv::Point2f>& points, std::unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH, const float thickness, const bool closed = true );
    
    void pointMatToPolygonLineVertex(const cv::Mat& points, std::unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH, const float thickness = 1,  const bool closed = true );

    cv::Point getNormal( cv::Point p1, cv::Point p2 );

    
    std::vector<float> getRGBA( OSCAtomVector& msg );
   
    

    template<typename T>
    std::vector<T> matToVector(const cv::Mat& mat)
    {
        std::vector<T> vec;
        if(mat.empty()) return vec;
        
        vec.reserve(mat.total());
        if(mat.isContinuous()) {
             vec.assign((T*)mat.datastart, (T*)mat.dataend);
        } else {
             for(int i=0; i<mat.rows; ++i) {
                 vec.insert(vec.end(), mat.ptr<T>(i), mat.ptr<T>(i)+mat.cols);
             }
        }
        return vec;
    }
}

