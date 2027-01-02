#version 450 core
// (7.32) Where is the interface? A texel for each of 40 x 30 tiles of the picture: 1: there, or less than half a tile round it, it lets through less than all. (Where a window slides it is a little farther on in the next frame.)
layout (binding = 0) uniform sampler2D THROUGH;  // what the interface lets through; the smallest of the four that a bilinear read takes
layout (location = 0) out vec4 o;
void main()
{
    float m = 1.0;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) { vec3 t = textureLod(THROUGH, (gl_FragCoord.xy + (vec2(float(x), float(y)) - 3.5) * 0.25) * vec2(1.0 / 40.0, 1.0 / 30.0), 0.0).rgb; m = min(m, min(t.r, min(t.g, t.b))); }
    o = vec4(m < 0.999 ? 1.0 : 0.0);
}
