#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D a_tex; // the first mask, or the absent mask
uniform sampler2D b_tex; // the second mask, or the absent mask
uniform bool a_invert;   // a's value as 1 - value; coverage untouched
uniform bool b_invert;
uniform int op;          // 0 multiply, 1 min, 2 max

// R: the value, G: the coverage. An input with no data at a pixel takes no part there: it is
// mixed toward the op's identity by its coverage.
void main()
{
    vec2 a = texture(a_tex, Texcoord).rg;
    vec2 b = texture(b_tex, Texcoord).rg;
    float va = a_invert ? 1.0 - a.r : a.r;
    float vb = b_invert ? 1.0 - b.r : b.r;
    float id = op == 2 ? 0.0 : 1.0;
    float ra = mix(id, va, a.g);
    float rb = mix(id, vb, b.g);
    float v = op == 0 ? ra * rb : (op == 1 ? min(ra, rb) : max(ra, rb));
    FragColor = vec4(v, max(a.g, b.g), 0.0, 0.0);
}
