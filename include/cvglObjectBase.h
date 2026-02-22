#pragma once

#include <vector>
#include <glad/glad.h>
#include <glm/glm.hpp>
#include <opencv2/opencv.hpp>
#include "IControllable.hpp"

/**
 * @class cvglObjectBase
 * @brief The base class for all renderable mesh objects.
 *
 * This class manages the low-level OpenGL handles (VAO, VBO, EBO) and provides
 * a virtual interface for geometry updates and drawing.
 */
class cvglObjectBase : public IControllable
{
public:
    cvglObjectBase();
    virtual ~cvglObjectBase();

    // --- Core GPU Interaction & Info ---
    virtual void upload() = 0;
    virtual void clear() = 0; // Every object must be clearable.
    void draw(GLenum mode);
    size_t getVertexCount() const { return m_vertex_count; }
    size_t getIndexCount() const { return m_index_count; }
    
    // IControllable Interface
    virtual std::vector<Parameter> getParameters() override { return {}; }

    // --- Unified Geometry Update Interface ---
    // Every concrete mesh object MUST implement this method. It is the single
    // entry point for updating geometry from pixel-space coordinates.
    virtual void update(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed) = 0;
    virtual void update(const std::vector<cv::Mat>& polygons, float half_w, float half_h, float resize_factor, bool closed) = 0;
    virtual void update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor) = 0;
    virtual void update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor) = 0;
    // New overload for efficient indexed access (avoiding temporary vector<Mat>)
    virtual void update(const std::vector<cv::Mat>& all_contours, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor, bool closed) { (void)all_contours; (void)contour_idx; }

protected:
    GLuint m_VAO = 0;
    GLuint m_VBO = 0;
    GLuint m_EBO = 0;

    size_t m_vertex_count = 0;
    size_t m_index_count = 0;
};