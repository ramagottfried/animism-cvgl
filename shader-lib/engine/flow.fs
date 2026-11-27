#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D prev_tex; // I0: the older camera frame, luma
uniform sampler2D cur_tex;  // I1: the newer camera frame, luma
uniform float radius;       // gradient offset, fraction of the frame height
uniform float lambda;       // regularizer, in contrast^2
uniform int method;         // 0 hsflow, 1 normal flow
uniform float interval;     // seconds between the two frames

void main()
{
    ivec2 size = textureSize(cur_tex, 0);
    float hw = float(size.y) / float(size.x);
    vec2 ox = vec2(radius * hw, 0.0);
    vec2 oy = vec2(0.0, radius);

    float c = texture(prev_tex, Texcoord).r - texture(cur_tex, Texcoord).r;
    // Contrast across the stencil, averaged over the two frames.
    vec2 g = 0.5 * vec2(
        (texture(cur_tex, Texcoord + ox).r - texture(cur_tex, Texcoord - ox).r) +
            (texture(prev_tex, Texcoord + ox).r - texture(prev_tex, Texcoord - ox).r),
        (texture(cur_tex, Texcoord + oy).r - texture(cur_tex, Texcoord - oy).r) +
            (texture(prev_tex, Texcoord + oy).r - texture(prev_tex, Texcoord - oy).r));

    float den = dot(g, g) + lambda;
    vec2 d = vec2(0.0);
    if (method == 0)
    {
        if (den > 0.0)
            d = c * g / sqrt(den);
    }
    else if (den > 0.0)
    {
        d = 2.0 * radius * c * g / den;
        float len = length(d);
        if (len > radius)
            d *= radius / len;
    }

    // d is in frame-height units per interval; the field is camera texcoords per second.
    FragColor = vec4(vec2(d.x * hw, d.y) / interval, 0.0, 1.0);
}
