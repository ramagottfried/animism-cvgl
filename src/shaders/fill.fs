#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D fill_tex;
uniform vec4 fill_color;
uniform float fill_invert;      // 0.0 = normal, 1.0 = inverted (mono and mask only)
uniform int fill_channels;      // -1 solid colour, 0 nothing, 1 mono, 2 mask (R value, G coverage), 3 colour
uniform int fill_space;         // 0 camera (the mesh's texcoords), 1 screen
uniform int fill_premultiplied; // colour only: the tex holds premultiplied alpha
uniform vec2 fill_screen_size;  // the bound framebuffer's size in pixels; read when a space is screen

uniform sampler2D mask_tex;     // the layer mask's tex (unit 1)
uniform int mask_channels;      // -1 no mask, 0 no data, 1 mono, 2 mask, 3 colour
uniform int mask_space;         // 0 camera, 1 screen
uniform float mask_invert;      // the mask as 1 - m
uniform mat3 screen_to_cam;     // screen texcoords -> camera texcoords

// The alpha the layer mask leaves: no data hides.
float maskAlpha()
{
    if (mask_channels == -1)
        return 1.0;
    float m = 0.0;
    if (mask_channels > 0)
    {
        vec2 uv = gl_FragCoord.xy / fill_screen_size;
        bool inside = true;
        if (mask_space == 0)
        {
            uv = (screen_to_cam * vec3(uv, 1.0)).xy;
            inside = all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
        }
        if (inside)
        {
            vec4 t = textureLod(mask_tex, uv, 0.0);
            m = mask_channels == 1 ? t.r : (mask_channels == 2 ? t.r * t.g : t.a);
        }
    }
    return mask_invert > 0.0 ? 1.0 - m : m;
}

void main()
{
    float ma = maskAlpha();
    if (fill_channels == -1)
    {
        FragColor = vec4(fill_color.rgb, fill_color.a * ma);
        return;
    }
    if (fill_channels == 0)
        discard;

    vec2 uv = fill_space == 1 ? gl_FragCoord.xy / fill_screen_size : Texcoord;
    vec4 t = texture(fill_tex, uv);
    if (fill_channels == 3)
    {
        vec4 c = t;
        if (fill_premultiplied == 1)
            c = t.a > 0.0 ? vec4(t.rgb / t.a, t.a) : vec4(0.0);
        FragColor = vec4(c.rgb, c.a * fill_color.a * ma);
        return;
    }
    // White pixels (1.0) -> full colour, black (0.0) -> transparent; invert flips that.
    float a = fill_color.a * abs(fill_invert - t.r);
    if (fill_channels == 2)
        a *= t.g; // no data is transparent
    FragColor = vec4(fill_color.rgb, a * ma);
}
