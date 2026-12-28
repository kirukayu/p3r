// The fog, at half the size: how thick it is, where it is drawn to, and its grain in the word. The same formula as on 0x1a.cc.
float hash(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float noise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x), lerp(hash(i + float2(0, 1)), hash(i + 1), f.x), f.y);
}
float cloud(float2 p) {
    float v = 0, a = .5;
    [unroll] for (int i = 0; i < 5; i++) {
        v += a * noise(p);
        p = float2(.8 * p.x - .6 * p.y, .6 * p.x + .8 * p.y) * 2.02 + 17;
        a *= .5;
    }
    return v;
}

float4 main(float4 px : SV_Position) : SV_Target {
    float2 at = px.xy * 2 / word.w, p = float2(at.x, frame.y / word.w - at.y) / 210;
    float s = air.x, t = s * .07;
    float2 q = float2(cloud(p + float2(0, t)), cloud(p + float2(5.2, 1.3) - t));
    float f = cloud(p + 1.8 * q + float2(t * .6, -t)) * .8 + cloud(p * 2.6 + 2.4 * q + float2(-t * 1.7, t * .8)) * .3;
    return float4(smoothstep(.28, .98, f), q, cloud(p * 3 + q * 1.6 + float2(s * .06, -s * .05)));
}
