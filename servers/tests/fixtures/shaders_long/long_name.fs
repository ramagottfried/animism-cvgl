/*{
  "DESCRIPTION": "Writes an input whose name is longer than 27 characters.",
  "INPUTS": [
    { "NAME": "aVeryLongInputNameThatPassesTheOldLimit", "TYPE": "float", "DEFAULT": 0.25 }
  ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  FragColor = vec4(aVeryLongInputNameThatPassesTheOldLimit, 0.0, 0.0, 1.0);
}
