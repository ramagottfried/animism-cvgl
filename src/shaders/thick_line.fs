#version 330 core
out vec4 FragColor;

// Receive the color from the geometry shader
in vec4 fragColor;

void main()
{
    FragColor = fragColor;
}
