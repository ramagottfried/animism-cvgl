#pragma once

#include <vector>
#include <glad/glad.h>
#include <glm/glm.hpp>
#include <opencv2/opencv.hpp>
#include "params/IControllable.hpp"

/** Base of the renderable meshes: owns the GL handles (VAO, VBO, EBO). */
class Mesh : public IControllable
{
public:
    Mesh();
    virtual ~Mesh();

    // --- Core GPU Interaction & Info ---
    virtual void upload() = 0;
    virtual void clear() = 0;
    void draw(GLenum mode);
    size_t getVertexCount() const { return m_vertex_count; }
    size_t getIndexCount() const { return m_index_count; }
    
    virtual std::vector<Parameter> getParameters() override { return {}; }

    // --- Unified Geometry Update Interface ---
    // Every concrete mesh object MUST implement this method. It is the single
    // entry point for updating geometry from pixel-space coordinates.
    virtual void update(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed) = 0;
    virtual void update(const std::vector<cv::Mat>& polygons, float half_w, float half_h, float resize_factor, bool closed) = 0;
    virtual void update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor) = 0;
    virtual void update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor) = 0;
    // Indexed access, avoiding a temporary vector<Mat>
    virtual void update(const std::vector<cv::Mat>& all_contours, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor, bool closed) { (void)all_contours; (void)contour_idx; }

protected:
    GLuint m_VAO = 0;
    GLuint m_VBO = 0;
    GLuint m_EBO = 0;

    size_t m_vertex_count = 0;
    size_t m_index_count = 0;
};