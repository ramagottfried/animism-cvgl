#version 330 core

// Use the simpler 'lines' input layout, which takes 2 vertices at a time.
layout (lines) in;

// The output is still a quad (a triangle strip of 4 vertices).
layout (triangle_strip, max_vertices = 4) out;

// Uniforms from the C++ side
uniform mat4 transform_matrix;
uniform float line_thickness;
uniform vec4 line_color;

// Pass color to the fragment shader
out vec4 fragColor;

void main() {
    // For 'lines', the segment is simply between vertex 0 and 1.
    vec2 p0 = gl_in[0].gl_Position.xy;
    vec2 p1 = gl_in[1].gl_Position.xy;

    vec2 dir = normalize(p1 - p0);
    vec2 normal = vec2(-dir.y, dir.x);

    float half_thickness = line_thickness / 2.0;

    vec2 v0 = p0 - normal * half_thickness;
    vec2 v1 = p0 + normal * half_thickness;
    vec2 v2 = p1 - normal * half_thickness;
    vec2 v3 = p1 + normal * half_thickness;

    // Pass the uniform color to the fragment shader for all 4 vertices of the quad.
    fragColor = line_color;

    gl_Position = transform_matrix * vec4(v0, 0.0, 1.0);
    EmitVertex();
    gl_Position = transform_matrix * vec4(v1, 0.0, 1.0);
    EmitVertex();
    gl_Position = transform_matrix * vec4(v2, 0.0, 1.0);
    EmitVertex();
    gl_Position = transform_matrix * vec4(v3, 0.0, 1.0);
    EmitVertex();

    EndPrimitive();
}
