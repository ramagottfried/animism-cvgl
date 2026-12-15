#version 330 core
layout (location = 0) in vec2 prev_pos;
layout (location = 1) in vec2 current_pos;
layout (location = 2) in vec2 next_pos;
layout (location = 3) in float side;

uniform mat4 transform_matrix;
uniform float line_width;
uniform float aspect_ratio;

void main()
{
    // Calculate direction vectors.
    vec2 dir_to_current = current_pos - prev_pos;
    vec2 dir_from_current = next_pos - current_pos;

    vec2 line_direction;

    // Handle the start, end, and middle of the line segment robustly.
    if (length(dir_to_current) < 0.0001) {
        // Start of the line: use the forward direction.
        line_direction = normalize(dir_from_current);
    } else if (length(dir_from_current) < 0.0001) {
        // End of the line: use the backward direction.
        line_direction = normalize(dir_to_current);
    } else {
        // Middle of the line: average the directions for a miter join. A path that turns straight
        // back (out and back along a limb) has no average: take the incoming direction.
        vec2 sum = normalize(dir_to_current) + normalize(dir_from_current);
        line_direction = length(sum) < 0.0001 ? normalize(dir_to_current) : normalize(sum);
    }

    // Calculate the perpendicular normal.
    vec2 normal = vec2(-line_direction.y, line_direction.x);

    // Correct for aspect ratio to maintain uniform thickness.
    normal.x /= aspect_ratio;

    // Calculate the final offset.
    vec2 offset = normal * line_width * side;

    vec4 final_pos = vec4(current_pos + offset, 0.0, 1.0);
    gl_Position = transform_matrix * final_pos;
}
