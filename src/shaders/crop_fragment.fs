#version 330 core

in vec2 Texcoord;
out vec4 screen_outColor;

uniform sampler2D framebuffer_tex;
uniform float alpha_power; // <-- alpha curve control

uniform vec4 vignette_xyr_aspect;
uniform float vignette_fadeSize;

uniform float time;

uniform float noise_mult;
uniform float noise_mix;

uniform float contrast;
uniform float brightness;
uniform float saturation;
uniform float gamma;

uniform vec2 drawRange_y;
uniform vec2 drawRange_x;
uniform float drawRange_feather;

// make crop params, startxy, endxy 0-1

highp float rand(vec2 co)
{
    highp float a = 12.9898;
    highp float b = 78.233;
    highp float c = 43758.5453;
    highp float dt= dot(co.xy ,vec2(a,b));
    highp float sn= mod(dt,3.14);
    return fract(sin(sn) * c);
}

void main()
{

    vec2 texcord0 = vec2(Texcoord.x, Texcoord.y);
    vec4 tex_samp = texture( framebuffer_tex, texcord0 );

    // --- Color Correction ---
    vec3 color = tex_samp.rgb;

    // 1. Brightness
    color += brightness;

    // 2. Contrast
    color = (color - 0.5) * contrast + 0.5;

    // 3. Saturation
    float gray = dot(color, vec3(0.299, 0.587, 0.114));
    color = mix(vec3(gray), color, saturation);

    // 4. Gamma
    // Avoid negative values for pow
    color = max(color, 0.0);
    // Standard gamma correction is pow(color, 1.0/gamma), but for "curve for blacks"
    // a simple power function is often used directly or inversely.
    // ScreenShaderSpec defaults gamma to 1.0. 
    // If gamma != 1.0, apply correction (otherwise skip expensive pow)
    if (abs(gamma - 1.0) > 0.01) {
        color = pow(color, vec3(1.0 / gamma)); 
    }

    tex_samp.rgb = color;
    // ------------------------

    vec4 bw_noise_mult = tex_samp;
    if (noise_mult > 0.001) {
        vec4 bw_noise = vec4( vec3( rand(texcord0 + fract(time)) ), 1.0);
        bw_noise_mult = mix(bw_noise, bw_noise * tex_samp, noise_mult);
    }

    vec4 outSamp = tex_samp; // mix(tex_samp, bw_noise_mult, noise_mix);

    // Edge mask: x = (left, right), y = (top, bottom), 0-1 image coordinates.
    // The feather fades inward from each cut, so 0 is a hard edge.
    vec4 edgeDist = vec4(Texcoord.x - drawRange_x.x, drawRange_x.y - Texcoord.x,
                         Texcoord.y - drawRange_y.x, drawRange_y.y - Texcoord.y);
    vec4 edgeFade = (drawRange_feather > 0.0)
                        ? smoothstep(vec4(0.0), vec4(drawRange_feather), edgeDist)
                        : step(vec4(0.0), edgeDist);
    float edgeMask = edgeFade.x * edgeFade.y * edgeFade.z * edgeFade.w;
    outSamp = mix(vec4(0, 0, 0, 1), outSamp, edgeMask);

    // Vignette Logic - Applied to both video frames and processed output if configured
    // r < -0.5: Disabled (Passthrough)
    // r >= 0.0: Active (0 is black)
    
    if (vignette_xyr_aspect.z > -0.5)
    {
        float rad = vignette_xyr_aspect.z;
        float aspect = vignette_xyr_aspect.w;

        // Valid aspect? Default to 1.0 to avoid divide-by-zero or bad math
        if (aspect < 0.01) aspect = 1.0;

        vec2 uv = Texcoord;
        vec2 center = vignette_xyr_aspect.xy;

        // Correct for aspect ratio: scale X to make units square relative to Y height
        uv.x *= aspect;
        center.x *= aspect;

        float dist = distance(uv, center);

        // Explicitly close vignette (black) if radius is approx 0
        if (rad < 0.001)
        {
             outSamp = vec4(0,0,0,1);
        }
        else 
        {
            if( dist < rad )
            {
                ; // Inside radius: full opacity
            }
            else if( (dist - rad) <= vignette_fadeSize )
            {
                // Smooth fade from radius to radius + fadeSize using cubic ease-out
                float fade = 1.0 - (dist - rad) / vignette_fadeSize;
                outSamp *= fade*fade*fade;
            }
            else
            {
                // Outside fade: black
                outSamp = vec4(0,0,0,1);
            }
        }
        
        vec4 final_color = outSamp;
        final_color.a = pow(outSamp.a, alpha_power);
        outSamp = final_color;
    }

    screen_outColor = outSamp;


}




/*
vec4 color_noise = vec4(    rand(Texcoord + fract(time) * floor(time + 1) ),
                            rand(Texcoord + fract(time) * floor(time + 2) ),
                            rand(Texcoord + fract(time) * floor(time + 3) ),
                            1.0);
*/

