#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
// Before the upscaler's passes, 176 x 99 cells over the view: for how long has nothing at all happened here? What stands still takes new samples in more and more slowly (pass2_calm.glsl), so that it does not
// blink with the jitter; where somebody moves, a light changes, a shadow passes, a screen or a flame flickers it must not.
// The jitter goes round in sixteen frames, and a picture in which nothing happens is then the same to the bit: a cell is compared with itself one whole round ago. Its last 32 frames lie one below the
// other. In a round in which the resolution or the jitter's place has changed that says nothing; then a cell must not have jumped since the last frame, and does not grow older.
//   o.x  the cell's brightness in this frame; o.y 0: something happens here, up to 1: nothing for 31 frames
// Four bilinear reads: at 704 x 396 a cell is four texels wide and they cover it. (96 x 54 cells with 36 reads each took 1.0 ms: neighbouring cells read the picture seven texels apart, and every read missed the cache.)
layout (binding = 0) uniform sampler2D COLOR;       // bilinear
layout (binding = 1) uniform sampler2D WATCH;       // the last 32, point
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS; };
layout (binding = 2, std140) uniform Fast { vec4 INPUT, COLOUR, MORE, SHARE; };      // SHARE.z: this frame's place among the 32; .w: 1 when the frame sixteen before had the same view and jitter
layout (location = 0) out vec4 o;
#define CELLS vec2(176.0, 99.0)
#define TIGHT 0.002
#define JUMP 0.03

void main()
{
    vec2 fc = vec2(gl_FragCoord.x, gl_FragCoord.y - SHARE.z * CELLS.y), cell = VIEW[130].xy / CELLS, to = 1.0 / (CELLS * vec2(1.0, 32.0));
    vec2 p = (min(fma(fc, cell, VIEW[152].zw), VIEW[130].xy - 1.5) + VIEW[129].xy) * VIEW[132].zw, d = cell * VIEW[132].zw * 0.25;      // the jitter taken off
    vec3 a = textureLod(COLOR, p - d, 0.0).rgb, b = textureLod(COLOR, p + d, 0.0).rgb, c = textureLod(COLOR, vec2(p.x - d.x, p.y + d.y), 0.0).rgb, e = textureLod(COLOR, vec2(p.x + d.x, p.y - d.y), 0.0).rgb;
    vec2 last = textureLod(WATCH, vec2(fc.x, fract((SHARE.z + 31.0) * (1.0 / 32.0)) * (32.0 * CELLS.y) + fc.y) * to, 0.0).xy;
    float then = textureLod(WATCH, vec2(fc.x, fract((SHARE.z + 16.0) * (1.0 / 32.0)) * (32.0 * CELLS.y) + fc.y) * to, 0.0).x;
    float x = dot(a + b + c + e, vec3(0.0625, 0.125, 0.0625));
    // The same as a whole round ago: the history has at least those sixteen samples.
    float age = SHARE.w > 0.5 ? (abs(x - then) > TIGHT ? 0.0 : min(max(last.y + 1.0 / 31.0, 16.0 / 31.0), 1.0)) : abs(x - last.x) > JUMP || FLAGS.x >= 1.0 ? 0.0 : last.y;
    o = vec4(x, age, 0.0, 0.0);
}
