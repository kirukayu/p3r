#version 450 core
// People and walls that fade close to the camera, as an even see-through instead of a pattern of left-out pixels, before the upscaler. the twins of the game's shaders (make_fade.py) have
// drawn the whole of every fading surface: its depth and how far it has faded, also where the pattern leaves it out. So nothing is guessed here: a pixel shows the
// surface where the scene's depth is the surface's, and what is behind it where it is farther.
//
// The game keeps a pixel iff n * 0.1 + fade >= 0.8333, n = (4 (y + J) + x + J) mod 9, x and y counted in the view, J = VIEW[152].x: x = 10 (0.8333 - fade)
// is code / 31, the steps from ceil(x) on are kept.
//
// Colour: what is behind + share (surface - behind), one of the two is the pixel's own, the other comes from the neighbours that show it.
// Depth and motion: those of the one that is seen more, for every pixel, so that nothing after this pass tears the two apart. Translucent things that have no
// depth of their own in the scene (a sign's glow) are marked too, and get theirs the same way.
//
// (sf512) The same answers as fade_even.was512.glsl, asked for in another order. That one held 71 registers and waited for the texture unit seventeen times on a pixel's way: with somebody right before the camera, when the frame is dearest anyway, it was the dearest pass of all. Who of the ten
// round a pixel shows the surface and who what is behind it is three bits each, known from the depths alone; so is every weight, and then the colours are read four at a time and added up at once. (same_even.py: the two against each other on every recording.)
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };       // 129.xy the view's first texel, 130.xy its size, 132.zw a texel of the scene's textures, 152.x J
layout (binding = 2, std140) uniform Fast { vec4 INPUT; };           // zw: a texel of the marks' target (the upscaler's numbers, nvn_taau.c)
layout (binding = 0) uniform sampler2D COLOR;                        // the game's, after the tone mapper; all point sampled
layout (binding = 1) uniform sampler2D DEPTH;                        // reversed
layout (binding = 2) uniform sampler2D VELOCITY;
layout (binding = 3) uniform sampler2D MARK;                         // the twins' (make_fade.py); 0 where there is nothing
layout (location = 0) out vec4 o_color;
layout (location = 1) out vec4 o_depth;
layout (location = 2) out vec4 o_velocity;
// (sf437) What lies behind somebody who fades is seen between the pixels he leaves: for what is remembered of the ground behind people (../framegen/people/people_plate.glsl), which knew nothing of ground that came into the picture behind him. Times whether it is ground: nothing where it is
// something with a motion of its own, or nothing shows (both are wiped before this pass: 0 where nothing is marked).
layout (location = 3) out vec4 o_seen;
layout (location = 4) out float o_seen_z;                            // its depth; 0: none

#define TOL 0.002
#ifndef LITTLE
#define LITTLE 0.05         // of what makes up less of a pixel nobody is looked for
#endif
#define WALL 0.00025        // a mark below this: a wall's, by the engine's own pattern (make_walls.py), its depth times 1 / 4096
#define LIGHT 252u

// Whose motion it is goes with it, in the last bit of x (of 65535 steps): somebody who is drawn once more (../framegen/people: his draws write the two numbers behind the motion as well). One of whom less than half is there leaves
// the pixel to who is behind him, and that may be somebody else. That he is there all the same goes into the last bit of y (12-25: without it pass 1 saw nobody, the world behind him was not kept, and his pale picture was remembered as the floor: it came
// out from behind whoever stood there next).      (Of the two numbers behind the motion the first is never 0 where somebody is drawn once more: 209,757 texels of 209,757)
vec4 whose(vec3 v, bool faint) { return vec4(vec2((uvec2(fma(v.xy, vec2(65535.0), vec2(0.5))) & ~1u) | uvec2(v.z > 0.0 ? 1u : 0u, faint ? 1u : 0u)) * (1.0 / 65535.0), 0.0, 0.0); }

// The ten round a pixel, the nearest first: (0, -1) (-1, 0) (1, 0) (0, 1), these count 1; (-1, -1) (1, -1) (-1, 1) (1, 1), a half; (-2, 0) (2, 0), a fifth.
// Three bits for each of them in `ten`: from 0 on who shows the surface, from 10 on who shows what is behind it, from 20 on who has a mark himself (what is behind nobody's mark counts a sixteenth).
#define SHOWN (ten & 0x3FFu)
#define BEHIND ((ten >> 10u) & 0x3FFu)
#define KNOWN (ten >> 20u)
float many(uint x) { return float(bitCount(x & 15u)) + 0.5 * float(bitCount(x & 0xF0u)) + 0.2 * float(bitCount(x & 0x300u)); }
// A place by its way from the pixel, x + 16 | (y + 16) << 8; of the first of the ten that has a bit.
#define HERE 0x1010u
uint first(uint x) { int i = findLSB(x); return (((0x206594CAu >> uint(3 * i)) & 7u) + 14u) | ((((0x5A094u >> uint(2 * i)) & 3u) + 15u) << 8u); }
uint most(uint x, uint own) { return first((x & own) != 0u ? x & own : x); }
#define AT(a) (ivec2(fc) + ivec2(int((a) & 0xFFu), int((a) >> 8u)) - 16)
// What a pixel is: its mark's last eight bits; a wall's; it shows the surface itself; it stays as the game has it.
#define A_WALL 0x100u
#define MINE 0x200u
#define STAYS 0x400u
#define IS(b) ((what & (b)) != 0u)

void main()
{
    vec2 fc = gl_FragCoord.xy;
    // Three by three and two texels to the left and to the right hold every step of the pattern: four gathers of each texture have them all.
    // The four texels (X, Y) .. (X + 1, Y + 1): w = (X, Y), z = (X + 1, Y), x = (X, Y + 1), y = (X + 1, Y + 1).
    // The marks are a target of the port's own: as large as the largest the scene's textures have been (1280x720), while the engine's go down to the view's size
    // after a loading or the pause menu (704x396). With one size for both, the neighbours' marks came from elsewhere and whoever faded was left in dashes (sf345).
#define AROUND(T, S, X, Y) textureGather(T, (fc + vec2(X, Y) + 0.5) * S)
    vec4 fa = AROUND(MARK, INPUT.zw, -1, -1), za = AROUND(DEPTH, VIEW[132].zw, -1, -1), fb = AROUND(MARK, INPUT.zw, 1, -1), zb = AROUND(DEPTH, VIEW[132].zw, 1, -1);
    float f = fa.y, z = za.y;
    if (f == 0.0) discard;                                           // only what is marked is put back (fade_put.glsl)
    uint what = (floatBitsToUint(f) & 0xFFu) | STAYS, ten = 0u, far_ = 0u, at = HERE;       // far_: who shows the farther of two that are behind a wall; at: whoever was looked for far off
    vec3 sum = vec3(0.0); float found = 0.0;                         // whoever was looked for far off, and his weights
    if ((what & 0xFFu) >= 249u)
    {
        // A translucent thing: 255 a glass that covers, 249 .. 254 a light of 2^-5 .. 1 over what is behind, well before it (over a surface at its own place it
        // goes with that). All of it goes as one thing, or its edges would tear.
        f *= f < 0.00003 ? 8192.0 : 16.0;                            // (the first: the glow of a sign, make_fade.py)
        ivec2 k = ivec2(fc); vec3 v = texelFetch(VELOCITY, k, 0).xyz, c = texelFetch(COLOR, k, 0).rgb; vec4 v_ = whose(v, false);
        if ((what & 0xFFu) >= LIGHT && f > z * 1.1)
        {
            // It has no motion of its own; the solid thing at its depth that it belongs to has: the nearest such texel's.
            z = f; v_ = vec4(0.0);
            for (int i = 0, d = 2; i < 8; i++, d += d >> 1)
            {
                // (sf512: the eight of a ring at once; the last of them that fits, as before)
#define Z_(X, Y) texelFetch(DEPTH, k + ivec2(X, Y) * d, 0).x
#define V_(X, Y) texelFetch(VELOCITY, k + ivec2(X, Y) * d, 0).x
                vec4 a = vec4(Z_(0, 1), Z_(0, -1), Z_(1, 0), Z_(-1, 0)), b = vec4(Z_(1, 1), Z_(-1, 1), Z_(1, -1), Z_(-1, -1)), p = vec4(V_(0, 1), V_(0, -1), V_(1, 0), V_(-1, 0)), q = vec4(V_(1, 1), V_(-1, 1), V_(1, -1), V_(-1, -1));
                a = step(abs(a - f), vec4(0.12 * f)) * p; b = step(abs(b - f), vec4(0.12 * f)) * q;
                ivec2 e = b.w > 0.0 ? ivec2(-1, -1) : b.z > 0.0 ? ivec2(1, -1) : b.y > 0.0 ? ivec2(-1, 1) : b.x > 0.0 ? ivec2(1, 1) : a.w > 0.0 ? ivec2(-1, 0) : a.z > 0.0 ? ivec2(1, 0) : a.y > 0.0 ? ivec2(0, -1) : a.x > 0.0 ? ivec2(0, 1) : ivec2(0);
                if (e.x != 0 || e.y != 0) { v_ = whose(vec3(texelFetch(VELOCITY, k + e * d, 0).xy, 0.0), false); i = 8; }     // (it goes with him and is not drawn with him: a sign over somebody's head)
            }
        }
        o_color = vec4(c, 1.0); o_depth = vec4(z); o_velocity = v_; o_seen = vec4(0.0); o_seen_z = 0.0;
        return;
    }
    {
        if (f < WALL) { f *= 4096.0; what |= A_WALL; }
        float under = f * (1.0 - TOL);
        if (z >= under) what |= MINE;
        if (z <= f * (1.0 + TOL))                                    // else something stands before it
        {
#define TAP(I, M, Z)                                                                                                     \
            {                                                                                                            \
                float m = M, zq = Z; m *= m < WALL ? 4096.0 : 1.0;                                                       \
                bool has = M > 0.0 && (floatBitsToUint(M) & 0xFFu) < 249u;                                               \
                float n_ = has ? m * (1.0 - TOL) : under;                                                                \
                ten |= (has ? 1u << (20 + I) : 0u) | (zq < n_ ? 1u << (10 + I) : has && zq <= m * (1.0 + TOL) ? 1u << I : 0u); \
            }
            TAP(0, fa.z, za.z) TAP(1, fa.x, za.x) TAP(2, fb.x, zb.x) TAP(4, fa.w, za.w) TAP(5, fb.w, zb.w) TAP(9, fb.y, zb.y)
            fc = gl_FragCoord.xy + min(float(ten), 0.0);             // 0 more (tied to them, so that not all sixteen gathers' numbers are held at once)
            vec4 fd = AROUND(MARK, INPUT.zw, -2, 0), zd = AROUND(DEPTH, VIEW[132].zw, -2, 0), fe = AROUND(MARK, INPUT.zw, 0, 1), ze = AROUND(DEPTH, VIEW[132].zw, 0, 1);
            TAP(3, fe.w, ze.w) TAP(6, fd.y, zd.y) TAP(7, fe.z, ze.z) TAP(8, fd.w, zd.w)
            // A wall's back dissolves as well (a lamp's shade: its other side, the bulb, the pole), by the same pattern and a little later, for it is a little farther away: the nearest mark is its front's, and what shows through the front was the back in one texel and the floor
            // in the next. So where there are two surfaces behind, all round is asked what is there, not this texel alone: how much of the neighbours lies as far away as the first of them, how much does not.
            if (IS(A_WALL) && BEHIND != 0u)
            {
                float ref = z;
                if (IS(MINE)) { uint a = BEHIND; a &= 0u - a; ref = a == 1u ? za.z : a == 2u ? za.x : a == 4u ? zb.x : a == 8u ? ze.w : a == 16u ? za.w : a == 32u ? zb.w : a == 64u ? zd.y : a == 128u ? ze.z : a == 256u ? zd.w : zb.y; }
                float by = 0.1 * ref;
                far_ = (abs(za.z - ref) > by ? 1u : 0u) | (abs(za.x - ref) > by ? 2u : 0u) | (abs(zb.x - ref) > by ? 4u : 0u) | (abs(ze.w - ref) > by ? 8u : 0u) | (abs(za.w - ref) > by ? 16u : 0u)
                     | (abs(zb.w - ref) > by ? 32u : 0u) | (abs(zd.y - ref) > by ? 64u : 0u) | (abs(ze.z - ref) > by ? 128u : 0u) | (abs(zd.w - ref) > by ? 256u : 0u) | (abs(zb.y - ref) > by ? 512u : 0u);
                far_ &= BEHIND;
            }
            if ((IS(MINE) ? BEHIND : SHOWN) != 0u) what ^= STAYS;
            else if (IS(A_WALL))
            {
                // (sf381) A wall's pattern has noise in it: with a fifth of it left, one pixel of ten finds nobody among those ten who shows it, with a tenth one of three, and was the bare floor's: sand in the last frames of a lamp's shade. Who does is looked for in seven by seven, then in as many three pixels apart.
                // (sf414) Of a wall that is gone altogether (code 248: a pillar between the camera and the hero, for as long as it stands there: the most frequent mark of all) there is nobody to look for, and nothing of him would be shown. It was looked for all the same, ninety-eight times at every pixel: up to
                // 5 ms a frame with one of them across the picture.
                // (sf517) And of whom there is next to nothing in this pixel nobody has to be found: a wall that is all there but for a twentieth, or gone but for as much. All ninety-eight places were asked for a twentieth of a colour, and mostly in vain (recording 941: 413 of 18,599 marked pixels another colour by more than one step of 255, six at the most).
                float w_ = float(what & 0xFFu) * (1.0 / 248.0);
                if ((IS(MINE) ? w_ : 1.0 - w_) > LITTLE)
                {
                    // (sf501) The seven by seven in sixteen gathers of either texture, not in ninety-eight reads: deep inside a plant that has only begun to dissolve everybody round is as he is himself, and all of them were asked one by one. Between equally near ones the first in reading order is taken, as before.
                    // (sf517) A gather of either texture at once, and what they say as bits, a row of seven places seven of them; then the colours of those alone, two at a time. Farther off the places are three pixels apart: half a row of reads at once.
                    int end_ = int(min(f, 0.0));         // 0 (so that these stay loops)
                    for (float s = 1.0; s < 4.0 && found == 0.0; s += 2.0)
                    {
                        uvec2 on = uvec2(0u);
                        // Is it the same wall, and does it show what is looked for there: something farther than that wall (this pixel shows the wall), or the wall? By a 4096th of all depths, as the marks have it.
#define SEEK(M, Z, B)                                                                                                    \
                        {                                                                                                \
                            float d_ = fma(Z, 1.0 / 4096.0, -M); d_ = fma(M, by_, max(d_, d_ * way_));                   \
                            if (d_ < 0.0 && abs(M - f_) <= 0.1 * f_ && M < WALL && (floatBitsToUint(M) & 0xFFu) < 249u) k_ |= B; \
                        }
                        float f_ = f * (1.0 / 4096.0), way_ = IS(MINE) ? 1.0 : -1.0, by_ = IS(MINE) ? TOL : -TOL;
                        for (int r = 0; r < (s < 2.0 ? 16 : 14) + end_; r++)
                        {
                            uint k_ = 0u, row;
                            if (s < 2.0)
                            {
                                // w and z: two places of this row; x and y: of the next one
                                vec2 g = vec2(float(r & 3), float(r >> 2)) * 2.0 - 3.0; vec4 m = AROUND(MARK, INPUT.zw, g.x, g.y), zq = AROUND(DEPTH, VIEW[132].zw, g.x, g.y);
                                SEEK(m.w, zq.w, 1u) SEEK(m.z, zq.z, 2u) SEEK(m.x, zq.x, 128u) SEEK(m.y, zq.y, 256u)
                                row = uint(r >> 2) * 2u; k_ = (k_ << ((uint(r) & 3u) * 2u)) & (row == 6u ? 0x7Fu : (r & 3) == 3 ? 0x2040u : 0x3FFFu);
                            }
                            else
                            {
                                vec2 g = vec2(float(r & 1) * 12.0 - 9.0, float(r >> 1) * 3.0 - 9.0);
#define ONE(T, S, X) textureLod(T, (fc + vec2(g.x + X, g.y)) * S, 0.0).x
                                vec4 m = vec4(ONE(MARK, INPUT.zw, 0.0), ONE(MARK, INPUT.zw, 3.0), ONE(MARK, INPUT.zw, 6.0), ONE(MARK, INPUT.zw, 9.0)), zq = vec4(ONE(DEPTH, VIEW[132].zw, 0.0), ONE(DEPTH, VIEW[132].zw, 3.0), ONE(DEPTH, VIEW[132].zw, 6.0), ONE(DEPTH, VIEW[132].zw, 9.0));
                                SEEK(m.x, zq.x, 1u) SEEK(m.y, zq.y, 2u) SEEK(m.z, zq.z, 4u) SEEK(m.w, zq.w, 8u)
                                row = uint(r >> 1); k_ = (k_ << ((uint(r) & 1u) * 4u)) & 0x7Fu;
                            }
                            if (row < 4u) on.x |= k_ << (row * 7u); else on.y |= k_ << ((row - 4u) * 7u);
                        }
                        // (Outside of the scene there is nothing.)
                        vec2 a_ = ceil((0.5 - fc) / s + 3.0), b_ = floor((1.0 / VIEW[132].zw - 0.5 - fc) / s + 3.0);          // the first and the last of the seven that lie in it
                        if (max(a_.x, a_.y) > 0.0 || min(b_.x, b_.y) < 6.0)
                        {
                            uint c_ = (0x7Fu << uint(clamp(a_.x, 0.0, 7.0))) & (0x7Fu >> uint(clamp(6.0 - b_.x, 0.0, 7.0)));
                            for (int r = 0; r < 7 + end_; r++) { uint k_ = float(r) >= a_.y && float(r) <= b_.y ? 0x7Fu & ~c_ : 0x7Fu; if (r < 4) on.x &= ~(k_ << uint(r * 7)); else on.y &= ~(k_ << uint((r - 4) * 7)); }
                        }
                        float best = 0.0;
                        while ((on.x | on.y) != 0u)
                        {
                            // The next two, in reading order; where there is one left the pixel itself, without a weight.
                            int e = on.x != 0u ? findLSB(on.x) : findLSB(on.y) + 28;
                            if (on.x != 0u) on.x &= on.x - 1u; else on.y &= on.y - 1u;
                            int g = on.x != 0u ? findLSB(on.x) : on.y != 0u ? findLSB(on.y) + 28 : 24;
                            if (on.x != 0u) on.x &= on.x - 1u; else if (on.y != 0u) on.y &= on.y - 1u;
                            vec4 d = vec4(e % 7 - 3, e / 7 - 3, g % 7 - 3, g / 7 - 3) * s; vec2 w = vec2(1.0 / dot(d.xy, d.xy), g == 24 ? 0.0 : 1.0 / dot(d.zw, d.zw));
                            vec3 c0 = textureLod(COLOR, (fc + d.xy) * VIEW[132].zw, 0.0).rgb, c1 = textureLod(COLOR, (fc + d.zw) * VIEW[132].zw, 0.0).rgb;
                            sum += c0 * w.x + c1 * w.y; found += w.x + w.y;
                            if (w.x > best) { best = w.x; at = uint(int(d.x) + 16) | uint(int(d.y) + 16) << 8u; }
                            if (w.y > best) { best = w.y; at = uint(int(d.z) + 16) | uint(int(d.w) + 16) << 8u; }
                        }
                    }
                }
                if (!IS(MINE) || found > 0.0) what ^= STAYS;
            }
        }
    }
    if (IS(STAYS))
    {
        ivec2 k = ivec2(fc); vec3 v = texelFetch(VELOCITY, k, 0).xyz, c = texelFetch(COLOR, k, 0).rgb;
        o_color = vec4(c, 1.0); o_depth = vec4(z); o_velocity = whose(v, false); o_seen = vec4(0.0); o_seen_z = 0.0;
        return;
    }
    // Whose motion is taken: the surface's, and that of what is behind it; of two that are behind a wall the one that is seen more.
    uint at1 = SHOWN != 0u && !IS(MINE) ? first(SHOWN) : !IS(MINE) ? at : HERE, at2 = !IS(MINE) ? HERE : BEHIND == 0u ? at : BEHIND != far_ ? most(BEHIND & ~far_, KNOWN) : HERE;
    if (far_ != 0u)
    {
        uint s_ = BEHIND & ~far_; float o = many(far_ & KNOWN) + 0.0625 * many(far_ & ~KNOWN), s = many(s_ & KNOWN) + 0.0625 * many(s_ & ~KNOWN) + (IS(MINE) ? 0.0 : 1.0);
        if (o > s) at2 = most(far_, KNOWN);
    }
    vec3 v1 = texelFetch(VELOCITY, AT(at1), 0).xyz, v2 = texelFetch(VELOCITY, AT(at2), 0).xyz; float z2 = texelFetch(DEPTH, AT(at2), 0).x;
    vec4 v_ = whose(v1, false); float all_, own, k_s = 0.0, k_b = 0.0, z_, seen = 0.0, else_ = 0.0;       // the picture: so much of the ones in `sum`, so much of the pixel's own colour
    {
        // (sf379) A sign over somebody's head fades by the engine's pattern, too, but it goes with him. It is made of sheets close behind one another, each with an opacity of its own: what shows through the first is the second in one texel and the wall in the next.
        // The pixel and its four neighbours hold every step of the engine's pattern once ((x + 2 y) mod 5): their plain mean is free of it.
        bool sign_ = IS(A_WALL) && v1.x > 0.0;
        float share = 1.0 - float(what & 0xFFu) * (1.0 / 248.0);
        // A surface with holes of its own (hair): only as much of it as is there where the pattern keeps it. (A wall has another pattern, with noise in it: there is no counting which of its pixels were due.)
        if (!IS(MINE | A_WALL))
        {
            float J = floor(VIEW[152].x + 0.5), n = dot(fc - 0.5 - VIEW[129].xy, vec2(1.0, 4.0)) + 5.0 * J; n -= 9.0 * floor(n * (1.0 / 9.0) + 0.01);
            uint r = 0x1FFu & (0x1FFu << (((what & 0xFFu) + 30u) / 31u)); r = (r | r << 9u) >> uint(n);        // whose turn it is, by the step of the pattern: 5 8 1 4 4 6 3 5 7 2 on from this pixel's
            r = ((r >> 5u) & 1u) | ((r >> 7u) & 2u) | ((r << 1u) & 4u) | ((r >> 1u) & 8u) | (r & 16u) | ((r >> 1u) & 32u) | ((r << 3u) & 64u) | ((r << 2u) & 128u) | ((r << 1u) & 256u) | ((r << 7u) & 512u);
            r &= KNOWN; share *= many(r & ten) / max(many(r), 0.01);
        }
        if (sign_ && ((IS(MINE) ? BEHIND : ten) & 15u) != 0u) ten &= 0x3FF03C0Fu;
        float a_s = found > 0.0 ? found : many(ten), a_b = IS(MINE) && found > 0.0 ? found : many(BEHIND & KNOWN) + 0.0625 * many(BEHIND & ~KNOWN);
        // The picture = what is behind + share (surface - what is behind).
        if (IS(MINE)) { k_b = 1.0 / a_b; own = share; }
        else
        {
            if (a_s == 0.0) share = 0.0;                             // (nobody anywhere round here: next to nothing of it is left; what is behind it is evened all the same)
            k_s = share / max(a_s, 1e-4); own = 1.0 - share;
            if (IS(A_WALL) && (sign_ || far_ != 0u)) { own /= 1.0 + a_b; k_b = own; }
        }
        all_ = IS(MINE) ? 1.0 - share : 1.0; sum *= IS(MINE) ? k_b : k_s;
        if (!IS(A_WALL) && v2.x == 0.0) { seen = 1.0; o_seen_z = z2; }      // (at2: this very texel where it shows what is behind; the ground has no motion of its own)
        else o_seen_z = 0.0;
        else_ = IS(A_WALL) ? 0.0 : 2.0 / 255.0;
        // (sf379) A sign: the pixel is its own however little of it is there. (It is not drawn once more: as the ground's its pale picture would be remembered with that.)
        if (share >= 0.5 || sign_) z_ = IS(MINE) ? z : f;
        else { v_ = whose(v2, v1.z > 0.0); z_ = z2; }
    }
#define HOW(I) ((ten & (1u << I)) != 0u ? k_s : (ten & (0x400u << I)) != 0u ? ((ten & (0x100000u << I)) != 0u ? k_b : k_b * 0.0625) : 0.0)
#define ADD(P, W) { float w = W; sum = vec3(fma(P.r, w, sum.r), fma(P.g, w, sum.g), fma(P.b, w, sum.b)); }
#define FOUR(I, W, A, B, C, D)                                                                                           \
    {                                                                                                                    \
        ivec2 k = ivec2(fc); vec3 p = texelFetch(COLOR, k + A, 0).rgb, q = texelFetch(COLOR, k + B, 0).rgb, r = texelFetch(COLOR, k + C, 0).rgb, s = texelFetch(COLOR, k + D, 0).rgb; \
        ADD(p, HOW(I) * W) ADD(q, HOW((I + 1)) * W) ADD(r, HOW((I + 2)) * W) ADD(s, HOW((I + 3)) * W)                      \
    }
    if ((ten & 0x3C0Fu) != 0u) FOUR(0, 1.0, ivec2(0, -1), ivec2(-1, 0), ivec2(1, 0), ivec2(0, 1))
    if ((ten & 0x3C0F0u) != 0u) FOUR(4, 0.5, ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1), ivec2(1, 1))
    ivec2 k = ivec2(fc); vec3 c = texelFetch(COLOR, k, 0).rgb;
    if ((ten & 0xC0300u) != 0u) { vec3 p = texelFetch(COLOR, k + ivec2(-2, 0), 0).rgb, q = texelFetch(COLOR, k + ivec2(2, 0), 0).rgb; ADD(p, HOW(8) * 0.2) ADD(q, HOW(9) * 0.2) }
    o_color = vec4(fma(sum, vec3(all_), c * own), 1.0);
    o_depth = vec4(z_);
    o_velocity = v_;
    o_seen = vec4((IS(MINE) ? sum : c) * seen, max(seen, else_));      // (sf516) a little alpha without a colour: not the ground, somebody else is seen through him (people_plate.glsl passes it on)
    if (seen == 0.0) o_seen_z = 0.0;
}
