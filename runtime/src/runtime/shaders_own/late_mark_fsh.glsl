#version 450 core
// People between two poses (sf352, sf353), pass "mark" (input resolution, no colour target), in the tiles somebody is in: every texel of somebody marks the cell where their surface is `own` of their last way on (less than 0: back); the nearest wins. The
// world stays where it is and leaves no marks: fga_cells.glsl STILL puts it in where nobody nearer lands. And the tiles of 32 x 32 output pixels that somebody who has moved lands in and comes from, three cells beside as well: those are all the later
// passes have to draw. (Not every tile somebody is in: the game writes a velocity for a battle's whole back wall, which stands.)
//   a mark: fga_mark.glsl's
layout (binding = 0) uniform sampler2D MOTION;   // pass 1's
layout (binding = 1) uniform sampler2D DEPTH;    // the nearest depth around a texel; its last bit: it moves by itself
layout (binding = 2) uniform sampler2D VELOCITY; // the game's own: 0 where nobody is
layout (binding = 3) uniform sampler2D WHOLE;    // the mean way of whoever is there (late_body.glsl); bilinear
layout (binding = 4) uniform sampler2D WAS_DEPTH; // the last picture's DEPTH
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
layout (binding = 1, r8) writeonly uniform image2D LANDS;
layout (binding = 2, r32ui) uniform coherent uimage2D CAME;     // (sf357) for each texel of the last picture the one that has come from it: a mark, its depth the last picture's
#define LATE 1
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

#define NEAR 0.02       // depths this close: one surface
#define MOST 6.5        // cells: farther apart they were not next to each other
void mark(vec2 cell)
{
    ivec4 t = ivec4((cell.xyxy + vec4(-2.5, -2.5, 3.5, 3.5)) * (VIEW_.zwzw * SIZE.xyxy * (1.0 / 32.0)));
    imageStore(LANDS, t.xy, vec4(1.0)); imageStore(LANDS, t.zy, vec4(1.0)); imageStore(LANDS, t.xw, vec4(1.0)); imageStore(LANDS, t.zw, vec4(1.0));
}
// The cell texel fc lands in, and its depth, that is -1 where nobody is; w: more than 0 where they have moved.
vec4 lands(vec2 fc)
{
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)), m = textureLod(MOTION, fc * TEXEL.xy, 0.0).xy;
    float z = textureLod(DEPTH, fc * TEXEL.xy, 0.0).x;
    vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
    vec2 own = vec2(unlog(m.x), unlog(m.y)) - (n - p.xy / p.z);
    float far_ = max(abs(own.x), abs(own.y)); own *= far_ > 0.0012 && far_ < FAR ? STEP.x : 0.0;
    if (STEP.z != 0.0) { vec4 b = textureLod(WHOLE, fc * PACE_.xy, 0.0); own = fma(b.xy, vec2(STEP.z / max(b.w, 1e-3)), own); }
    vec2 px = abs(own) * SIZE.xy * 0.5;
    // DEPTH and MOTION are those of the nearest surface around: a texel's breadth beside somebody goes with them as well. That is the upscaler's need. Here it carried the ground beside their feet along, a thin line of another colour round everybody who
    // moves: only what is theirs leaves a mark then. Beside somebody who stands it stays, or their smooth edge would go.
    bool theirs = (packHalf2x16(vec2(z, 0.0)) & 1u) != 0u && (textureLod(VELOCITY, fc * MAP_.zw, 0.0).x > 0.0 || max(px.x, px.y) < 1.0);
    return vec4(floor(fma(own * vec2(0.5, -0.5), VIEW_.xy, fc - TEXEL.zw)), theirs ? z : -1.0, px.x + px.y);
}
void put(vec2 cell, vec2 fc, uint d)
{
    vec2 k = fc - 0.5 - cell;
    if (abs(k.x) < 256.0 && abs(k.y) < 128.0) imageAtomicMax(MID, ivec2(cell), (d << 18) | 0x20000u | uint(fma(k.x, 256.0, k.y + 65664.0)));
}
// (sf357) Where this texel of theirs was in the last picture, for late_was.glsl: what nobody has come from is hidden now.
void came(vec2 fc, float z)
{
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)), m = textureLod(MOTION, fc * TEXEL.xy, 0.0).xy;
    m = vec2(unlog(m.x), unlog(m.y));
    vec2 p = fma(BACK[0].zw, vec2(n.x), fma(BACK[1].zw, vec2(n.y), fma(BACK[2].zw, vec2(z), BACK[3].zw)));
    vec2 c = floor(fma(fma(fc - TEXEL.zw, VIEW_.zw, m * vec2(-0.5, 0.5)), LAST_.xy, LAST_.zw)), k = fc - 0.5 - c;
    // (Only where somebody was: nobody else asks, and the tiles somebody was in are all that is wiped again.)
    if (min(c.x, c.y) >= 0.0 && c.x < LAST_.x && c.y < LAST_.y && abs(k.x) < 256.0 && abs(k.y) < 128.0 && (packHalf2x16(vec2(textureLod(WAS_DEPTH, (c + 0.5) * TEXEL.xy, 0.0).x, 0.0)) & 1u) != 0u) imageAtomicMax(CAME, ivec2(c), (packHalf2x16(vec2(p.x / p.y, 0.0)) << 18) | 0x20000u | uint(fma(k.x, 256.0, k.y + 65664.0)));
}
void main()
{
    vec2 fc = gl_FragCoord.xy;
    vec4 a = lands(fc);
    if (a.z >= 0.0)
    {
        uint d = packHalf2x16(vec2(a.z, 0.0));
        put(a.xy, fc, d);
        came(fc, a.z);
        if (a.w > 0.3)
        {
            // Every texel of theirs named eight tiles, nearly always the one it is in. One in four does (of any 2 x 2 one), and whoever is within three cells of a tile's edge.
            vec2 c = fc - 0.5, s = VIEW_.zw * SIZE.xy * (1.0 / 32.0);
            vec4 p = floor(vec4(min(a.xy, c) - 2.5, max(a.xy, c) + 3.5) * s.xyxy);
            if (PACE_.z < 0.5 || p.x != p.z || p.y != p.w || fract((c.x + c.y + c.y + floor(c.y * 0.5)) * 0.25) < 0.125) { mark(a.xy); mark(c); }
        }
        // A foot that turns: what lay next to each other lands apart, and the ground showed through a shoe. The cells between this texel and the one beside it, the one below it, are theirs as well, when both are one surface.
        for (int i = 0; i < 2; i++)
        {
            vec2 q = fc + (i == 0 ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
            vec4 b = lands(q);
            vec2 w = b.xy - a.xy;
            float n = max(abs(w.x), abs(w.y));
            if (n > 1.5 && n < MOST && b.z >= 0.0 && abs(b.z - a.z) < NEAR * a.z)
                for (float s = 1.0; s < n; s += 1.0) put(floor(fma(w, vec2(s / n), a.xy + 0.5)), s + s < n ? fc : q, d);
        }
    }
}
