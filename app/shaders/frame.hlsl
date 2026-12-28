// What every pass knows. Lengths in pixels of the target, y down, unless said otherwise.
cbuffer Frame : register(b0) {
    float4 frame;   // size of the target, one over it
    float4 air;     // seconds; how high the light has risen in the word, 0 to 1; a dump is held over it; something went wrong
    float4 word;    // how far below its place in the picture of it the word stands; where its foot is there; how tall it is; pixels in 1/96 inch
    float4 lens;    // the words: blur of the new ones, blur of the old ones; opacity of the new ones, of the old ones
};
SamplerState once : register(s0);

float chance(uint2 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * 1664525u; v.y += v.x * 1664525u;
    v ^= v >> 16;
    v.x += v.y * 1664525u; v.y += v.x * 1664525u;
    return ((v.x ^ v.x >> 16) & 0xFFFFu) / 65536.0;
}

// from ink to frost, as a screen shows it
static const float3 INK = float3(.016, .027, .043);
float3 ice(float t) {
    t = saturate(t);
    float3 c = lerp(INK, float3(.043, .102, .165), smoothstep(0, .30, t));
    c = lerp(c, float3(.173, .290, .388), smoothstep(.30, .58, t));
    c = lerp(c, float3(.561, .714, .788), smoothstep(.58, .84, t));
    return lerp(c, float3(.863, .910, .933), smoothstep(.84, 1, t));
}
