#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D layer_tex; // this frame's new content, premultiplied
uniform float target;        // the luma keyed out
uniform float tol;           // luma distance from target that is fully keyed (value 0)
uniform float fade;          // luma range over which the value rises to 1; 0 = a hard edge
uniform float amount;        // /lumakey/mix: 0 = value 1 everywhere

// R: the value, G: the coverage (0 where nothing is drawn).
void main()
{
    vec4 c = texture(layer_tex, Texcoord);
    if (c.a == 0.0)
    {
        FragColor = vec4(1.0, 0.0, 0.0, 0.0);
        return;
    }
    float luma = dot(c.rgb / c.a, vec3(0.299, 0.587, 0.114));
    float d = abs(luma - target);
    float key = fade > 0.0 ? smoothstep(tol, tol + fade, d) : step(tol, d);
    FragColor = vec4(mix(1.0, key, amount), 1.0, 0.0, 0.0);
}
