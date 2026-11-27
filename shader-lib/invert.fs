/*{
  "DESCRIPTION": "Inverts colour.",
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "amount", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  vec4 c = unpremultiply(IMG_THIS_NORM_PIXEL(inputImage));
  c.rgb = mix(c.rgb, 1.0 - c.rgb, amount);
  FragColor = vec4(c.rgb * c.a, c.a);
}
