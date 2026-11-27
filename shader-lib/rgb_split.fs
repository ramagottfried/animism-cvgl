/*{
  "DESCRIPTION": "Splits red and blue apart along an angle; green stays put.",
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image", "LABEL": "Image" },
    { "NAME": "amount", "TYPE": "float", "LABEL": "Split distance", "DEFAULT": 0.01, "MIN": 0.0, "MAX": 0.05 },
    { "NAME": "angle", "TYPE": "float", "LABEL": "Split angle, degrees", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 360.0 }
  ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  vec2 offset = amount * vec2(cos(radians(angle)), sin(radians(angle)));
  vec4 r = IMG_NORM_PIXEL(inputImage, isf_FragNormCoord + offset);
  vec4 g = IMG_THIS_NORM_PIXEL(inputImage);
  vec4 b = IMG_NORM_PIXEL(inputImage, isf_FragNormCoord - offset);
  FragColor = vec4(r.r, g.g, b.b, max(r.a, max(g.a, b.a)));
}
