// Supplied to every user operation (G4). An image input's NAME is #defined to its unit, so it
// is read only through the IMG_ functions, which place it as a layer at white shows it.
in vec2 Texcoord;
#define isf_FragNormCoord Texcoord

uniform vec2 RENDERSIZE; // the screen's size in pixels
uniform float TIME;      // scene time, seconds
uniform float TIMEDELTA; // this frame's dt
uniform int FRAMEINDEX;  // renders since the scene started, from 0
uniform mat3 _isf_screen_to_cam;

uniform sampler2D _isf_tex0, _isf_tex1, _isf_tex2, _isf_tex3, _isf_tex4, _isf_tex5, _isf_tex6,
    _isf_tex7;
uniform int _isf_ch0, _isf_ch1, _isf_ch2, _isf_ch3, _isf_ch4, _isf_ch5, _isf_ch6, _isf_ch7;
uniform int _isf_sp0, _isf_sp1, _isf_sp2, _isf_sp3, _isf_sp4, _isf_sp5, _isf_sp6, _isf_sp7;
uniform int _isf_pm0, _isf_pm1, _isf_pm2, _isf_pm3, _isf_pm4, _isf_pm5, _isf_pm6, _isf_pm7;

// mix.fs's sampleTex, with the coordinate as an argument.
vec4 _isf_place(sampler2D t, int channels, int space, int premultiplied, vec2 uv)
{
  if (channels <= 0)
    return vec4(0.0);
  if (space == 0)
  {
    uv = (_isf_screen_to_cam * vec3(uv, 1.0)).xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
      return vec4(0.0);
  }
  vec4 c = textureLod(t, uv, 0.0);
  if (channels == 3)
    return premultiplied == 1 ? c : vec4(c.rgb * c.a, c.a);
  return vec4(channels == 2 ? c.r * c.g : c.r);
}

vec4 _isf_pixel(int i, vec2 uv)
{
  if (i == 0) return _isf_place(_isf_tex0, _isf_ch0, _isf_sp0, _isf_pm0, uv);
  if (i == 1) return _isf_place(_isf_tex1, _isf_ch1, _isf_sp1, _isf_pm1, uv);
  if (i == 2) return _isf_place(_isf_tex2, _isf_ch2, _isf_sp2, _isf_pm2, uv);
  if (i == 3) return _isf_place(_isf_tex3, _isf_ch3, _isf_sp3, _isf_pm3, uv);
  if (i == 4) return _isf_place(_isf_tex4, _isf_ch4, _isf_sp4, _isf_pm4, uv);
  if (i == 5) return _isf_place(_isf_tex5, _isf_ch5, _isf_sp5, _isf_pm5, uv);
  if (i == 6) return _isf_place(_isf_tex6, _isf_ch6, _isf_sp6, _isf_pm6, uv);
  if (i == 7) return _isf_place(_isf_tex7, _isf_ch7, _isf_sp7, _isf_pm7, uv);
  return vec4(0.0);
}

#define IMG_NORM_PIXEL(i, uv) _isf_pixel(i, uv)
#define IMG_PIXEL(i, p) _isf_pixel(i, (p) / RENDERSIZE)
#define IMG_THIS_NORM_PIXEL(i) _isf_pixel(i, isf_FragNormCoord)
#define IMG_THIS_PIXEL(i) _isf_pixel(i, isf_FragNormCoord)
#define IMG_SIZE(i) RENDERSIZE

// Straight colour from premultiplied: for colour curves (G4 item 6). Transparent stays 0.
vec4 unpremultiply(vec4 c)
{
  return c.a > 0.0 ? vec4(c.rgb / c.a, c.a) : vec4(0.0);
}
