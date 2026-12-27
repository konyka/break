#pragma once
#include <core/types.h>
#include <math/math.h>
#include <rhi/rhi.h>

#define SKELETON_MAX_JOINTS 128
#define SKELETON_GPU_MAX_JOINTS 255u
_Static_assert(SKELETON_GPU_MAX_JOINTS >= SKELETON_MAX_JOINTS,
               "GPU joint layout must cover CPU joints");
#define SKELETON_MAX_CHANNELS 64
#define SKELETON_MAX_KEYFRAMES 256
#define SKELETON_MAX_EVENTS 32
#define SKELETON_MAX_EVENT_NAME 32
#define SKELETON_MAX_SOCKETS 32

typedef struct SkeletonSocket {
    char name[32];
    u32 joint;
    Vec3 local_offset;
    bool used;
} SkeletonSocket;

typedef struct {
    u32   joint_count;
    u32   joint_parents[SKELETON_MAX_JOINTS];
    Mat4  inverse_bind[SKELETON_MAX_JOINTS];
    Mat4  current_pose[SKELETON_MAX_JOINTS];
    Mat4  previous_pose[SKELETON_MAX_JOINTS];
    bool  history_valid;
    /* Persistent scratch buffers for local/world pose computation
     * (avoids ~16KB stack allocation per evaluate call). */
    Mat4  _local_poses[SKELETON_MAX_JOINTS];
    Mat4  _world_poses[SKELETON_MAX_JOINTS];
    /* Each slot packs current then previous pose; slots still alternate for
     * in-flight safety while the vertex shader fetches both generations. */
    RHIBuffer joint_buf[2];
    RHIDevice *device;
    SkeletonSocket sockets[SKELETON_MAX_SOCKETS];
    u32 socket_count;
} Skeleton;

typedef enum {
    ANIM_PATH_TRANSLATION,
    ANIM_PATH_ROTATION,
    ANIM_PATH_SCALE,
} AnimPathType;

/* glTF sampler interpolation. LINEAR is the default (value 0) so a zero-init or
 * legacy channel behaves exactly as before. STEP holds the current keyframe until
 * the next one (no interpolation), per glTF 2.0. */
typedef enum {
    ANIM_INTERP_LINEAR = 0,
    ANIM_INTERP_STEP,
} AnimInterp;

typedef struct {
    AnimPathType path;
    AnimInterp   interp;
    u32          joint_index;
    u32          keyframe_count;
    f32          times[SKELETON_MAX_KEYFRAMES];
    f32          values[SKELETON_MAX_KEYFRAMES][4];
} AnimChannel;

typedef struct {
    f32  time;
    char name[SKELETON_MAX_EVENT_NAME];
} AnimEvent;

typedef struct {
    f32         duration;
    f32         time;
    bool        playing;
    bool        loop;
    u32         channel_count;
    AnimChannel channels[SKELETON_MAX_CHANNELS];
    u32         event_count;
    AnimEvent   events[SKELETON_MAX_EVENTS];
} AnimClip;

void skeleton_init(Skeleton *sk, RHIDevice *dev);
void skeleton_shutdown(Skeleton *sk);
void skeleton_set_joints(Skeleton *sk, u32 count, const u32 *parents, const Mat4 *inv_bind);
void skeleton_evaluate(Skeleton *sk, const AnimClip *clip, f32 dt);
/* Apply per-bone local TRS (from anim_blend_evaluate) and compute skinning matrices. */
void skeleton_apply_local_trs(Skeleton *sk,
                              const Vec3 *local_pos, const Quat *local_rot, const Vec3 *local_scale);
/* Joint world matrices from local TRS (no inverse-bind); for IK after blending. */
void skeleton_compute_world_transforms(Skeleton *sk,
                                       const Vec3 *local_pos, const Quat *local_rot, const Vec3 *local_scale,
                                       Mat4 *out_world);
void skeleton_upload(Skeleton *sk);

bool skeleton_socket_set(Skeleton *sk, const char *name, u32 joint, Vec3 local_offset);
bool skeleton_socket_get(const Skeleton *sk, const char *name, Vec3 *out_world);

/* Current-frame joint texel buffer (rhi_frame_index & 1). */
RHIBuffer skeleton_joint_slot(const Skeleton *sk);
void anim_clip_init(AnimClip *clip, f32 duration, bool loop);
void anim_clip_add_channel(AnimClip *clip, u32 joint_index, AnimPathType path,
                            u32 keyframe_count, const f32 *times, const f32 *values);
void anim_clip_add_event(AnimClip *clip, f32 time, const char *name);
