#pragma once

// This file centralizes all "magic strings" to prevent typos
// and improve code clarity.

namespace cvgl {
    namespace tag {

        // C++ defined drawables from initObjs()
        constexpr const char* Frame = "frame";
        constexpr const char* TexturedContour = "textured_contour";
        constexpr const char* AutoContour = "auto_contour";
        constexpr const char* AutoHull = "auto_hull";
        constexpr const char* AutoMinRect = "auto_minrect";
        constexpr const char* Defects = "defects";

        // Common Lua-defined drawables
        constexpr const char* LuaShape = "lua_shape";
        constexpr const char* LuaBezier = "lua_bezier";

        // Shader names
        constexpr const char* Screen = "screen";
        constexpr const char* Line = "line";
        constexpr const char* LineExtrude = "line_extrude";

        constexpr const char* Solid = "solid";


    } // namespace names
} // namespace cvgl
