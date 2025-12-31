#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D mask_tex;
uniform vec4 mask_color;
uniform float mask_invert;  // 0.0 = normal, 1.0 = inverted

void main()
{
    // Sample the grayscale mask texture (assume single channel or R channel)
    float mask_value = texture(mask_tex, Texcoord).r;
    
    // Apply invert: abs(mask_invert - mask_value) flips when mask_invert = 1.0
    mask_value = abs(mask_invert - mask_value);
    
    // Output: solid color with alpha modulated by mask value
    // White pixels (1.0) → full mask_color, black pixels (0.0) → transparent
    FragColor = vec4(mask_color.rgb, mask_color.a * mask_value);
}
