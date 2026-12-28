#version 450 core
// People between two poses (sf357), pass "was" (input resolution, no colour target), right behind "mark", in the tiles somebody was in: what the newest picture hides of people and the last one still showed. A sword sweeps over a leg: in the newest picture it lies
// on the thigh, half a frame earlier it did not yet, and no texel of the newest picture knows the thigh there: the floor was seen through it. Whoever goes behind a door frame, a foot behind the other leg: the same.
// "mark" has left in CAME, for each texel of the LAST picture, which texel of the newest one has come from it. A texel of somebody that nobody has come from is seen no more: it goes the way of those around it on the same surface that are still to be seen, else the way it
// went before, and marks the cell where it is between the two. The nearest wins, as in "mark"; of two as near the newest picture's (their 0x20000).
//   a mark: fga_mark.glsl's without 0x20000: the texel it leads to is the last picture's
layout (binding = 1) uniform sampler2D DEPTH;    // the newest picture's
layout (binding = 3) uniform sampler2D WHOLE;    // the mean way of whoever is there (late_body.glsl); bilinear
layout (binding = 4) uniform sampler2D WAS_WAY;  // the last picture's motion and depth (pass 1's)
layout (binding = 5) uniform sampler2D WAS_DEPTH;
layout (binding = 6) uniform usampler2D CAME;    // late_mark.glsl
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
layout (binding = 1, r8) writeonly uniform image2D LANDS;
#define LATE 1
#define WAS 1
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // xy: the output, zw: 1 over it
    vec4 VIEW_;     // xy: the view in texels, zw: 1 over it
    vec4 TEXEL;     // xy: 1 / the input-sized targets' size; zw: the jitter, in texels
    vec4 STEP;      // x: how far what moves by itself goes on, in ways of its last frame; y: how far apart two motions may lie, output pixels
    vec4 BACK[4];   // this picture's clip space to the last one's (columns: the view buffer's 122 to 125)
    vec4 AHEAD[4];  // this picture's clip space to the made one's (columns)
    vec4 SCALE;     // xy: pixels of the made picture to the cells' texture coordinates; zw: a way in NDC to one in output pixels
    vec4 REST;      // xy: the last cell's middle in texture coordinates; zw: half a cell back
    vec4 TILE_;     // xy: a texel of the view to the tiles' texture coordinates
#if defined(LATE) || defined(BODY)
    vec4 LAST_;     // the last picture's view in texels, its jitter
    vec4 MAP_;      // xy: a pixel of the output to the tile maps' texture coordinates; zw: a texel of the view to the velocity's
    vec4 PACE_;     // xy: a texel of the view to late_body.glsl's texture coordinates (STEP.z: how much of the body's mean way they go on by)
#ifdef WAS
    vec4 ON[4];     // the last picture's clip space to this one's (columns)
    vec4 WAS_BACK[4]; // ... and to that of the one before it
#endif
#endif
};
#if defined(LATE) || defined(BODY)
#define FAR 0.75        // NDC a frame, 480 pixels across, 270 down: whoever is that far from where they were has been put there (sf353): nobody is shown half way to it
#endif
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

#ifndef SAME
#define SAME 0.02       // depths this close: one surface
#endif
#ifndef HIDES
#define HIDES 1.012     // so much nearer: it is in front of them
#endif
#ifndef BACKED
#define BACKED 0.99     // the marks lie so much farther away: where the newest picture shows the same surface, its own win
#endif
#ifndef ABOUT
#define ABOUT 10.0      // texels: so far from where the old way leads it may be
#endif
float seen(vec2 t) { return textureLod(DEPTH, t * TEXEL.xy, 0.0).x; }
vec2 place(vec2 n) { return fma(n, vec2(0.5, -0.5), vec2(0.5)); }
float depth(uint e) { return unpackHalf2x16(e >> 18).x; }
float near4(uvec4 e, float z)      // is one of the four on a surface as deep as z
{
    vec2 a = unpackHalf2x16((e.x >> 18) | ((e.y >> 18) << 16)), b = unpackHalf2x16((e.z >> 18) | ((e.w >> 18) << 16)); vec4 d = abs(vec4(a, b) - z);
    return min(min(d.x, d.y), min(d.z, d.w));
}
void main()
{
    vec2 t = floor(gl_FragCoord.xy * VIEW_.zw * LAST_.xy) + 0.5, at = t * TEXEL.xy, h = TEXEL.xy * 0.5;
    vec4 a = textureGather(WAS_DEPTH, at - h), b = textureGather(WAS_DEPTH, at + h);
    // Theirs, and no edge of anybody's within a texel: the depth is the nearest around, beside an edge it is another surface's.
    float hi = max(max(max(a.x, a.y), max(a.z, a.w)), max(max(b.x, b.y), max(b.z, b.w))), lo = min(min(min(a.x, a.y), min(a.z, a.w)), min(min(b.x, b.y), min(b.z, b.w))), z = a.y;
    if ((packHalf2x16(a.xy) & packHalf2x16(a.zw) & packHalf2x16(b.xy) & packHalf2x16(b.zw) & 0x10001u) == 0x10001u && hi - lo <= SAME * hi && min(near4(textureGather(CAME, at - h), z), near4(textureGather(CAME, at + h), z)) > SAME * z)
    {
        vec2 u = (t - LAST_.zw) / LAST_.xy, n = fma(u, vec2(2.0, -2.0), vec2(-1.0, 1.0));
        vec4 p = fma(ON[0], vec4(n.x), fma(ON[1], vec4(n.y), fma(ON[2], vec4(z), ON[3])));
        vec2 stay = place(p.xy / p.w), jump = abs(stay - u); float zn = p.z / p.w;
        vec3 b_ = fma(WAS_BACK[0].xyw, vec3(n.x), fma(WAS_BACK[1].xyw, vec3(n.y), fma(WAS_BACK[2].xyw, vec3(z), WAS_BACK[3].xyw))); vec2 m = textureLod(WAS_WAY, at, 0.0).xy;
        vec2 before = (vec2(unlog(m.x), unlog(m.y)) - (n - b_.xy / b_.z)) * vec2(0.5, -0.5);        // what it had gone by itself the picture before
        // Is there anything nearer about where that would have taken it, or the picture's edge? If not, nothing hides it: a crack between texels that have come apart, a surface that turns. (The search below is long, and a group of 32 goes through it for one.)
        vec2 g = fma(stay + before, VIEW_.xy, TEXEL.zw); float over = zn * HIDES;
        bool near = min(g.x, g.y) < ABOUT || g.x > VIEW_.x - ABOUT || g.y > VIEW_.y - ABOUT || seen(g) >= over
            || max(max(seen(g + vec2(ABOUT, 0.0)), seen(g - vec2(ABOUT, 0.0))), max(seen(g + vec2(0.0, ABOUT)), seen(g - vec2(0.0, ABOUT)))) >= over
            || max(max(seen(g + ABOUT * 0.5), seen(g - ABOUT * 0.5)), max(seen(g + vec2(ABOUT, -ABOUT) * 0.5), seen(g + vec2(-ABOUT, ABOUT) * 0.5))) >= over;
        if (near)
        {
        vec3 s = vec3(0.0);
        for (int i = 0; i < 32; i++)
        {
            float r = i < 8 ? 2.0 : i < 16 ? 5.0 : i < 24 ? 11.0 : 22.0; int k = i & 7;
            vec2 d = vec2(k == 0 || k == 1 || k == 7 ? 1.0 : k == 2 || k == 6 ? 0.0 : -1.0, k == 1 || k == 2 || k == 3 ? 1.0 : k == 0 || k == 4 ? 0.0 : -1.0), q = clamp(fma(d, vec2(r), t), vec2(0.5), LAST_.xy - 0.5);
            uint e = textureLod(CAME, q * TEXEL.xy, 0.0).x;
            vec2 now = (q + vec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - vec2(256.0, 128.0) - TEXEL.zw) * VIEW_.zw;
            s += vec3(now - (q - LAST_.zw) / LAST_.xy, 1.0) * (e != 0u && abs(depth(e) - z) <= SAME * z ? 1.0 / (r * r) : 0.0);
        }
        vec2 own = s.z > 0.0 ? u + s.xy / s.z - stay : before;
        float far_ = max(abs(own.x), abs(own.y)) * 2.0;
        vec2 x = fma(stay + own, VIEW_.xy, TEXEL.zw);
        // Something nearer lies there in the newest picture, or it has left the picture. (What has only turned away stood beside them in shreds: a shoe, the bottom of a bag.)
        bool hidden = min(x.x, x.y) < 0.0 || x.x > VIEW_.x || x.y > VIEW_.y || textureLod(DEPTH, x * TEXEL.xy, 0.0).x >= zn * HIDES;
        if (hidden && max(jump.x, jump.y) < 0.25 && far_ < FAR)      // (the camera itself does not go a quarter of the picture in a frame: that is a cut)
        {
            own *= far_ > 0.0012 ? 1.0 + STEP.x : 1.0;
            if (STEP.z != 0.0) { vec4 w = textureLod(WHOLE, x * PACE_.xy, 0.0); own = fma(w.xy * vec2(0.5, -0.5), vec2(STEP.z / max(w.w, 1e-3)), own); }
            vec2 cell = floor((stay + own) * VIEW_.xy), k = t - 0.5 - cell;
            if (min(cell.x, cell.y) >= 0.0 && cell.x < VIEW_.x && cell.y < VIEW_.y && abs(k.x) < 256.0 && abs(k.y) < 128.0)
            {
                imageAtomicMax(MID, ivec2(cell), ((packHalf2x16(vec2(zn * BACKED, 0.0)) | 1u) << 18) | uint(fma(k.x, 256.0, k.y + 65664.0)));
                ivec4 g = ivec4((cell.xyxy + vec4(-2.5, -2.5, 3.5, 3.5)) * (VIEW_.zwzw * SIZE.xyxy * (1.0 / 32.0)));       // late_mark.glsl's: the later passes draw these tiles, and they are wiped again
                imageStore(LANDS, g.xy, vec4(1.0)); imageStore(LANDS, g.zy, vec4(1.0)); imageStore(LANDS, g.xw, vec4(1.0)); imageStore(LANDS, g.zw, vec4(1.0));
            }
        }
        }
    }
}
