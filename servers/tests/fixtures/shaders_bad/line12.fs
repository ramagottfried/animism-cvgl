/*{
  "INPUTS": [
    { "NAME": "amount", "TYPE": "float" }
  ]
}*/
#version 330 core
out vec4 FragColor;
// The error below is on line 12 of this file.
//
void main()
{
  FragColor = vec4(undeclared_on_line_12, amount, 0.0, 1.0);
}
