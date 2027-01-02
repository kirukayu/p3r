#version 450 core
// The made picture's side by the next frame (7.32; what is there times 1 - o.a, and o.rgb). A camera that turns brings in ground that the newest picture does not have, and it was made up (people_edge.glsl): a band of ten to thirty pixels without anything in it, in every second picture. The next frame has begun by then
// and has drawn what its surfaces are made of, their own colour and how far away they are, all but the light. So the place is looked for there, and the light is what lies on the newest picture right beside the seam.
layout (binding = 0) uniform sampler2D COLOUR;   // the next frame's base colour (the game's own target, as large as it draws); bilinear
layout (binding = 1) uniform sampler2D UI;       // what the interface adds; point
layout (binding = 2) uniform sampler2D THROUGH;  // ... and lets through
layout (binding = 3) uniform sampler2D CLEAN;    // the newest picture without the interface; bilinear
layout (binding = 4) uniform sampler2D KNOWN;    // the tiles in which UI began as CLEAN, not black: 40 x 30 of the picture; point
layout (binding = 5) uniform sampler2D FAR;      // the next frame's depth; point
layout (binding = 6) uniform sampler2D WHO;      // people_fsh.glsl's: who is where in this picture, and which place of the newest one that is; point
layout (binding = 8) uniform sampler3D TONE;     // the game's own table from light to the screen's colour, as its last pass reads it; bilinear
layout (binding = 9) uniform sampler2D EXPO;     // the texel with the exposure that pass takes the light times, where TONE_.w is 2; point
layout (binding = 7) uniform sampler2D LIT;      // the next frame's first target, before any lamp is drawn into it: what its surfaces shine by themselves, and the light from all round; bilinear
layout (binding = 2, std140) uniform Ours
{
    vec4 SIZE;      // xy: the output, zw: 1 over it
    vec4 VIEW_;     // xy: the view in texels, zw: 1 over it
    vec4 TEXEL;     // xy: 1 / the size of the input-sized targets; zw: the jitter, texels
    vec4 LAST_;     // the last picture's view in texels, its jitter
    vec4 NEAR_;     // x: the z of clip space; y: 0: there is no last picture to go by
    vec4 MAP_;      // xy: a pixel of the output to the tile maps' texture coordinates; z: how much of a change that did not move is taken back
    vec4 SIDE_;     // the made picture's: how far in from the left, the top, the right, the bottom it shows what the newest one has not, for whatever is eight metres away or more; output pixels (people_edge.glsl)
    vec4 NIGH_;     // ... for what is two metres away as well
    vec4 FOUR_;     // x: 1: "who" was worked out for four pixels at once (people_fsh.glsl, FOUR); y: output pixels: so much farther in their colour is taken where their outline runs in the picture it comes from; z: whoever fades counts as somebody up to this mark (people_fsh.glsl: fast)
    vec4 PULL0_;    // (sf519) the made picture's rim, where it gives way (people_out.glsl): begins there on the left, at the top, on the right, at the bottom; output pixels
    vec4 PULL1_;    // ... by so much for every pixel farther out, squared, where the side begins (its top, its left)
    vec4 PULL2_;    // ... and by so much more with every pixel along the side
    vec4 PULL3_;    // the same for a vertex, half the picture is 1: how far out it begins: left, top, right, bottom
    vec4 PULL4_;    // ... by how much in the middle of the side
    vec4 PULL5_;    // ... and by how much more along it
};
// Pass 1's depth: the nearest around a texel; its last bit: it moves by itself; the one before that: it is drawn once more.
uint drawn(vec4 z) { uvec2 k = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); k &= k >> 1; return (k.x | k.y) & 0x10001u; }
float least(vec4 v) { return min(min(v.x, v.y), min(v.z, v.w)); }
// (sf519) The place of the made picture's world that its pixel p shows: the rim gives way (people_out.glsl).
vec2 here(vec2 p) { vec4 d = max(vec4(PULL0_.xy - p, p - PULL0_.zw), vec4(0.0)), k = d * d * max(fma(PULL2_, p.yxyx, PULL1_), vec4(0.0)); return p + k.xy - k.zw; }
// (7.32) What the game lays over its whole picture and that hangs on the place on the screen, not on what is shown there: the darkening towards the rim in its last pass (the light times (1 + k r^2)^-2), the dark hour's own circle of darkness with its haze, a gradient of three colours on top (the last two are materials behind that pass,
// 3b743df6 and 9e8fa74e, 41e4d744, 6b6c1d19). A made picture is the last one moved on, and all that went with it: while the camera turned both sides of every made picture were lighter or darker than the own ones round it, thirty times a second: by 1.3 of 255 by day (films bs1, rk1), by 4 in the dark hour (film
// st1.F204_101). So it is taken off where a colour lay in the newest picture, and laid on where it is shown. How strong each of them is the runtime reads out of the constants the game draws them with (nvn_dk.c, rims_seen).
layout (binding = 4, std140) uniform Rims
{
    vec4 RIMS_;     // x: 1: the darkening towards the rim; 2: the dark hour; y: a test's; z: 1: there is a gradient; w: k of the darkening
    vec4 HOUR_;     // the dark hour: x: how much is taken of the light at the very edge; y: 1 over how far its haze reaches; z: how sharply that begins; w: how often the clouds' picture stands across the screen
    vec4 CLOUD_;    // ... what the clouds do to a colour; w: how far they have gone by
    vec4 LEFT_;     // the gradient: LEFT_ + ACROSS_ u (1 - v) + DOWN_ v
    vec4 ACROSS_;
    vec4 DOWN_;
    vec4 GLOW_;     // the dark hour: the haze's own light
};
layout (binding = 20) uniform sampler2D RIMS;    // people_rims.glsl's; bilinear. By day x: 2.2 times the logarithm of what the light is taken times towards the rim. In the dark hour x: the clouds, y: how much of the haze, a: the darkness, times the colour
vec4 rims_at(vec2 u) { return textureLod(RIMS, fma(u, vec2(62.0 / 64.0, 34.0 / 36.0), vec2(1.0 / 64.0, 1.0 / 36.0)), 0.0); }
vec3 rims_over(vec2 u) { return fma(ACROSS_.rgb, vec3(fma(u.x, -u.y, u.x)), fma(DOWN_.rgb, vec3(u.y), LEFT_.rgb)); }
vec3 hour_on(vec3 c, vec4 m) { return fma(CLOUD_.rgb * m.x, min(c, 1.0 - c), fma(GLOW_.rgb, vec3(m.y), c)) * m.a; }      // (an overlay, as painters' programs have it: a dark colour times so much, a light one's distance to white)
// From one place to another. Where the clouds are thick a colour times so much is less than nothing, the picture has black there, and what was under it nobody knows: it stays black. (Taken back and laid on anew it was divided by next to nothing along the clouds' edge: a string of red and blue dots, film rt3.F206_101.)
vec3 hour(vec3 c, vec4 m, vec4 n)
{
    vec3 s = CLOUD_.rgb * m.x, t = CLOUD_.rgb * n.x, f = 1.0 + s; c = fma(GLOW_.rgb, vec3(-m.y), c / m.a);
    vec3 i = c * (max(1.0 + t, vec3(0.15)) / max(f, vec3(0.15))), j = fma((c - s) / max(1.0 - s, vec3(0.15)), 1.0 - t, t);
    return fma(GLOW_.rgb, vec3(n.y), mix(i, j, step(max(f * 0.5, vec3(0.02)), c))) * n.a;
}
// c: a colour of the newest picture; at: where it lies there, to: where it is shown; output pixels.
// (A hundredth more light is 0.022 c c (1 - c) more on the screen: measured on films of the lounge, next/vig2.py. The game's own curve and its grading are a table.)
vec3 rim(vec3 c, vec2 at, vec2 to)
{
    vec2 a = at * SIZE.zw, b = to * SIZE.zw;
    if (RIMS_.z > 0.5) c -= rims_over(a);
    if (RIMS_.x > 0.5)
    {
        vec4 m = rims_at(a), n = rims_at(b);
        if (RIMS_.x > 1.5) c = hour(c, m, n);
        else c *= fma(fma(-c, c, c), vec3(n.x - m.x), vec3(1.0));
    }
    if (RIMS_.z > 0.5) c += rims_over(b);
    return c;
}


layout (binding = 3, std140) uniform Next
{
    vec4 TO[4];     // the next frame's clip space to the made picture's: four rows, a point times them
    vec4 BACK[4];   // ... to the newest picture's
    vec4 ON[4];     // the newest picture's to the next frame's
    vec4 VIEW1;     // xy: the next frame's view in texels, zw: its jitter in texels
    vec4 TEX1;      // xy: 1 / the size of its targets; z: what is left of the way to it in ways made so far; w: how much of a frame's way the game smears its pictures by (its motion blur); 0: none
    vec4 TONE_;     // xyz: what the scene's light is taken times for the table; w: 1: there is one; 2: and the exposure is in EXPO
};
layout (location = 0) out vec4 o;
#define SEAM 3.0    // output pixels: so softly one goes over into the other
#define STEP_ 12.5  // ... from one place by the seam to the next
#ifndef EVEN_
#define EVEN_ 0.004 // so little that the surfaces there differ (squared) says nothing of how the picture goes with them
#endif
vec4 by(vec4 a, vec4 b, vec4 c, vec4 d, vec3 p) { return fma(a, vec4(p.x), fma(b, vec4(p.y), fma(c, vec4(p.z), d))); }
vec2 clip(vec2 u) { return fma(u, vec2(2.0, -2.0), vec2(-1.0, 1.0)); }
vec2 place(vec4 h) { return fma(h.xy / h.w, vec2(0.5, -0.5), vec2(0.5)); }
vec2 texel(vec2 u) { return fma(u, VIEW1.xy, VIEW1.zw) * TEX1.xy; }
// The farthest of the four round a place: whoever fades before the camera is there in every second pixel, or in every fourth, and every pixel went its own way. Of somebody who is drawn once more the nearest: he himself, not what lies beside his outline.
bool him;
float pick(vec4 g) { return him ? max(max(g.x, g.y), max(g.z, g.w)) : least(g); }
vec4 four(vec2 u) { return textureGather(FAR, texel(u)); }
vec4 made_of(vec2 u) { vec4 m = textureLod(COLOUR, texel(u), 0.0); return vec4(sqrt(m.rgb), m.a); }      // (the target gives the colour in light's own measure; the picture is on the screen's)
// Four pixels that stand together do the light together: three places each, and the sums are of all twelve. What the one beside has, and the one above or below.
vec2 Q;
#define BESIDE(v_) fma(dFdx(v_), Q.x, v_)
#define BELOW(v_) fma(dFdy(v_), Q.y, v_)
float all_(float v) { v += fma(dFdx(v), Q.x, v); return v + fma(dFdy(v), Q.y, v); }
vec3 all_(vec3 v) { v += fma(dFdx(v), vec3(Q.x), v); return v + fma(dFdy(v), vec3(Q.y), v); }
float most(float v) { v = max(v, fma(dFdx(v), Q.x, v)); return max(v, fma(dFdy(v), Q.y, v)); }
vec3 most(vec3 v) { v = max(v, fma(dFdx(v), vec3(Q.x), v)); return max(v, fma(dFdy(v), vec3(Q.y), v)); }
// How the game shows so much light where this pixel lies: darker towards the rim, through its table, and under what it lays over its whole picture (rims.glsl). Without the table a curve measured in a lit room by evening, 0.05 off at the most there.
vec4 here_; vec3 by_;      // rims_at(this place); what the light is taken times for the table
vec3 shown_as(vec3 e)
{
    if (RIMS_.x < 1.5) e *= exp2(here_.x * (1.442695 / 2.2));
    vec3 c = TONE_.w > 0.5 ? textureLod(TONE, fma(clamp(fma(log2(fma(e, by_, vec3(0.00266771927))), vec3(0.0714285746), vec3(0.610726968)), vec3(0.0), vec3(1.0)), vec3(0.96875), vec3(0.015625)), 0.0).rgb * 1.05 : e / (e + 0.155) * 1.019;
    if (RIMS_.x > 1.5) c = hour_on(clamp(c, 0.0, 1.0), here_); if (RIMS_.z > 0.5) c += rims_over(gl_FragCoord.xy * SIZE.zw);
    return clamp(c, 0.0, 1.0);
}
float glow(vec3 f, vec3 b) { return (f.r + f.g + f.b) / (b.r + b.g + b.b + 0.05); }      // what a place shines by itself and by the light from all round, for what it is made of
void main()
{
    vec2 odd = fract(gl_FragCoord.xy * 0.5); Q = fma(odd, vec2(-4.0), vec2(2.0)); Q.y *= dFdy(gl_FragCoord.y);
    vec2 um = gl_FragCoord.xy * SIZE.zw, q = um, p0; float z, z0, sure = 1.0, live = 1.0; vec4 h_ = textureLod(WHO, um, 0.0), g4; him = h_.w > 0.5 && h_.z >= 0.2;
    if (him)
    {
        // Somebody who is drawn once more: he has a place of his own in the newest picture, and where that is beyond its side he was drawn from what lies there mirrored. In the next frame he is as much farther as he has come.
        p0 = fma(fract(gl_FragCoord.xy * 0.5) * 2.0 - 1.0, SIZE.zw * FOUR_.x, fma(h_.xy, vec2(1.5), vec2(-0.25)));
        if (max(abs(p0.x - 0.5), abs(p0.y - 0.5)) <= 0.5) live = 0.0;
        q = fma(um - p0, vec2(TEX1.z), um);
    }
    else
    {
        // The place in the next frame whose surface lies here: three steps, each by how far the last one was out.
        // (Behind the first one: most of what is drawn here has its place well inside the newest picture, for a strip is as wide as what is near would need; that is all there is to know of it.)
        z = least(four(q)); q += um - place(by(TO[0], TO[1], TO[2], TO[3], vec3(clip(q), z)));
        vec2 f_ = abs(place(by(BACK[0], BACK[1], BACK[2], BACK[3], vec3(clip(q), z))) - 0.5) - 0.5;
        if (h_.w > 0.5 || max(f_.x * SIZE.x, f_.y * SIZE.y) < -10.0) live = 0.0;
    }
    if (most(live) < 0.5) { o = vec4(0.0); return; }
    if (!him) for (int i = 0; i < 2; i++) { z = least(four(q)); q += um - place(by(TO[0], TO[1], TO[2], TO[3], vec3(clip(q), z))); }
    if (max(abs(q.x - 0.5), abs(q.y - 0.5)) > 0.5) live = 0.0;
    g4 = four(q); z = pick(g4);
    if (him) { p0 *= SIZE.xy; z0 = z; }
    else
    {
        vec2 off = (um - place(by(TO[0], TO[1], TO[2], TO[3], vec3(clip(q), z)))) * SIZE.xy;
        sure = dot(off, off) > 4.0 ? 0.0 : 1.0;      // (an edge in depth: the one side says the other, and back)
        vec4 was = by(BACK[0], BACK[1], BACK[2], BACK[3], vec3(clip(q), z)); p0 = place(was) * SIZE.xy; z0 = was.z / was.w;
    }
    vec2 d = abs(p0 - SIZE.xy * 0.5) - SIZE.xy * 0.5; float a = clamp(max(d.x, d.y) * (1.0 / SEAM), 0.0, 1.0) * live;
    if (most(a) <= 0.0) { o = vec4(0.0); return; }            // the newest picture has it
    // The light. Places along the seam, the same ones for all of the strip beside them, so that it has no grain of its own: how the picture goes there with what its surfaces are made of, as a straight line. Where they are lit and nothing else the line goes through naught; behind a coloured pane it is flat, and what is
    // there is the pane. Where all of them are made of the same there is no line to be seen: then it goes through naught. The nearer, the more alike in depth and in colour, the more a place counts.
    // (Weighed on recordings of the game with edges drawn through the picture, next/side/model5.py, 384 of them in four places: off by 7.5 of 255 where the smooth ground was off by 18.1. How alike the colours are counts for most, how deep a place lies for little.)
    // (Whoever fades before the camera is there in every second pixel of the next frame's targets, or in every fourth: the upscaler makes a veil of it, over many frames. So where the four depths round the place are not one surface the colour is the mean of what lies round it.)
    vec4 mine; float most_ = max(max(g4.x, g4.y), max(g4.z, g4.w));
    if (TEX1.w > 0.0)
    {
        // The pictures round this one are smeared along their way (the game's motion blur). Sharp, this strip stood out between them, thirty times a second (film bs1.half).
        vec2 go_ = fma(p0, -SIZE.zw, q) * TEX1.w; vec4 a4 = made_of(fma(go_, vec2(0.375), q)), b4 = made_of(fma(go_, vec2(-0.375), q)), c4 = made_of(fma(go_, vec2(0.125), q)), d4 = made_of(fma(go_, vec2(-0.125), q));
        mine = (a4 + b4 + c4 + d4) * 0.25;
    }
    else if (least(g4) < most_ * 0.93)
    {
        vec2 t4 = texel(q); vec4 a4 = textureLod(COLOUR, fma(TEX1.xy, vec2(1.0, 0.5), t4), 0.0), b4 = textureLod(COLOUR, fma(TEX1.xy, vec2(-1.0, -0.5), t4), 0.0), c4 = textureLod(COLOUR, fma(TEX1.xy, vec2(0.5, -1.0), t4), 0.0), d4 = textureLod(COLOUR, fma(TEX1.xy, vec2(-0.5, 1.0), t4), 0.0);
        mine = (a4 + b4 + c4 + d4) * 0.25; mine.rgb = sqrt(mine.rgb);
    }
    else mine = made_of(q);
    // (7.32) What the lamps do and what a place has by itself are two things. What it shines, and what it gives back of the light from all round, the next frame has said already, for this place and for those beside the seam: the picture's colour less that is the lamps' share, and that alone is foretold from beside the
    // seam. Behind a coloured pane it is less than nothing, and that goes along as well. (Until then the strip was never darker than what it shines by itself, and the rest of it was foretold from all there is beside the seam: behind the lounge's coloured glass it was a band of bright yellow wall, 19 of 255 too light,
    // film bs1.half; a window by night came in teal where the game has it blue, film st1.F101_102.)
    vec3 lit_ = textureLod(LIT, texel(q), 0.0).rgb; float glow_ = glow(lit_, mine.rgb * mine.rgb); here_ = RIMS_.x > 0.5 ? rims_at(gl_FragCoord.xy * SIZE.zw) : vec4(0.0); by_ = TONE_.xyz * (TONE_.w > 1.5 ? textureLod(EXPO, vec2(0.5), 0.0).x : 1.0); vec3 self_ = shown_as(lit_);
    vec3 sx = vec3(0.0), sy = vec3(0.0), xx = vec3(0.0), xy = vec3(0.0), top = vec3(0.0), shone = vec3(0.0), both = vec3(0.0); float w_ = 0.0, near_ = -1.0;
    bool up = d.y > d.x; float along = all_(clamp(up ? p0.x : p0.y, 4.0, (up ? SIZE.x : SIZE.y) - 4.0)) * 0.25, mine_at = fma(odd.y, 4.0, fma(odd.x, 2.0, -1.5));      // (0 to 3: which of the four this one is)
    float g = (floor(along * (1.0 / STEP_)) - 1.5 + mine_at) * STEP_, r = (g - along) * (1.0 / (2.0 * STEP_)), edge = up ? (p0.y < 0.0 ? 0.0 : SIZE.y) : (p0.x < 0.0 ? 0.0 : SIZE.x), in_ = (up ? p0.y : p0.x) < 0.0 ? 1.0 : -1.0; r = max(1.0 - r * r, 0.0);
    // Three rows of four: right inside, fifteen and thirty-three pixels in. All the reads at once: it is the waiting for them one after the other that takes the time.
    vec2 t_[3], n_[3]; float zn_[3], there_[3]; vec3 c_[3], f_[3]; vec4 m_[3]; const float IN_[3] = float[3](2.5, 14.5, 33.0);
    for (int j = 0; j < 3; j++)
    {
        float e = fma(in_, IN_[j], edge); t_[j] = clamp(up ? vec2(g, e) : vec2(e, g), vec2(2.5), SIZE.xy - 2.5) * SIZE.zw; zn_[j] = z;
        if (him) n_[j] = fma(p0, -SIZE.zw, q + t_[j]); else { vec4 h = by(ON[0], ON[1], ON[2], ON[3], vec3(clip(t_[j]), z0)); n_[j] = place(h); zn_[j] = h.z / h.w; }
        n_[j] = texel(n_[j]);
    }
    for (int j = 0; j < 3; j++) { there_[j] = pick(textureGather(FAR, n_[j])); c_[j] = textureLod(CLEAN, t_[j], 0.0).rgb; m_[j] = textureLod(COLOUR, n_[j], 0.0); f_[j] = textureLod(LIT, n_[j], 0.0).rgb; }
    for (int j = 0; j < 3; j++)
    {
        vec3 c = rim(c_[j], t_[j] * SIZE.xy, gl_FragCoord.xy), m = sqrt(m_[j].rgb), l = abs(m - mine.rgb); top = max(top, c); vec3 own_ = shown_as(f_[j]), all3 = vec3(dot(own_, own_), dot(own_, c), dot(c, c)); c -= own_;
        // A lamp's shade beside the seam is as bright as it is by itself: it says nothing of the light on the wall, and the wall's strip beside it was yellow (film rk1). What shines more than twice as much as this place, for what it is made of, hardly counts.
        float g_ = clamp(2.0 * (glow_ + 0.05) / (glow(f_[j], m_[j].rgb) + 0.05), 0.0, 1.0), w = (exp2(abs(there_[j] - zn_[j]) / max(zn_[j], 1e-6) * -40.0) + 1.0) * exp2((l.r + l.g + l.b) * -20.0) * r * (1.0 - 0.2 * float(j)) * g_ * g_; w = max(w, 0.0);      // (not a number from one of the four would be in the sums of all)
        shone += own_ * w; both += all3 * w; sx += m * w; sy += c * w; xx += m * m * w; xy += m * c * w; w_ += w; near_ = max(near_, -there_[j]);
    }
    shone = all_(shone); both = all_(both); sx = all_(sx); sy = all_(sy); xx = all_(xx); xy = all_(xy); w_ = all_(w_); top = most(top); near_ = -most(near_);
    if (a <= 0.0) { o = vec4(0.0); return; }
    w_ = 1.0 / max(w_, 1e-6); shone *= w_; both *= w_; sx *= w_; sy *= w_; xx = max(xx * w_ - sx * sx, vec3(0.0)); xy = xy * w_ - sx * sy;
    vec3 by1 = sy / max(sx, vec3(0.06)); float much = dot(by1, by1) * EVEN_, b_ = clamp((dot(xy, by1) + much) / max(dot(xx * by1, by1) + much, 1e-7), 0.0, 1.25);      // (one share of it for the three: each by itself had grey stripes)
    // Behind a pane it is another matter: the picture there is the pane's own colour and a share of what shines behind it, the same share for all. The places beside the seam say which of the two it is: whichever of them has less left over there. (Taken for lamps alone, what stands behind the lounge's coloured
    // glass came in as a strip of green and blue pixels: what the glass takes away was taken from each channel to nothing.)
    vec3 seen_ = sy + shone; float ss_ = max(both.x - dot(shone, shone), 0.0), sc_ = both.y - dot(shone, seen_), share = clamp((sc_ + 0.005) / (ss_ + 0.01), 0.0, 1.0);
    float left2 = max(both.z - dot(seen_, seen_) + share * (share * ss_ - 2.0 * sc_), 0.0), left1 = max(both.z - 2.0 * both.y + both.x - dot(sy, sy) + b_ * (b_ * dot(xx * by1, by1) - 2.0 * dot(xy, by1)), 0.0);
    float pane = clamp(fma(left1 / (left1 + 2.0 * left2 + 1e-5), 2.0, -0.5), 0.0, 1.0);
    // What is five times as far away as anything beside the seam has a light of its own: there, and where the place was not found, it is the mean of what lies beside the seam.
    b_ *= him ? 1.0 : sure * clamp(fma(z0 / max(near_, 1e-6), 9.0, -1.25), 0.0, 1.0);
    vec3 c = clamp(fma(by1 * b_, mine.rgb - sx, sy) + self_, vec3(0.0), max(top * 1.4 + 0.02, self_));      // (nothing much brighter than the brightest there, but for what shines by itself)
    c = mix(c, max(fma(self_ - shone, vec3(share), seen_), vec3(0.0)), pane);
    vec2 s_ = gl_FragCoord.xy * SIZE.zw; vec3 had = textureLod(CLEAN, s_, 0.0).rgb * (textureLod(KNOWN, s_, 0.0).x * FOUR_.w);
    o = vec4(fma(c - had, textureLod(THROUGH, s_, 0.0).rgb, textureLod(UI, s_, 0.0).rgb) * a, a);
}
