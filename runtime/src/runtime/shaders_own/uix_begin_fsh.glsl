#version 450 core
// glow.glsl's result into the game's own level, texel by texel.
layout (binding = 0) uniform sampler2D NEW;
layout (location = 0) out vec4 o;
void main() { o = vec4(texelFetch(NEW, ivec2(gl_FragCoord.xy), 0).rgb, 1.0); }   // the last channel is ours (glow.glsl, mine)
