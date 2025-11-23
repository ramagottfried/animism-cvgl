#pragma once

#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include "opencv2/core/utility.hpp"

class cvglTexture
{
public:
    cvglTexture()
    {
        glGenTextures(1, &m_tex);
        glBindTexture(GL_TEXTURE_2D, m_tex);

        // --- BEST PRACTICE: Use GL_CLAMP_TO_EDGE for video textures ---
        // This ensures mipmapping works correctly with non-power-of-two textures.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        // Set interpolation for magnification (when texture is scaled up)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        // Set interpolation for minification (when texture is scaled down)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);

        // Unbind the texture to be safe.
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    ~cvglTexture()
    {
        glDeleteTextures(1, &m_tex);
        m_tex = 0;
    }

    void bind(GLuint texUnit = 0)
    {
        glActiveTexture(GL_TEXTURE0 + texUnit);
        glBindTexture(GL_TEXTURE_2D, m_tex);
    }

    void setTexture(const cv::Mat& bgr_mat)
    {
        if (bgr_mat.empty()) return;

        bind();

        // --- REMOVED THE PATCH ---
        // The GL_TEXTURE_MAX_LEVEL reset is no longer needed because the state leak is fixed.

        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, bgr_mat.cols, bgr_mat.rows, 0, GL_BGR, GL_UNSIGNED_BYTE, bgr_mat.ptr());

        // Generate mipmaps AFTER uploading data
        glGenerateMipmap(GL_TEXTURE_2D);
    }

    void setTextureBW(const cv::Mat& bw_mat)
    {
        if (bw_mat.empty()) return;

        bind();

        // --- REMOVED THE PATCH ---

        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, bw_mat.cols, bw_mat.rows, 0, GL_RED, GL_UNSIGNED_BYTE, bw_mat.ptr());

        // Generate mipmaps AFTER uploading data
        glGenerateMipmap(GL_TEXTURE_2D);
    }

    // This overload is for creating 1x1 solid color textures
    void setTexture(const std::vector<float>& rgba)
    {
        if (rgba.size() < 4) return;

        bind();
        // For 1x1 textures, we don't need mipmaps, so we can disable them for this texture
        // by setting the base and max level to 0. This is a micro-optimization.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_FLOAT, rgba.data());
    }

    inline GLuint getTexID() const { return m_tex; }

private:
    GLuint m_tex = 0;
};
