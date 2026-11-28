#pragma once

#include "cvglShader.hpp"
#include "Drawable.hpp"
#include "ScreenFit.hpp"
#include <glm/glm.hpp>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>

class cvglRenderer {
public:
    bool init();

    // The primary draw call, now accepting a list of objects to render. A screen-space drawable is
    // drawn with the identity transform and no scissor; a camera-space one with the analysed
    // placement's transform, scissored to its scissor, and skipped while that is unplaced. The
    // scissor is left disabled.
    void draw(const std::vector<const Drawable*>& sorted_drawables,
        const std::unordered_map<std::string,
        std::unique_ptr<ShaderSpec>>& specs,
        const Placement& analysed,
        const RenderContext& context);

    // --- Shader Management ---
    void registerShader(const std::string& name, std::unique_ptr<cvglShader> shader);
    cvglShader* getShader(const std::string& name);

private:
    std::unordered_map<std::string, std::unique_ptr<cvglShader>> m_shaders;
};
