#pragma once
#include "cvglObjectBase.h"
#include <glm/glm.hpp>

// Forward declaration for the triangulator
namespace mapbox { namespace util { template <typename N> struct Earcut; } }

struct posTexVertex {
    glm::vec3 position;
    glm::vec2 texcoord;
};

class cvglStandardObject : public cvglObjectBase
{
public:
    // --- Data Management ---
    void clear() override;
    void addVertex(const glm::vec3& pos, const glm::vec2& tex);
    void triangulate();

    // --- GPU Interaction ---
    void upload() override;

private:
    std::vector<posTexVertex> m_vertices;
    std::vector<GLuint> m_indices;
    bool m_is_dirty = true;

    // For triangulation
    using cvglPoint = std::array<double, 2>;      // New and compatible
    using cvglPolygon = std::vector<cvglPoint>;
    std::vector<cvglPolygon> m_current_polygon;
};
