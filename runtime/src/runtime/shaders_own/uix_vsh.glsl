#version 460
// (7.32) The interface over a made picture (fga_out_fsh.glsl, adds()): two triangles for each of 40 x 30 tiles of the picture that the map names, none for the others.
// In floats, as late_vsh.glsl (the compiler's integer division is wrong).
layout (binding = 0) uniform sampler2D KNOWN;   // the map: 1 or 0
void main()
{
    float v = float(gl_VertexID), i = floor((v + 0.5) * (1.0 / 6.0)), c = v - i * 6.0;
    float ty = floor((i + 0.5) * (1.0 / 40.0)), tx = i - ty * 40.0;
    vec2 k = vec2(c == 1.0 || c == 3.0 || c == 4.0 ? 1.0 : 0.0, c == 2.0 || c == 4.0 || c == 5.0 ? 1.0 : 0.0), p = (vec2(tx, ty) + k) * vec2(2.0 / 40.0, 2.0 / 30.0);
    gl_Position = texelFetch(KNOWN, ivec2(vec2(tx, ty)), 0).x > 0.5 ? vec4(p.x - 1.0, 1.0 - p.y, 0.0, 1.0) : vec4(2.0, 2.0, 0.0, 1.0);
}
