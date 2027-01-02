#version 450 core
/* P3R fork (7.32), the colours of a mod (o2n/tint.h). The game draws its whole interface through one vertex shader, UE's FDefaultVS, and gives it plain colours, whole bytes divided by 255. This is that shader (position by the matrix, colour to the power the
   game sets, texture place), but a colour that stands in the mod's list goes on as the mod's. T: 256 places, two to a row, each the game's colour with bit 24 set and the mod's; a place whose second word has its highest byte set counts only while the
   pause menu is open. The last row: what is blue and in no list turns pink as well; the pause menu is open. It is a
   uniform buffer, bound where the game's shaders have their own constants, so that the compiler cannot take what stands there now for the answer. */
layout (binding = 1, std140) uniform Own { vec4 data[5]; } own;

layout (binding = 2, std140) uniform Colours { uvec4 T[129]; };

layout (location = 0) in vec4 in_attr0;
layout (location = 1) in vec4 in_attr1;
layout (location = 2) in vec4 in_attr2;
layout (location = 0) out vec4 out_attr0;
layout (location = 1) out vec4 out_attr1;

vec3 turned(vec3 c)
{
    const uvec3 b = uvec3(c * 255.0 + 0.5);
    const uint key = 0x01000000u | b.x << 16 | b.y << 8 | b.z;
    uint at = key * 0x9E3779B1u >> 24;
    for (int i = 0; i < 8; i++) {
        const uvec4 row = T[at >> 1];
        const uvec2 e = (at & 1u) != 0u ? row.zw : row.xy;
        if (e.x == key) {
            if (e.y >> 24 != 0u && T[128].y == 0u) {
                break;
            }
            return vec3(float(e.y >> 16 & 255u), float(e.y >> 8 & 255u), float(e.y & 255u)) / 255.0;
        }
        if (e.x == 0u) {
            break;
        }
        at = (at + 1u) & 255u;
    }
    /* From cyan (160 degrees) to violet (262), as far as it has a colour at all: the hue turns, light and depth stay. */
    const float most = max(c.x, max(c.y, c.z)), least = min(c.x, min(c.y, c.z)), d = most - least;
    if (T[128].x != 1u || c.z < c.x || most != max(c.y, c.z) || d < 0.06 * most || d <= 0.0) {
        return c;
    }
    const float hue = most == c.z ? 240.0 + 60.0 * (c.x - c.y) / d : 120.0 + 60.0 * (c.z - c.x) / d;
    if (hue < 160.0 || hue > 262.0) {
        return c;
    }
    float s = d / most;
    const float far = clamp((hue - 190.0) / 10.0, 0.0, 1.0); /* cyan becomes cream, blue pink */
    s *= mix(0.33, 1.0, far);
    const vec3 to = mix(vec3(1.0, 0.7, 0.0), vec3(1.0, 0.0, 0.35), far); /* 42 and 339 degrees, full */
    return most * mix(vec3(1.0), to, s);
}

void main()
{
    gl_Position = in_attr0.x * own.data[1] + in_attr0.y * own.data[2] + in_attr0.z * own.data[3] + in_attr0.w * own.data[4];
    const vec3 c = turned(in_attr1.xyz);
    out_attr0 = vec4(exp2(log2(abs(c)) * own.data[0].x), in_attr1.w);
    out_attr1 = vec4(in_attr2.xy, 0.0, 1.0);
}
