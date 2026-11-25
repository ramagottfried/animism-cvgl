#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D cvimage_tex;
uniform vec4 cvimage_color;
uniform float cvimage_invert;  // 0.0 = normal, 1.0 = inverted (1-channel tex only)
uniform int cvimage_channels;  // 0 = no tex (draws nothing), 1 = mono, 3 = colour

void main()
{
    if (cvimage_channels == 0)
        discard;

    vec4 t = texture(cvimage_tex, Texcoord);
    if (cvimage_channels == 1)
    {
        // White pixels (1.0) -> full colour, black (0.0) -> transparent; invert flips that.
        FragColor = vec4(cvimage_color.rgb, cvimage_color.a * abs(cvimage_invert - t.r));
    }
    else
    {
        // A colour tex shows as it is: only the alpha applies.
        FragColor = vec4(t.rgb, cvimage_color.a);
    }
}
