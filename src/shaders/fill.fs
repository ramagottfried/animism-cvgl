#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D fill_tex;
uniform vec4 fill_color;
uniform float fill_invert;      // 0.0 = normal, 1.0 = inverted (mono and mask only)
uniform int fill_channels;      // -1 solid colour, 0 nothing, 1 mono, 2 mask (R value, G coverage), 3 colour
uniform int fill_space;         // 0 camera (the mesh's texcoords), 1 screen
uniform vec2 fill_screen_size;  // the bound framebuffer's size in pixels; read when fill_space is 1

void main()
{
    if (fill_channels == -1)
    {
        FragColor = fill_color;
        return;
    }
    if (fill_channels == 0)
        discard;

    vec2 uv = fill_space == 1 ? gl_FragCoord.xy / fill_screen_size : Texcoord;
    vec4 t = texture(fill_tex, uv);
    if (fill_channels == 3)
    {
        // A colour tex shows as it is: only the alpha applies.
        FragColor = vec4(t.rgb, fill_color.a);
        return;
    }
    // White pixels (1.0) -> full colour, black (0.0) -> transparent; invert flips that.
    float a = fill_color.a * abs(fill_invert - t.r);
    if (fill_channels == 2)
        a *= t.g; // no data is transparent
    FragColor = vec4(fill_color.rgb, a);
}
