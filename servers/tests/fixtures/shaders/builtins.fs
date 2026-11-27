/*{
  "INPUTS": []
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  if (isf_FragNormCoord.x < 0.5)
    FragColor = vec4(TIME * 10.0, TIMEDELTA * 60.0, float(FRAMEINDEX) / 10.0, RENDERSIZE.x / 1000.0);
  else
    FragColor = vec4(RENDERSIZE.y / 1000.0, 0.0, 0.0, 1.0);
}
