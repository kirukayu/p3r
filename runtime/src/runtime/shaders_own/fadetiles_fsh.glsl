#version 450 core
// Where anything is marked at all (make_fade.py, make_walls.py, make_own.py): a texel for each 16 x 16 of the view's. The passes that even what fades go over those tiles alone (fade_vsh.glsl): most of the picture has no mark, and to read it and go away again was a
// millisecond of every frame. All 256 marks are read, and those one texel round them, four at a time, row by row until one is found: a mark that was missed would leave its pixel in the pattern; and what fade_even.glsl says of the ground behind is read bilinearly, a texel beside a mark as well.
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };       // 129.xy the view's first texel
layout (binding = 3) uniform sampler2D MARK;                         // point sampled; 0 where there is nothing, else above 0
layout (location = 0) out vec4 o;
#define FOUR(X) textureGather(MARK, (at + vec2(X, y)) * t)

void main()
{
    vec2 t = 1.0 / vec2(textureSize(MARK, 0)), at = floor(gl_FragCoord.xy) * 16.0 + VIEW[129].xy;
    float any = 0.0;
    for (float y = 0.0; y < 17.0 && any == 0.0; y += 2.0)
    {
        vec4 m = max(max(max(max(FOUR(0.0), FOUR(2.0)), max(FOUR(4.0), FOUR(6.0))), max(max(FOUR(8.0), FOUR(10.0)), max(FOUR(12.0), FOUR(14.0)))), FOUR(16.0));
        any = max(max(m.x, m.y), max(m.z, m.w));
    }
    o = vec4(any > 0.0 ? 1.0 : 0.0);
}
