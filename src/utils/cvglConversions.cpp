#include "cvglConversions.hpp"
#include "cvglObject.hpp" // Make sure this is included

#include <deque>
#include <iostream>

using namespace std;
using namespace cv;

namespace cvgl
{
    // This function is unrelated to cvglObject and remains unchanged.
    std::vector<float> getRGBA( OSCAtomVector & msg )
    {
        std::vector<float> _rgba;
        for( const auto& a : msg.getAtomVector() )
        {
            _rgba.emplace_back( a->getFloat() );
        }

        for( int i = (int)_rgba.size()-1; i < 3; i++)
        {
            _rgba.emplace_back(1);
        }

        return _rgba;
    }

    // --- REFACTORED HELPER FUNCTIONS ---
    // These functions no longer call newObj() or endObj(). Their only
    // responsibility is to add vertices to an existing object.

    template<typename T>
    void pointMatToVertex(const Mat& points, cvglObject& vertexObj, const float halfScreenW, const float halfScreenH )
    {
        for(int i = 0; i < points.rows; i++)
        {
            const T* Mi = points.ptr<T>(i);
            for(int j = 0; j < points.cols; j++)
            {
                const T& Mij = Mi[j];
                vertexObj.addVertex( cvglVertex({
                    { static_cast<float>((Mij.x - halfScreenW) / halfScreenW),
                      static_cast<float>(-(Mij.y - halfScreenH) / halfScreenH), 0}
                }));
            }
        }
    }

    void pointMatToVertex(const Mat& points, cvglObject& vertexObj, const float halfScreenW, const float halfScreenH )
    {
        switch( points.depth() )
        {
            case CV_32S:
                pointMatToVertex<Point2i>(points, vertexObj, halfScreenW, halfScreenH );
                break;
            case CV_32F:
                pointMatToVertex<Point2f>(points, vertexObj, halfScreenW, halfScreenH );
                break;
            case CV_64F:
                pointMatToVertex<Point2d>(points, vertexObj, halfScreenW, halfScreenH );
                break;
            default:
                cout << __func__ << "unknown type, maybe long? "  << endl;
                break;
        }
    }

    // Overloads for unique_ptr, also refactored.
    template<typename T>
    void pointMatToVertex(const Mat& points, unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH )
    {
        for(int i = 0; i < points.rows; i++)
        {
            const T* Mi = points.ptr<T>(i);
            for(int j = 0; j < points.cols; j++)
            {
                const T& Mij = Mi[j];
                vertexObj->addVertex( cvglVertex({
                    static_cast<float>((Mij.x - halfScreenW) / halfScreenW),
                    static_cast<float>(-(Mij.y - halfScreenH) / halfScreenH)
                }));
            }
        }
    }

    void pointMatToVertex(const Mat& points, unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH )
    {
        switch( points.depth() )
        {
            case CV_32S:
                pointMatToVertex<Point2i>(points, vertexObj, halfScreenW, halfScreenH );
                break;
            case CV_32F:
                pointMatToVertex<Point2f>(points, vertexObj, halfScreenW, halfScreenH );
                break;
            case CV_64F:
                pointMatToVertex<Point2d>(points, vertexObj, halfScreenW, halfScreenH );
                break;
            default:
                cout << __func__ << "unknown type, maybe long? " << points.depth() << endl;
                break;
        }
    }

    void rotatedRectToVertex(const RotatedRect& rect, cvglObject& vertexObj, const float halfScreenW, const float halfScreenH )
    {
        Point2f rectPts[4];
        rect.points( rectPts );

        for(int i = 0; i < 4; i++)
        {
            vertexObj.addVertex( cvglVertex({
                static_cast<float>((rectPts[i].x - halfScreenW) / halfScreenW),
                static_cast<float>(-(rectPts[i].y - halfScreenH) / halfScreenH)
            }));
        }
    }

    void rotatedRectToVertex(const RotatedRect& rect, unique_ptr<cvglObject>& vertexObj, const float halfScreenW, const float halfScreenH )
    {
        Point2f rectPts[4];
        rect.points( rectPts );

        for(int i = 0; i < 4; i++)
        {
            vertexObj->addVertex( cvglVertex({
                static_cast<float>((rectPts[i].x - halfScreenW) / halfScreenW),
                static_cast<float>(-(rectPts[i].y - halfScreenH) / halfScreenH)
            }));
        }
    }

    // --- UNCHANGED UTILITY FUNCTIONS ---
    // These are general math helpers and are not affected.

    cv::Point2f normalized( cv::Point2f pt )
    {
        float mag = sqrt(pt.x*pt.x + pt.y*pt.y);
        if (mag > 0) return pt / mag;
        return pt;
    }

    cv::Point2f direction( cv::Point2f a, cv::Point2f b )
    {
        return normalized( a - b );
    }

    cv::Point2f normal( cv::Point2f pt )
    {
        return cv::Point2f(-pt.y, pt.x);
    }

    // --- DELETED OBSOLETE FUNCTIONS ---
    // The following functions have been removed entirely as they are
    // now obsolete. The GPU geometry shader handles all thick line generation.
    //
    // - getOffsetLinePoints(...)
    // - pointMatToPolygonLineVertex(...)
    // - pointsToPolygonLineVertex(...)
    // - computeMiter(...)
    // - getNormals(...)
    // - linePointsToPolygon(...)

    // --- UNCHANGED OSC BUNDLE FUNCTIONS ---
    // These are also unaffected by the cvglObject changes.

    template<typename ptT, typename outT>
    void pointMatToXYBundle(const Mat& points, MapOSC& b, const float halfScreenW, const float halfScreenH )
    {
        vector<outT> x, y;
        for(int i = 0; i < points.rows; i++)
        {
            const ptT* Mi = points.ptr<ptT>(i);
            for(int j = 0; j < points.cols; j++)
            {
                const ptT& Mij = Mi[j];
                x.emplace_back( static_cast<float>((Mij.x - halfScreenW) / halfScreenW) );
                y.emplace_back( static_cast<float>(-(Mij.y - halfScreenH) / halfScreenH) ); // Flipped Y to match render space
            }
        }
        b.addMessage("/x", x);
        b.addMessage("/y", y);
    }

    void pointMatToXYBundle(const Mat& points, MapOSC& b, const float halfScreenW, const float halfScreenH )
    {
        switch( points.depth() )
        {
            case CV_32S:
                pointMatToXYBundle<Point2i,int>(points, b, halfScreenW, halfScreenH );
                break;
            case CV_32F:
                pointMatToXYBundle<Point2f,float>(points, b, halfScreenW, halfScreenH );
                break;
            case CV_64F:
                pointMatToXYBundle<Point2d,double>(points, b, halfScreenW, halfScreenH );
                break;
            default:
                cout << __func__ << "unknown type, maybe long? "  << endl;
                break;
        }
    }

}
