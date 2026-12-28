#version 450 core
#define STEP_ 2
// People between two poses (sf353), pass "body": the mean way of whoever is there, in two steps. A frame that is shown for three refreshes makes people late by more than the one refresh they always are: the next pose is not drawn yet. Their limbs wait for it.
// Their body goes on at its own even pace meanwhile, or whoever runs would be off their place by up to 35 pixels, there and back (long_frames.py). A leg says nothing about that pace, the whole of somebody does.
//   STEP_ 1, a pixel for 8 x 8 texels: the sum of the ways, NDC (xy), of the depths (z), how many (w), of 16 texels, a quarter of all; only of what is theirs
//   STEP_ 2, the same size: the mean of what lies within seven of those either way and about as far away; w: 1 where somebody is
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

layout (location = 0) out vec4 o;
#if STEP_ == 1
layout (binding = 0) uniform sampler2D MOTION;
layout (binding = 1) uniform sampler2D DEPTH;
layout (binding = 2) uniform sampler2D VELOCITY;
void main()
{
    vec2 c = floor(gl_FragCoord.xy) * 8.0 + 1.5; vec4 s = vec4(0.0);
    for (int i = 0; i < 16; i++)
    {
        vec4 none = min(s.wwww, vec4(0.0));
        vec2 fc = c + none.xy + vec2(float(i & 3), float(i >> 2)) * 2.0, n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)), m = textureLod(MOTION, fc * TEXEL.xy, 0.0).xy;
        float z = textureLod(DEPTH, fc * TEXEL.xy, 0.0).x, v = textureLod(VELOCITY, fc * MAP_.zw, 0.0).x;
        vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
        vec2 own = vec2(unlog(m.x), unlog(m.y)) - (n - p.xy / p.z);
        float w = v > 0.0 && max(abs(own.x), abs(own.y)) < FAR && fc.x < VIEW_.x && fc.y < VIEW_.y ? 1.0 : 0.0;
        s = fma(vec4(own, z, 1.0), vec4(w), s);
    }
    o = s * (1.0 / 16.0);
}
#else
layout (binding = 0) uniform sampler2D WAYS;     // step 1's; point
#define ALIKE 0.12      // depths this close, of their own: the same somebody
void main()
{
    ivec2 c = ivec2(gl_FragCoord.xy), most = textureSize(WAYS, 0) - 1; vec4 s = vec4(0.0); float z = 0.0;
    // Somebody within a pixel either way, too: what is asked for later is read bilinearly.
    for (int i = 0; i < 9; i++) { vec4 a = texelFetch(WAYS, clamp(c + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), most), 0); float d = a.z / max(a.w, 1e-4); z = a.w > 0.0 && d > z ? d : z; }
    if (z <= 0.0) { o = vec4(0.0); return; }
    for (int y = -7; y <= 7; y += 2)
        for (int x = -7; x <= 7; x += 2)
        {
            vec4 a = texelFetch(WAYS, clamp(c + ivec2(x, y), ivec2(0), most), 0);
            float d = a.z / max(a.w, 1e-4), w = a.w > 0.0 && abs(d - z) < ALIKE * z ? 1.0 : 0.0;
            s = fma(a, vec4(w), s);
        }
    o = s.w > 0.0 ? vec4(s.xy / s.w, 0.0, 1.0) : vec4(0.0);
}
#endif
