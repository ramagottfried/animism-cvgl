#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D a_tex;    // unit 0
uniform sampler2D b_tex;    // unit 1
uniform sampler2D mask_tex; // unit 2
uniform int a_channels, b_channels;           // 0 no data, 1 mono, 2 mask, 3 colour
uniform int mask_channels;                    // -1 no mask, else as above
uniform int a_space, b_space, mask_space;     // 0 camera, 1 screen
uniform int a_premultiplied, b_premultiplied; // colour only
uniform mat3 screen_to_cam;
uniform float amount;
uniform float mask_invert;

// The tex as a layer at white shows it, premultiplied; transparent where it has no data.
vec4 sampleTex(sampler2D t, int channels, int space, int premultiplied)
{
  if (channels <= 0)
    return vec4(0.0);
  vec2 uv = Texcoord;
  if (space == 0)
  {
    uv = (screen_to_cam * vec3(Texcoord, 1.0)).xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
      return vec4(0.0);
  }
  vec4 c = textureLod(t, uv, 0.0);
  if (channels == 3)
    return premultiplied == 1 ? c : vec4(c.rgb * c.a, c.a);
  return vec4(channels == 2 ? c.r * c.g : c.r);
}

void main()
{
  float m = 1.0;
  if (mask_channels != -1)
  {
    m = sampleTex(mask_tex, mask_channels, mask_space, 1).a;
    if (mask_invert > 0.0)
      m = 1.0 - m;
  }
  float w = clamp(amount * m, 0.0, 1.0);
  FragColor = mix(sampleTex(a_tex, a_channels, a_space, a_premultiplied),
                  sampleTex(b_tex, b_channels, b_space, b_premultiplied), w);
}
