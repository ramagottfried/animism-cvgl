#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D tex;      // a CV tex: grey (GL_RED into RGB) or BGR (into RGBA)
uniform mat3 map;           // screen texcoords -> the tex's
uniform vec4 bounds;        // where the tex is read: min.xy, max.xy
uniform int channels;       // 1 or 3

// R: the value (the grey level; a colour tex reads as its brightness), G: the coverage (0 outside
// the placed image).
void main()
{
    vec2 u = (map * vec3(Texcoord, 1.0)).xy;
    if (!(all(greaterThanEqual(u, bounds.xy)) && all(lessThanEqual(u, bounds.zw))))
    {
        FragColor = vec4(1.0, 0.0, 0.0, 0.0);
        return;
    }
    vec4 t = textureLod(tex, u, 0.0);
    float v = channels == 3 ? dot(t.rgb, vec3(0.299, 0.587, 0.114)) : t.r;
    FragColor = vec4(v, 1.0, 0.0, 0.0);
}
