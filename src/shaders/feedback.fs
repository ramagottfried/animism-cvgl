#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D layer_tex; // this frame's new content, premultiplied
uniform sampler2D prev_tex;  // the previous frame's loop buffer, premultiplied
uniform float keep;          // per-frame multiplier on the previous buffer
uniform float feed_in;       // how much of the new content enters the loop
uniform sampler2D field_tex; // flow field, camera texcoords per second
uniform float step_amt;      // amt * dt; 0 = no displacement
uniform mat3 screen_to_cam;  // screen texcoords -> camera texcoords
uniform mat2 vel_to_screen;  // camera-space velocity -> screen-space velocity
uniform float key_target;    // luma key on the feed-in: luma that stays out of the loop
uniform float key_tol;
uniform float key_fade;
uniform float key_mix;       // 0 = no key
uniform float key_erase;     // 1 = keyed pixels also clear the previous buffer

void main()
{
    vec4 layer = texture(layer_tex, Texcoord);
    // Luma key (2021 luma_alpha_color.fs): new content near key_target does not enter, so the
    // previous buffer shows there.
    vec3 rgb = layer.a > 0.0 ? layer.rgb / layer.a : vec3(0.0);
    float luma = dot(rgb, vec3(0.299, 0.587, 0.114));
    float key = smoothstep(key_tol, key_tol + key_fade, abs(luma - key_target));
    layer *= feed_in * mix(1.0, key, key_mix);
    // Erase: keyed pixels clear the loop too, so whatever is under it on screen shows there.
    float keep_prev = mix(1.0, key, key_mix * key_erase);

    // Resample the previous buffer along the field; outside the camera frame nothing moves, and a
    // read from outside the buffer is transparent rather than edge-clamped.
    vec2 p = Texcoord;
    if (step_amt != 0.0)
    {
        vec2 u = (screen_to_cam * vec3(Texcoord, 1.0)).xy;
        if (all(greaterThanEqual(u, vec2(0.0))) && all(lessThanEqual(u, vec2(1.0))))
            p = Texcoord - step_amt * (vel_to_screen * textureLod(field_tex, u, 0.0).rg);
    }
    bool inside = all(greaterThanEqual(p, vec2(0.0))) && all(lessThanEqual(p, vec2(1.0)));
    vec4 prev = inside ? texture(prev_tex, p) * (keep * keep_prev) : vec4(0.0);

    // New content over the faded trails, all four channels.
    FragColor = layer + prev * (1.0 - layer.a);
}
