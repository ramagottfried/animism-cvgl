#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D layer_tex; // this frame's new content, premultiplied
uniform sampler2D prev_tex;  // the previous frame's loop buffer, premultiplied
uniform float keep;          // per-frame multiplier on the previous buffer
uniform float feed_in;       // how much of the new content enters the loop

void main()
{
    vec4 layer = texture(layer_tex, Texcoord) * feed_in;
    vec4 prev = texture(prev_tex, Texcoord) * keep;

    // New content over the faded trails, all four channels.
    FragColor = layer + prev * (1.0 - layer.a);
}
