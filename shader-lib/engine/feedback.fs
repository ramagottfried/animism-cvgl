#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D layer_tex;    // this frame's new content, premultiplied
uniform sampler2D prev_tex;     // the previous frame's loop buffer, premultiplied
uniform float fb;               // per-frame multiplier on the previous buffer
uniform float pregain;          // how much of the new content enters the loop
uniform sampler2D field_tex;    // flow field, camera texcoords per second
uniform float step_amt;         // amt * dt; 0 = no displacement
uniform mat3 field_map;         // screen texcoords -> the field's (camera) texcoords
uniform vec4 field_bounds;      // where the field is read: min.xy, max.xy
uniform mat2 vel_to_screen;     // camera-space velocity -> screen-space velocity
uniform sampler2D pregain_mask; // R value, G coverage (0 = no data: reads as 1)
uniform sampler2D fb_mask;
uniform float pregain_invert;   // 1 = the mask's value as 1 - value
uniform float fb_invert;
uniform float fb_mask_exp;      // 60 * dt; 0 = no time passing, no fade

void main()
{
    vec4 layer = texture(layer_tex, Texcoord);
    vec2 pm = texture(pregain_mask, Texcoord).rg;
    vec2 fm = texture(fb_mask, Texcoord).rg;
    float mp = mix(1.0, pregain_invert > 0.0 ? 1.0 - pm.r : pm.r, pm.g);
    float mf = mix(1.0, fb_invert > 0.0 ? 1.0 - fm.r : fm.r, fm.g);
    layer *= pregain * mp;
    // The mask is the share of the trails that survives each 1/60 s.
    float s = (mf >= 1.0 || fb_mask_exp <= 0.0) ? 1.0 : (mf <= 0.0 ? 0.0 : pow(mf, fb_mask_exp));

    // Resample the previous buffer along the field; outside the placed camera frame nothing moves,
    // and a read from outside the buffer is transparent rather than edge-clamped.
    vec2 p = Texcoord;
    if (step_amt != 0.0)
    {
        vec2 u = (field_map * vec3(Texcoord, 1.0)).xy;
        if (all(greaterThanEqual(u, field_bounds.xy)) && all(lessThanEqual(u, field_bounds.zw)))
            p = Texcoord - step_amt * (vel_to_screen * textureLod(field_tex, u, 0.0).rg);
    }
    bool inside = all(greaterThanEqual(p, vec2(0.0))) && all(lessThanEqual(p, vec2(1.0)));
    vec4 prev = inside ? texture(prev_tex, p) * (fb * s) : vec4(0.0);

    // New content over the faded trails, all four channels.
    FragColor = layer + prev * (1.0 - layer.a);
}
