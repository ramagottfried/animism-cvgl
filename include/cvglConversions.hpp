#pragma once

#include "cvglObject.hpp"
#include "MapOSC.hpp"


namespace cvgl
{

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

