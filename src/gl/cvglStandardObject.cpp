#include "cvglStandardObject.h"
#include "earcut.hpp"

void cvglStandardObject::clear()
{
    m_vertices.clear();
    m_indices.clear();
    m_current_polygon.clear();
    m_is_dirty = true;

    // Reset the counts in the base class as well
    m_vertex_count = 0;
    m_index_count = 0;
}

void cvglStandardObject::addVertex(const glm::vec3& pos, const glm::vec2& tex)
{
    m_vertices.push_back({pos, tex});

    // For triangulation, we still need to collect points in a list
    if (m_current_polygon.empty()) {
        m_current_polygon.emplace_back();
    }
    m_current_polygon.back().push_back({(double)pos[0], (double)pos[1]}); // New
    m_is_dirty = true;
}

// The upload function now uses the correct sizeof and offsetof
void cvglStandardObject::upload()
{
    if (!m_is_dirty || m_vertices.empty()) return;

    // Update the public-facing vertex count in the base class
    m_vertex_count = m_vertices.size();

    // Bind the VAO to "record" the following configuration.
    glBindVertexArray(m_VAO);

    // 1. Upload Vertex Data
    glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
    glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(posTexVertex), m_vertices.data(), GL_DYNAMIC_DRAW);

    // 2. Describe Vertex Layout (Attribute Pointers)
    // This layout is specific to the `posTexVertex` struct.
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(posTexVertex), (void*)offsetof(posTexVertex, position));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(posTexVertex), (void*)offsetof(posTexVertex, texcoord));

    // --- THE PERFORMANCE & VISIBILITY FIX ---
    // Remove the expensive glGetIntegerv loop.
    // To ensure this object is self-contained, explicitly disable the attributes
    // used by other object types. This is a robust and performant solution.
    glDisableVertexAttribArray(2);
    glDisableVertexAttribArray(3);

    // 3. Upload Index Data (if any from triangulation)
    if (!m_indices.empty()) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_EBO);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(GLuint), m_indices.data(), GL_DYNAMIC_DRAW);
//        m_index_count = m_indices.size(); // Update index count
    } else {
        // Explicitly reset the index count and unbind the EBO from the VAO's state.
        // This prevents the object from incorrectly trying to use glDrawElements
        // when it should be using glDrawArrays.
        //m_index_count = 0;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    // Unbind the VAO and reset the dirty flag.
    glBindVertexArray(0);
    m_is_dirty = false;
}

void cvglStandardObject::triangulate()
{
    if (m_current_polygon.empty() || m_current_polygon.back().size() < 3) {
        // Add a check to see if we're skipping due to lack of points
       // if(!m_current_polygon.empty())
       //     std::cout << "[DEBUG] triangulate: Skipping, not enough points (" << m_current_polygon.back().size() << ")\n";
        return;
    }

    /*
    // --- THE DEBUG CHECK ---
    // Let's see what earcut is actually doing.
    std::cout << "[DEBUG] triangulate: Attempting to triangulate polygon with " << m_current_polygon.back().size() << " points.\n";
    m_indices = mapbox::earcut<GLuint>(m_current_polygon);
    std::cout << "[DEBUG] triangulate: earcut generated " << m_indices.size() << " indices.\n";
    // --- END DEBUG CHECK ---
    */

    // Update the public-facing index count in the base class
    m_index_count = m_indices.size();

    m_is_dirty = true;
    m_current_polygon.clear(); // Clear polygon data after triangulation
}
