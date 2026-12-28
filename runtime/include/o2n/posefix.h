#pragma once

/*
 * P3R fork (sf223), previous_pose: the pose a skinned mesh had in the last picture (src/runtime/posefix.c, notes/pose).
 *
 * The motion the upscaler and the frame generation go by comes from two poses of a mesh, this frame's and the last one's. The engine keeps them in
 * two buffers for every section of every level of detail and takes them in turns; which one is the last is told by a number that grows with every
 * pose the game makes. When that number has grown by more than one, it takes the pose before for lost and uses this frame's twice: the whole body
 * moves like a statue for a frame. That happens whenever the game makes two poses in a frame (the hero's first step down a stair), when the level of
 * detail changes and when a face's morphs begin or end (a blink), because each of these has buffers of its own that were last written long ago.
 *
 * The pose of the last picture is still there, in the data the render thread is about to throw away. In those cases it goes along with the new one,
 * and the engine puts it into the buffer of the pose before by its own code.
 */

#include <stdint.h>

/* What the wraps of the engine's functions jump to: FSkeletalMeshObjectGPUSkin::UpdateDynamicData_RenderThread and
   FGPUBaseSkinVertexFactory::FShaderDataType::UpdateBoneData; then the functions themselves (their trampolines). */
/* (sf349t) Somebody who faces another way from one frame to the next (a passer-by who changes from one pose to another without anything between, exp472) has no half way: every point goes straight to the other side, and in the picture between the two the body is a
   line and torn. FScene::GetPrimitiveUniformShaderParameters_RenderThread hands every thing its last transform; what has turned by more than g_o2n_turn_cos (thousandths of the cosine) gets this frame's turn for it, and a pose that has, the engine's own "the last one is lost".
   Both together count: a turn that goes over from the pose to the thing itself (the animation ends, the actor is turned instead) is none. */
uint64_t o2n_pose_params_target(void);
void o2n_pose_params_ready(uint64_t params_fn);
extern volatile uint32_t g_o2n_turn_on, g_o2n_turn_cos; /* on: 0 off, 1 on, 2 only counted */
/* Poses kept, poses turned by themselves, things turned with a pose, without one, poses given back (the thing had turned against them), no room, the mesh's place in its proxy, things that also were somewhere else. */
extern volatile uint32_t g_o2n_turn_n[8];

uint64_t o2n_pose_target(void);
uint64_t o2n_pose_bones_target(void);
void o2n_pose_ready(uint64_t update_fn, uint64_t bones_fn);

/* Live: 0 the engine's way, 1 the last picture's pose goes along. */
extern volatile uint32_t g_o2n_pose_on;
/* Updates seen; those whose number grew by more than one, that sent the same pose again, that changed the level of detail (to a finer one: apart), whose
   morphs began or ended; two for the same frame; the poses handed along; bones of a finer level the last pose did not have; (sf224) updates that came after frames without one, and
   those frames. */
enum { POSEN_SEEN, POSEN_JUMP, POSEN_SAME, POSEN_LOD, POSEN_FINER, POSEN_MORPH, POSEN_TWICE, POSEN_GIVEN, POSEN_BONES, POSEN_GAPS, POSEN_MISSED, POSEN_N };
extern volatile uint32_t g_o2n_pose_n[POSEN_N];
/* The last of them, for reads from the PC: the frame, the mesh (low 32 bits), what (bits by POSEN_*) with the levels of detail before and after in
   the second and third byte, how much the number grew, bones, bones made up. */
#define O2N_POSE_RING 1024u
extern volatile uint32_t g_o2n_pose_log[O2N_POSE_RING][6], g_o2n_pose_log_n;
