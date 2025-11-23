#version 330 core
out vec4 FragColor;

// This shader just needs one uniform for the color.
uniform vec4 solid_color;

void main()
{
    FragColor = solid_color;
}
