#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D fill_tex;
uniform vec4 fill_color;
uniform float fill_invert;      // 0.0 = normal, 1.0 = inverted (mono and mask only)
uniform int fill_channels;      // -1 solid colour, 0 nothing, 1 mono, 2 mask (R value, G coverage), 3 colour
uniform mat3 fill_map;          // screen texcoords -> the tex's
uniform vec4 fill_bounds;       // where the tex is read: min.xy, max.xy; nothing is drawn outside
uniform int fill_premultiplied; // colour only: the tex holds premultiplied alpha
uniform vec2 fill_screen_size;  // the bound framebuffer's size in pixels

uniform sampler2D mask_tex;     // the layer mask's tex (unit 1)
uniform int mask_channels;      // -1 no mask, 0 no data, 1 mono, 2 mask, 3 colour
uniform mat3 mask_map;          // screen texcoords -> the mask's
uniform vec4 mask_bounds;       // where the mask is read: min.xy, max.xy; outside it is 0
uniform float mask_invert;      // the mask as 1 - m

bool inside(vec2 uv, vec4 bounds)
{
    return all(greaterThanEqual(uv, bounds.xy)) && all(lessThanEqual(uv, bounds.zw));
}

// The alpha the layer mask leaves: no data hides.
float maskAlpha()
{
    if (mask_channels == -1)
        return 1.0;
    float m = 0.0;
    if (mask_channels > 0)
    {
        vec2 uv = (mask_map * vec3(gl_FragCoord.xy / fill_screen_size, 1.0)).xy;
        if (inside(uv, mask_bounds))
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

    vec2 uv = (fill_map * vec3(gl_FragCoord.xy / fill_screen_size, 1.0)).xy;
    if (!inside(uv, fill_bounds))
        discard;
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
