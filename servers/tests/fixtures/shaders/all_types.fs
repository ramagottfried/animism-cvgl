/*{
  "INPUTS": [
    { "NAME": "img", "TYPE": "image" },
    { "NAME": "f", "TYPE": "float", "LABEL": "Level", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 2.0 },
    { "NAME": "g", "TYPE": "float" },
    { "NAME": "on", "TYPE": "bool", "DEFAULT": true },
    { "NAME": "l", "TYPE": "long", "DEFAULT": 3, "MIN": 1, "MAX": 5 },
    { "NAME": "c", "TYPE": "color", "DEFAULT": [0.2, 0.4, 0.6, 1.0] },
    { "NAME": "p", "TYPE": "point2D", "MIN": [-1.0, -2.0], "MAX": [3.0, 4.0] }
  ]
}*/
#version 330 core
out vec4 FragColor;
// Five strips left to right: f and g, on, l, c, and in the last p above and img below.
void main()
{
  vec2 t = isf_FragNormCoord;
  if (t.x < 0.2)
    FragColor = vec4(f, g, 0.0, 1.0);
  else if (t.x < 0.4)
    FragColor = vec4(on ? 1.0 : 0.0, 0.0, 0.0, 1.0);
  else if (t.x < 0.6)
    FragColor = vec4(float(l) / 10.0, 0.0, 0.0, 1.0);
  else if (t.x < 0.8)
    FragColor = c;
  else if (t.y > 0.5)
    FragColor = vec4(p, 0.0, 1.0);
  else
    FragColor = IMG_THIS_NORM_PIXEL(img);
}
