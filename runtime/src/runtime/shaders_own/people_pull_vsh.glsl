#version 460
#define PULL 1
// People drawn once more (sf368, README.md): a vertex of somebody at the time a picture is seen. The game's own velocity pass works out where every vertex is in this frame and was in the last one; its shader leaves both
// behind (people_vs.py), so nothing has to be skinned again.
// (sf469) This one takes people_vsh.glsl's place (S/late/put_arc.py). There a vertex went straight across from its place in the last frame to its place in this one. Whoever turns by 60 degrees in a frame is
// a seventh thinner half way across: thin in every other picture, for as long as he turns. And a foot that comes down, a hand that swings back do not go straight either. Now everybody has a frame of his own that
// turns and goes along with him (PeSet, pe_place), a vertex goes from pose to pose in that frame, and along the bend that its last three places make.
//   gl_Position   the newest pose, `GO.x` of its last way on (0 or less: back towards the pose before), and as far on as the whole of them goes by itself, seen by the made picture's camera
layout (location = 0) in vec3 i_a;          // what the game's own vertex shader left of the vertex (people_vs.py), clip space, with the jitter: x, y, w in this frame ...
layout (location = 1) in vec3 i_b;          // ... and in the last one by its own camera
layout (location = 2) in vec3 i_c;          // the same out of the last frame's list: there it was this frame's, by the last frame's camera, so it is i_b again, or it is another vertex ...
layout (location = 3) in vec3 i_d;          // ... and in the frame before the last one, by that one's camera
layout (binding = 0, std140) uniform Way
{
    vec4 TO[4];     // the newest picture's clip space, no jitter, to the made one's (columns)
    vec4 ON[4];     // the last picture's to the newest one's
    vec4 JIT;       // the jitter in the numbers: xy: this frame's, zw: the last one's
    vec4 GO;        // x: the share of their own way; y: the z of clip space, one number for all (an endless far plane); z, w: a unit of the view in one of clip space, across and up
    vec4 BACK[4];   // the clip space of the picture before the last one to the newest one's
    vec4 JIT2;      // the jitter in the last list's numbers: xy: its own frame's, zw: the one's before
    vec4 STEP;      // x: the refreshes this frame's way took for each the last one's did; y: their share of both
                    // z: 1 (7.32): the list is the next frame's, the newest picture is of the frame before it: "this frame" is the next one in all of the above, and the pictures have him where he was in the last one and in the one before that
};
layout (binding = 1, std140) uniform Whose
{
    vec4 HOW;       // x: 1; 0: they were put somewhere else, no way leads there; y: how much of them there is, 1: all; less: they fade before the camera; z: 1: their shader leaves parts out by a texture (hair); w: 1: the last picture's colours are not theirs
    vec4 NOW[4];    // from where they stand in this frame to where they are in the made picture, the newest clip space's x, y, w: three columns and what is added
    vec4 WAS[4];    // ... from where they stood in the last one
    vec4 ERE[4];    // ... and in the one before
    vec4 BEND;      // x: 1: that one counts; y: for a test: whoever's vertices are known from three frames stands so far to the right of where he is; z: 1 (7.32): he is in the last list alone (i_c, i_d), and stands where that one has him
};
#ifdef PULL
layout (binding = 2, std140) uniform Ours { vec4 not_his[12]; vec4 PULL3_, PULL4_, PULL5_; };       // common.glsl's
#endif
layout (location = 0) out vec3 o_now;       // where the surface is in the newest picture (x, y, w)
layout (location = 1) out vec3 o_then;      // ... and in the last one
layout (location = 2) flat out vec3 o_how;
layout (location = 3) out vec3 o_at;        // (sf499) ... and in the picture that is made (x, y, w)
void main()
{
    vec3 a = i_a, b = i_b, c = i_c, d = i_d;
    a.xy = fma(JIT.xy, -a.zz, a.xy); b.xy = fma(JIT.zw, -b.zz, b.xy);
    c.xy = fma(JIT2.xy, -c.zz, c.xy); d.xy = fma(JIT2.zw, -d.zz, d.xy);
    bool left_ = BEND.z > 0.5;
    b = mix(b, c, bvec3(left_));
    vec3 was = fma(ON[0].xyw, b.xxx, fma(ON[1].xyw, b.yyy, fma(ON[2].xyw, GO.yyy, ON[3].xyw * b.z)));
    vec3 ere = fma(BACK[0].xyw, d.xxx, fma(BACK[1].xyw, d.yyy, fma(BACK[2].xyw, GO.yyy, BACK[3].xyw * d.z)));
    vec3 p = fma(NOW[0].xyz, a.xxx, fma(NOW[1].xyz, a.yyy, fma(NOW[2].xyz, a.zzz, NOW[3].xyz)));
    vec3 q = fma(WAS[0].xyz, was.xxx, fma(WAS[1].xyz, was.yyy, fma(WAS[2].xyz, was.zzz, WAS[3].xyz)));
    vec3 r = fma(ERE[0].xyz, ere.xxx, fma(ERE[1].xyz, ere.yyy, fma(ERE[2].xyz, ere.zzz, ERE[3].xyz)));
    vec3 go = p - q, e = fma(r - q, STEP.xxx, go);      // this frame's way, and by how much it is another than the last one's
    vec3 off = abs(c - b), g = go * vec3(GO.zw, 1.0), h = e * vec3(GO.zw, 1.0);
    float m = dot(h, h), k = STEP.y * min(1.0, sqrt(dot(g, g) / max(m, 1e-9)));       // never more than the way itself: whoever has stopped stands (way_bend)
    bool same = BEND.x > 0.5 && max(off.x, off.y) < 0.0005 * b.z && off.z < 0.0005 * b.z;
    float s = left_ ? -1.0 : GO.x * HOW.x;
    p = fma(go, vec3(s), p);
    p = fma(e, vec3(same ? k * s * (s + 1.0) : 0.0), p);
    p.x = fma(same ? BEND.y : 0.0, p.z, p.x);
    gl_Position = fma(TO[0], p.xxxx, fma(TO[1], p.yyyy, fma(TO[2], GO.yyyy, TO[3] * p.z)));
#ifdef PULL
    // (sf519) The rim of the made picture gives way (people_out.glsl): what is shown at a place P is what lies at P - k (P - s) (P - s); so whoever is at that place comes to P.
    if (gl_Position.w > 0.0)
    {
        vec2 n_ = gl_Position.xy / gl_Position.w; bvec2 r_ = greaterThan(n_, vec2(0.0)); vec2 v_ = max(abs(n_) - mix(PULL3_.xw, PULL3_.zy, r_), vec2(0.0));
        if (max(v_.x, v_.y) > 0.0)
        {
            vec2 k_ = max(fma(mix(PULL5_.xw, PULL5_.zy, r_), n_.yx, mix(PULL4_.xw, PULL4_.zy, r_)), vec2(0.0)), u_ = 2.0 * v_ / (1.0 + sqrt(max(1.0 - 4.0 * k_ * v_, vec2(0.0))));
            gl_Position.xy = fma(sign(n_) * (u_ - v_), gl_Position.ww, gl_Position.xy);
        }
    }
#endif
    // (7.32) The places in the pictures there are: of the next list's they are the last pose and the one before. Another vertex, or one that nobody knows of then: a place no picture has.
    bool next_ = STEP.z > 0.5;
    o_now = mix(a, b, bvec3(next_)); o_then = next_ ? (same ? d : vec3(9.0, 9.0, 1.0)) : b; o_how = HOW.yzw; o_at = gl_Position.xyw;
}
