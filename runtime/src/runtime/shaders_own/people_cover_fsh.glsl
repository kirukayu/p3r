#version 450 core
// Has a blast gone off (7.32)? One pixel for the whole picture, drawn behind people_fog2.glsl. Smoke, a flash, a picture that opens over the screen: what stands in it or before it can not be taken half way, for the pictures show the smoke where somebody is, and what is remembered behind him is what was there before it.
// Then everybody is left as the frame has him, all over the picture and for half a second (people_fsh.glsl, people_world.glsl). Told by tiles, a leg stood half way in one of them and where the frame has it in the next (film all.n2b, 17688); told by the body and frame by frame, he came and went (all.n5b, 17949 to 17953).
//   o.x   1: this frame; it dies down by one part in HOLD a frame; 0: there is none
//   o.y   how much of the picture is another colour at once
layout (binding = 0) uniform sampler2D FOG2_Z;   // people_fog2.glsl's: w, and from x = 12 on six that are all of the picture, 16 x 16 tiles each (counted tile by tile in here, one read behind the other, it would be half a millisecond)
layout (binding = 1) uniform sampler2D LAST;     // this one, a frame ago
layout (binding = 2) uniform sampler2D CROWD_Z;  // people_fog.glsl's: its size
#ifndef FROM
#define FROM 0.02        // of all tiles
#endif
#ifndef HOLD
#define HOLD 16.0
#endif
layout (location = 0) out vec4 o;
void main()
{
    ivec2 n_ = textureSize(CROWD_Z, 0);
    float k_ = (texelFetch(FOG2_Z, ivec2(12, 0), 0).w + texelFetch(FOG2_Z, ivec2(13, 0), 0).w + texelFetch(FOG2_Z, ivec2(14, 0), 0).w + texelFetch(FOG2_Z, ivec2(12, 1), 0).w + texelFetch(FOG2_Z, ivec2(13, 1), 0).w + texelFetch(FOG2_Z, ivec2(14, 1), 0).w) * 256.0 / (float(n_.x) * float(n_.y));
    float was_ = clamp(texelFetch(LAST, ivec2(0), 0).x, 0.0, 1.0) - 1.0 / HOLD;      // (the very first time that is whatever lay there)
    o = vec4(k_ > FROM ? 1.0 : was_ > 0.01 ? was_ : 0.0, k_, 0.0, 1.0);
}
