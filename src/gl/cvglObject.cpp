#include "cvglObject.hpp"
#include "earcut.hpp"

cvglObject::cvglObject()
{
    glGenVertexArrays(1, &m_VAO);
    glGenBuffers(1, &m_VBO);
    glGenBuffers(1, &m_EBO);
}

cvglObject::~cvglObject()
{
    glDeleteVertexArrays(1, &m_VAO);
    glDeleteBuffers(1, &m_VBO);
    glDeleteBuffers(1, &m_EBO);
}

void cvglObject::clear()
{
    m_vertices.clear();
    m_indices.clear();
    m_current_polygon.clear();
    m_is_dirty = true;
}

void cvglObject::addVertex(const cvglVertex& v)
{
    m_vertices.push_back(v);
    // For triangulation, we still need to collect points in a list
    if (m_current_polygon.empty()) {
        m_current_polygon.emplace_back();
    }
    m_current_polygon.back().emplace_back(v.position[0], v.position[1]);
    m_is_dirty = true;
}

void cvglObject::upload()
{
    if (!m_is_dirty || m_vertices.empty()) return;

    // Bind the VAO to "record" the following configuration.
    glBindVertexArray(m_VAO);

    // 1. Upload Vertex Data
    glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
    glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(cvglVertex), m_vertices.data(), GL_DYNAMIC_DRAW);

    // 2. Describe Vertex Layout (Attribute Pointers) - This is the crucial part
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(cvglVertex), (void*)offsetof(cvglVertex, position));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(cvglVertex), (void*)offsetof(cvglVertex, texcoord));

    // 3. Upload Index Data (if any from triangulation)
    if (!m_indices.empty()) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_EBO);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(GLuint), m_indices.data(), GL_DYNAMIC_DRAW);
    }

    // Unbind the VAO and reset the dirty flag.
    glBindVertexArray(0);
    m_is_dirty = false;
}

void cvglObject::draw(GLenum mode)
{
    if (m_vertices.empty()) return;

    // The draw call is now simple, fast, and robust.
    glBindVertexArray(m_VAO);

    if (!m_indices.empty()) {
        // Draw using the element buffer if we have indices
        glDrawElements(mode, m_indices.size(), GL_UNSIGNED_INT, 0);
    } else {
        // Otherwise, draw the vertices directly
        glDrawArrays(mode, 0, m_vertices.size());
    }

    glBindVertexArray(0);
}

void cvglObject::triangulate()
{
    if (m_current_polygon.empty() || m_current_polygon.back().size() < 3) return;

    m_indices = mapbox::earcut<GLuint>(m_current_polygon);
    m_is_dirty = true;
    m_current_polygon.clear(); // Clear polygon data after triangulation
}
