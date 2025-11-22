#pragma once
#include <iostream>
#include <vector>
#include <glad/glad.h>
#include "cvglVertex.hpp"

// Forward declaration for the triangulator
namespace mapbox { namespace util { template <typename N> struct Earcut; } }

class cvglObject
{
public:
    cvglObject();
    ~cvglObject();

    // --- Simplified Data Management ---
    void clear();
    void addVertex(const cvglVertex& v);
    void triangulate();

    // --- GPU Interaction ---
    void upload(); // Uploads current vertex data to the GPU
    void draw(GLenum mode);

    size_t getVertexCount() const { return m_vertices.size(); }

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
