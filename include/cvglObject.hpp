#pragma once
#include <iostream>
#include <vector>
#include <glad/glad.h>
#include "cvglVertex.hpp"
#include <opencv2/opencv.hpp> // For cv::Point2f, cv::Mat, etc.

// Forward declaration for the triangulator
namespace mapbox { namespace util { template <typename N> struct Earcut; } }

class cvglObject
{
public:
    cvglObject();
    virtual ~cvglObject(); // Virtual destructor is crucial for a base class

    // --- Simplified Data Management ---
    void clear();
    void addVertex(const cvglVertex& v);
    void triangulate();

    // --- GPU Interaction ---
    void upload(); // Uploads current vertex data to the GPU
    virtual void draw(GLenum mode);

    virtual size_t getVertexCount() const { return m_vertices.size(); }
    virtual size_t getIndexCount() const { return m_indices.size(); }

    // --- Geometry Update Interface ---
    // These methods are implemented by concrete mesh classes.
    virtual void update(const std::vector<cv::Point2f>& points, float half_w, float half_h, float resize_factor, bool closed) {}
    virtual void update(const cv::Mat& points, float half_w, float half_h, float resize_factor, bool closed) {}
    virtual void updateNormalized(const std::vector<cv::Point2f>& ndc_points, bool closed) {}
    virtual void updateWithThickLine(const std::vector<cv::Point2f>& ndc_points, bool closed) {}
    virtual void updateBatch(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed) {}
    virtual void updateWithQuad(const cv::Rect2f& normalized_rect, const cv::Rect2f& tex_coords) {}
    virtual void updateWithBezier(const std::vector<cv::Point2f>& control_points, int resolution) {}

private:
    GLuint m_VAO = 0;
    GLuint m_VBO = 0;
    GLuint m_EBO = 0; // For indexed drawing after triangulation

    std::vector<cvglVertex> m_vertices;
    std::vector<GLuint> m_indices;

    bool m_is_dirty = true; // Flag to know when to re-upload data

    // For triangulation
    using cvglPoint = std::tuple<double,double>;
    using cvglPolygon = std::vector<cvglPoint>;
    std::vector<cvglPolygon> m_current_polygon;
};
