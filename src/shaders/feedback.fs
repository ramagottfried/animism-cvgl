#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D layer_tex; // this frame's new content, premultiplied
uniform sampler2D prev_tex;  // the previous frame's loop buffer, premultiplied
uniform float keep;          // per-frame multiplier on the previous buffer
uniform float feed_in;       // how much of the new content enters the loop
uniform sampler2D field_tex; // flow field, camera texcoords per second
uniform float step_amt;      // amt * dt; 0 = no displacement
uniform mat3 screen_to_cam;  // screen texcoords -> camera texcoords
uniform mat2 vel_to_screen;  // camera-space velocity -> screen-space velocity

void main()
{
    vec4 layer = texture(layer_tex, Texcoord) * feed_in;

    // Resample the previous buffer along the field; outside the camera frame nothing moves, and a
    // read from outside the buffer is transparent rather than edge-clamped.
    vec2 p = Texcoord;
    if (step_amt != 0.0)
    {
        vec2 u = (screen_to_cam * vec3(Texcoord, 1.0)).xy;
        if (all(greaterThanEqual(u, vec2(0.0))) && all(lessThanEqual(u, vec2(1.0))))
            p = Texcoord - step_amt * (vel_to_screen * textureLod(field_tex, u, 0.0).rg);
    }
    bool inside = all(greaterThanEqual(p, vec2(0.0))) && all(lessThanEqual(p, vec2(1.0)));
    vec4 prev = inside ? texture(prev_tex, p) * keep : vec4(0.0);

    // New content over the faded trails, all four channels.
    FragColor = layer + prev * (1.0 - layer.a);
}
