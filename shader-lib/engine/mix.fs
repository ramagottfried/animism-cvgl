#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D a_tex;    // unit 0
uniform sampler2D b_tex;    // unit 1
uniform sampler2D mask_tex; // unit 2
uniform int a_channels, b_channels;           // 0 no data, 1 mono, 2 mask, 3 colour
uniform int mask_channels;                    // -1 no mask, else as above
uniform int a_premultiplied, b_premultiplied; // colour only
uniform mat3 a_map, b_map, mask_map;          // screen texcoords -> each input's
uniform vec4 a_bounds, b_bounds, mask_bounds; // where each is read: min.xy, max.xy
uniform float amount;
uniform float mask_invert;

// The tex as a layer at white shows it, premultiplied; transparent where it has no data.
vec4 sampleTex(sampler2D t, int channels, mat3 map, vec4 bounds, int premultiplied)
{
  if (channels <= 0)
    return vec4(0.0);
  vec2 uv = (map * vec3(Texcoord, 1.0)).xy;
  if (any(lessThan(uv, bounds.xy)) || any(greaterThan(uv, bounds.zw)))
    return vec4(0.0);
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
    m = sampleTex(mask_tex, mask_channels, mask_map, mask_bounds, 1).a;
    if (mask_invert > 0.0)
      m = 1.0 - m;
  }
  float w = clamp(amount * m, 0.0, 1.0);
  FragColor = mix(sampleTex(a_tex, a_channels, a_map, a_bounds, a_premultiplied),
                  sampleTex(b_tex, b_channels, b_map, b_bounds, b_premultiplied), w);
}
