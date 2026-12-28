#version 460
// P3R fork, gpu_taau's self-check (src/runtime/nvn_taau.c ta_selftest): gl_FragCoord.y into an R32F target (row y of
// memory must hold y + 0.5) and 1 + 1.9/64 into an R11G11B10F one (1 + 1/64 read back: the write truncates; 1 + 2/64:
// it rounds).

layout (location = 0) out vec4 o_row;
layout (location = 1) out vec4 o_k;

void main()
{
    o_row = vec4(gl_FragCoord.y);
    o_k = vec4(1.0 + 1.9 / 64.0);
}
