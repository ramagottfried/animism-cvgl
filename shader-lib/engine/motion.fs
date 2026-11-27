#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D field_tex; // flow field, camera texcoords per second
uniform mat3 screen_to_cam;  // screen texcoords -> camera texcoords
uniform float aspect;        // the field's width over its height
uniform float fresh;         // 1 = the field is current; 0 reads as still
uniform float tol;           // speed (frame heights per second) below which the value is 0
uniform float fade;          // speed range over which the value rises to 1; 0 = a hard edge
uniform float amount;        // /motion/mix: 0 = value 1 everywhere

// R: the value, G: the coverage (0 outside the camera image).
void main()
{
    vec2 u = (screen_to_cam * vec3(Texcoord, 1.0)).xy;
    if (!(all(greaterThanEqual(u, vec2(0.0))) && all(lessThanEqual(u, vec2(1.0)))))
    {
        FragColor = vec4(1.0, 0.0, 0.0, 0.0);
        return;
    }
    vec2 v = fresh > 0.0 ? textureLod(field_tex, u, 0.0).rg : vec2(0.0);
    float speed = length(vec2(v.x * aspect, v.y));
    float key = fade > 0.0 ? smoothstep(tol, tol + fade, speed) : step(tol, speed);
    FragColor = vec4(mix(1.0, key, amount), 1.0, 0.0, 0.0);
}
