/*{
  "DESCRIPTION": "Copies its image: the placement reference.",
  "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" } ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  FragColor = IMG_THIS_NORM_PIXEL(inputImage);
}
