#version 450 core
// What fade_even.glsl made of the marked pixels, into the game's own colour, motion and depth: the scene is drawn by then, and only the upscaler reads them on.
layout (binding = 0) uniform sampler2D COLOR;                        // fade_even.glsl's three
layout (binding = 1) uniform sampler2D DEPTH;
layout (binding = 2) uniform sampler2D VELOCITY;
layout (binding = 3) uniform sampler2D MARK;
layout (location = 0) out vec4 o_color;
layout (location = 1) out vec4 o_velocity;                           // the motion, and in the other two of the game's four channels whether it is somebody's who is drawn once more, and whether such a one is before it, less than half there

void main()
{
    // (sf512) All four at once: a read that waits for another one is what a pass like this spends its time on.
    ivec2 k = ivec2(gl_FragCoord.xy);
    vec4 m = vec4(texelFetch(MARK, k, 0).x, texelFetch(DEPTH, k, 0).x, texelFetch(VELOCITY, k, 0).xy); vec3 c = texelFetch(COLOR, k, 0).rgb;
    o_color = vec4(c.r, c.g, c.b, 1.0);
    o_velocity = vec4(m.zw, vec2(uvec2(fma(m.zw, vec2(65535.0), vec2(0.5))) & 1u));
    gl_FragDepth = m.y;
    if (m.x == 0.0) discard;
}
