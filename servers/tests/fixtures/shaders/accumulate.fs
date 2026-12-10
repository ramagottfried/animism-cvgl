/*{
  "PERSISTENT": true,
  "INPUTS": [
    { "NAME": "amount", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "shift", "TYPE": "float", "DEFAULT": 0.0, "MIN": -1.0, "MAX": 1.0 }
  ]
}*/
#version 330 core
out vec4 FragColor;
// Every channel is amount more than LASTFRAME's, read shift to the right.
void main()
{
  vec4 last = IMG_NORM_PIXEL(LASTFRAME, isf_FragNormCoord + vec2(shift, 0.0));
  FragColor = last + vec4(amount);
}
