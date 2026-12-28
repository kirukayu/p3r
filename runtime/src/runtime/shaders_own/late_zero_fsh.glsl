#version 450 core
// People between two poses (sf358), pass "zero" (input resolution): the marks (late_mark.glsl MID, CAME) taken off again, in the tiles that held them: the targets are 0 everywhere else and stay so. All of both took 2 to 7 MiB of writing a frame.
layout (location = 0) out uint o;
void main() { o = 0u; }
