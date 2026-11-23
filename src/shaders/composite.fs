#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D framebuffer_tex; // the loop buffer, premultiplied

void main()
{
    vec4 c = texture(framebuffer_tex, Texcoord);

    // The screen blend is SRC_ALPHA / ONE_MINUS_SRC_ALPHA, so hand it straight alpha.
    vec3 rgb = (c.a > 0.0) ? c.rgb / c.a : vec3(0.0);
    FragColor = vec4(rgb, c.a);
}
