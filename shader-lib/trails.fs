/*{
  "DESCRIPTION": "Trails: what was drawn fades over decay seconds.",
  "PERSISTENT": true,
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "decay", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 60.0,
      "LABEL": "Seconds for the trails to fall to -60 dB (0 = no trails)" }
  ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  vec4 c = IMG_THIS_PIXEL(inputImage);
  float k = decay > 0.0 ? pow(0.001, TIMEDELTA / decay) : 0.0;
  FragColor = c + IMG_THIS_PIXEL(LASTFRAME) * k * (1.0 - c.a);
}
