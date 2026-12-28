// The whole window: fog that lies low, the word it stands in, and the words over it: the ones that come, the ones that go.
Texture2D fog : register(t0);
Texture2D sign : register(t1);      // the word, as Direct2D drew it once
Texture2D words : register(t2);
Texture2D gone : register(t3);

float4 soft(Texture2D t, float2 uv, float r) { // r: pixels
    if (r < 0.35) return t.SampleLevel(once, uv, 0);
    float4 c = 0;
    float l = max(0, log2(r / 2.4));
    [loop] for (int i = 0; i < 24; i++) {
        float a = i * 2.39996, w = sqrt((i + 0.5) / 24);
        c += t.SampleLevel(once, uv + r * w * 1.6 * float2(cos(a), sin(a)) * frame.zw, l);
    }
    return c / 24;
}

float4 main(float4 px : SV_Position) : SV_Target {
    float2 uv = px.xy * frame.zw, at = uv - float2(0, word.x * frame.w);
    float4 a = fog.SampleLevel(once, uv, 0);
    float thick = smoothstep(.06, .78, a.x), tide = air.y, moves = step(.001, tide) * step(tide, .999);

    // the floor of it; and what the word lights round itself
    float3 c = lerp(INK, ice(a.x), smoothstep(.5, 1.08, uv.y) * (.44 + .2 * tide) + .035);
    float near = .66 * soft(sign, at, 42 * word.w).a + .26 * soft(sign, at, 14 * word.w).a;
    c += ice(.6) * near * (.045 + .13 * tide + .07 * air.z) * (.5 + .9 * thick);

    // the word: dim fog, and the light one that rises in it
    float grain = smoothstep(.12, .88, saturate(thick * .35 + a.w - .16));
    float y = (word.y + word.x - px.y) / word.z, edge = tide * 1.2 - .1 + (a.w - .5) * .3 * moves;
    float up = tide <= .001 ? 0 : tide >= .999 ? 1 : smoothstep(edge + .03, edge - .03, y), rim = (y - edge) / .028;
    float3 dim = ice((.31 + .27 * grain + .13 * air.z) * (1 - .45 * air.w)), lit = ice(.63 + .34 * grain);
    c = lerp(c, lerp(dim, lit, up) + ice(.95) * moves * exp(-rim * rim) * .2, sign.SampleLevel(once, at, 0).a);
    c += (chance(px.xy) + chance(px.yx + 4096) - 1) / 255.0;

    // the bar above stays as it is
    bool stays = px.y < 58 * word.w;
    if (lens.w > 0 && !stays) { float4 w = soft(gone, uv, lens.y) * lens.w; c = c * (1 - w.a) + w.rgb; }
    float4 w = stays ? words.SampleLevel(once, uv, 0) : soft(words, uv, lens.x) * lens.z;
    return float4(c * (1 - w.a) + w.rgb, 1);
}
