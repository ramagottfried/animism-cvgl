#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D in_tex;       // the tex keyed (unit 0)
uniform int in_channels;        // 1 mono, 2 mask (R value, G coverage), 3 colour
uniform mat3 in_map;            // screen texcoords -> the input's
uniform vec4 in_bounds;         // where the input is read: min.xy, max.xy; outside it is no data
uniform int in_premultiplied;   // colour only
uniform float luma;             // the luma keyed out
uniform float tol;              // luma distance from luma that is fully keyed (value 0)
uniform float fade;             // luma range over which the value rises to 1; 0 = a hard edge
uniform float amount;           // /lumakey/mix: 0 = value 1 everywhere

// R: the value, G: the coverage (0 where there is no data).
void main()
{
    vec2 uv = (in_map * vec3(Texcoord, 1.0)).xy;
    if (any(lessThan(uv, in_bounds.xy)) || any(greaterThan(uv, in_bounds.zw)))
    {
        FragColor = vec4(1.0, 0.0, 0.0, 0.0); // no data
        return;
    }
    vec4 c = textureLod(in_tex, uv, 0.0);
    float cover = 1.0, l;
    if (in_channels == 2)
    {
        cover = c.g;
        l = c.r;
    }
    else if (in_channels == 1)
        l = c.r;
    else
    {
        if (in_premultiplied == 1)
        {
            if (c.a == 0.0)
            {
                FragColor = vec4(1.0, 0.0, 0.0, 0.0);
                return;
            }
            c.rgb /= c.a;
        }
        l = dot(c.rgb, vec3(0.299, 0.587, 0.114));
    }
    float d = abs(l - luma);
    float key = fade > 0.0 ? smoothstep(tol, tol + fade, d) : step(tol, d);
    FragColor = vec4(mix(1.0, key, amount), cover, 0.0, 0.0);
}
