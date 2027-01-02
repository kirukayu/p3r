#version 460
// The made picture's side by the next frame (people_next.glsl): a ribbon along each of the four sides, as wide at every place as what lies there needs: the newest picture's own side goes in by so much there, the more the nearer a thing is. (Four strips as wide as what is a metre away would need took half a
// millisecond to find out pixel by pixel that there is nothing to do; asked tile by tile here, twenty-five reads for each corner of each tile, longer still.)
layout (binding = 0) uniform sampler2D FAR;      // the next frame's depth; point
layout (binding = 2, std140) uniform Ours { vec4 SIZE; };      // common.glsl's: xy: the output, zw: 1 over it
layout (binding = 3, std140) uniform Next { vec4 TO[4]; vec4 BACK[4]; vec4 ON[4]; vec4 VIEW1; vec4 TEX1; };      // people_next.glsl's
vec4 by(vec4 a, vec4 b, vec4 c, vec4 d, vec3 p) { return fma(a, vec4(p.x), fma(b, vec4(p.y), fma(c, vec4(p.z), d))); }
vec2 clip(vec2 u) { return fma(u, vec2(2.0, -2.0), vec2(-1.0, 1.0)); }
vec2 place(vec4 h) { return fma(h.xy / h.w, vec2(0.5, -0.5), vec2(0.5)); }
// Where the place u of the newest picture's side comes to lie in this one if what is there is so far away.
vec2 made(vec2 u, float z) { vec4 h = by(ON[0], ON[1], ON[2], ON[3], vec3(clip(u), z)); return place(by(TO[0], TO[1], TO[2], TO[3], h.xyz / h.w)); }
void main()
{
    float v = float(gl_VertexID), k = floor((v + 0.5) * 0.5), inner = v - 2.0 * k, side = float(gl_InstanceID);
    bool up = side == 1.0 || side == 3.0, last = side > 1.5;      // the left, the top, the right, the bottom
    float along = min(k * 64.0, up ? SIZE.x : SIZE.y);
    vec2 e = last ? vec2(1.0) : vec2(0.0), px = up ? vec2(along * SIZE.z, e.y) : vec2(e.x, along * SIZE.w);      // the place on the side
    vec2 in_ = (up ? vec2(0.0, SIZE.w) : vec2(SIZE.z, 0.0)) * (last ? -1.0 : 1.0), to_ = up ? vec2(SIZE.z, 0.0) : vec2(0.0, SIZE.w);      // a pixel inward, one along
    // (All eight reads at once. One after the other they were half a millisecond: a corner waits for each, and only a few corners are at work together.)
#define AT_(i_, a_) textureGather(FAR, fma(clamp(px + in_ * (i_) + to_ * (a_), vec2(0.002), vec2(0.998)), VIEW1.xy, VIEW1.zw) * TEX1.xy)
    vec4 a0 = AT_(6.0, -24.0), a1 = AT_(6.0, 0.0), a2 = AT_(6.0, 24.0), a3 = AT_(36.0, -14.0), a4 = AT_(36.0, 14.0), a5 = AT_(70.0, -26.0), a6 = AT_(70.0, 4.0), a7 = AT_(110.0, 20.0);
    vec4 near4 = max(max(max(a0, a1), max(a2, a3)), max(max(a4, a5), max(a6, a7))), far4 = min(min(min(a0, a1), min(a2, a3)), min(min(a4, a5), min(a6, a7)));
    vec2 a = made(px, max(max(near4.x, near4.y), max(near4.z, near4.w))), b = made(px, min(min(far4.x, far4.y), min(far4.z, far4.w)));
    vec2 d2 = vec2(up ? (a.y - e.y) * SIZE.y : (a.x - e.x) * SIZE.x, up ? (b.y - e.y) * SIZE.y : (b.x - e.x) * SIZE.x) * (last ? -1.0 : 1.0);
    float d = max(d2.x, d2.y); d = d > 1.0 ? min(d + 6.0, 200.0) : 0.0;
    gl_Position = vec4(clip(px + in_ * (d * inner)), 0.0, 1.0);
}
