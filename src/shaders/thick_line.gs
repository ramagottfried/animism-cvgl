#version 330 core

// INPUT: Receives two vertices that form a line segment.
layout (lines) in;

// OUTPUT: Emits a 4-vertex quad (as a triangle strip).
layout (triangle_strip, max_vertices = 4) out;

// UNIFORMS: Parameters from the C++ application.
uniform mat4 transform_matrix; // Projection matrix
uniform float line_width;      // Desired line width in normalized device coordinates
uniform float aspect_ratio;    // To correct for non-square pixels
uniform vec4 line_color;       // The color of the line

// OUTPUT to Fragment Shader: The color for the generated fragments.
out vec4 fragColor;

void main() {
    // 1. Get the start and end points of the line from the vertex shader.
    //    These are already in Normalized Device Coordinates (NDC).
    vec2 p0 = gl_in[0].gl_Position.xy;
    vec2 p1 = gl_in[1].gl_Position.xy;

    // 2. Calculate the direction of the line and a perpendicular normal.
    vec2 dir = normalize(p1 - p0);
    vec2 normal = vec2(-dir.y, dir.x);

    // 3. Correct the normal for the screen's aspect ratio.
    //    This ensures the line has a uniform thickness regardless of its orientation.
    normal.x /= aspect_ratio;

    // 4. Calculate the final offset vector.
    vec2 offset = normal * (line_width / 2.0);

    // 5. Calculate the four corners of the quad.
    vec2 v0 = p0 - offset;
    vec2 v1 = p0 + offset;
    vec2 v2 = p1 - offset;
    vec2 v3 = p1 + offset;

    // 6. Pass the line color to the fragment shader.
    fragColor = line_color;

    // 7. Emit the four vertices of the quad, applying the final transform.
    //    The Z component is 0.0 for 2D drawing.
    gl_Position = transform_matrix * vec4(v0, 0.0, 1.0);
    EmitVertex();

    gl_Position = transform_matrix * vec4(v1, 0.0, 1.0);
    EmitVertex();

    gl_Position = transform_matrix * vec4(v2, 0.0, 1.0);
    EmitVertex();

    gl_Position = transform_matrix * vec4(v3, 0.0, 1.0);
    EmitVertex();

    // End the primitive.
    EndPrimitive();
}
