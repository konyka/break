/* test_movie_entity_node.c - the reference Track View entity node
 * (CAnimEntityNode::Animate) for transform, visibility and events. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_entity_node.h>
#include <movie/movie_noise.h>
#include <stdio.h>
#include <string.h>

typedef struct Entity {
    MovieVec3 pos;
    MovieQuat rot;
    MovieVec3 scale;
    bool hidden;
    u32 pos_writes, rot_writes, scale_writes, hide_writes;
    u32 velocity_writes;
    MovieVec3 linear_velocity;
    MovieVec3 angular_velocity;
    char events[256];
} Entity;

static void set_pos(void *u, MovieVec3 p) {
    ((Entity *)u)->pos = p;
    ((Entity *)u)->pos_writes++;
}
static void set_rot(void *u, MovieQuat q) {
    ((Entity *)u)->rot = q;
    ((Entity *)u)->rot_writes++;
}
static void set_scale(void *u, MovieVec3 s) {
    ((Entity *)u)->scale = s;
    ((Entity *)u)->scale_writes++;
}
static void set_hidden(void *u, bool h) {
    ((Entity *)u)->hidden = h;
    ((Entity *)u)->hide_writes++;
}
static void on_event(void *u, const MovieKey *key) {
    Entity *e = (Entity *)u;
    strncat(e->events, key->u.event.event, sizeof(e->events) - strlen(e->events) - 2u);
    strcat(e->events, ";");
}
static void get_tm(void *u, MovieVec3 *p, MovieQuat *q, MovieVec3 *s) {
    *p = ((Entity *)u)->pos;
    *q = ((Entity *)u)->rot;
    *s = ((Entity *)u)->scale;
}

static void node_start(MovieEntityNode *node, Entity *e) {
    MovieEntityNodeHooks hooks = {e, set_pos, set_rot, set_scale, set_hidden, on_event, get_tm,
                                  NULL, NULL};
    memset(e, 0, sizeof(*e));
    e->rot.w = 1.0f;
    e->scale.x = e->scale.y = e->scale.z = 1.0f;
    movie_entity_node_init(node, &hooks);
}

/* Two position keys on x (0 -> 4 over 0..2) and one on z. The y sub-track has
 * no keys and gives 0. Each animate writes only what changed: the second
 * call at the same time writes nothing. At time 1 x is the Bezier track
 * value: the first key's insert tangent is the reference arbitrary dd.x = 1,
 * the second's is 2/3, so the x curve is 0, 1, 4/3, 2 and y is 0, 0, 4, 4;
 * x(u) = 1 at u = 0.43016, y = 1.58368 (the Newton search stops within 0.001
 * of the time, y within 0.01). */
TEST(position_track_moves_the_entity_only_when_it_changes) {
    static MovieEntityNode node;
    Entity e;
    node_start(&node, &e);
    node.tracks.has_position = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 2.0f, 4.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[2], 0.0f, 3.0f, false));
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_FLOAT_EQ(e.pos.x, 1.58368f, 0.01f);
    ASSERT_FLOAT_EQ(e.pos.y, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(e.pos.z, 3.0f, 0.0);
    ASSERT_EQ(e.pos_writes, 1u);
    ASSERT_EQ(e.rot_writes, 0u);
    ASSERT_EQ(e.scale_writes, 0u);
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_EQ(e.pos_writes, 1u);
    /* Only the position changed: rotation and scale are not written even
     * though the node passes all three on together in the reference. */
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[2], 0.0f, 5.0f, false));
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_EQ(e.pos_writes, 2u);
    ASSERT_FLOAT_EQ(e.pos.z, 5.0f, 0.0);
    ASSERT_EQ(e.rot_writes, 0u);
    ASSERT_EQ(e.scale_writes, 0u);
    /* Someone else moved the entity: the node puts it back. */
    e.pos.x = 99.0f;
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_EQ(e.pos_writes, 3u);
    ASSERT_FLOAT_EQ(e.pos.x, 1.58368f, 0.01f);
}

/* Rotation sub-tracks are Euler degrees through Quat::SetRotationXYZ: z 90
 * gives (cos 45, 0, 0, sin 45). x 90 and y 90 together give w = 0.5,
 * (0.5, 0.5, -0.5) by the reference formula. */
TEST(rotation_track_is_euler_degrees) {
    static MovieEntityNode node;
    Entity e;
    node_start(&node, &e);
    node.tracks.has_rotation = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.rotation[2], 0.0f, 90.0f, false));
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_EQ(e.rot_writes, 1u);
    ASSERT_FLOAT_EQ(e.rot.w, 0.70710678f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.z, 0.70710678f, 1e-6);
    node_start(&node, &e);
    node.tracks.has_rotation = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.rotation[0], 0.0f, 90.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.rotation[1], 0.0f, 90.0f, false));
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_FLOAT_EQ(e.rot.w, 0.5f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.x, 0.5f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.y, 0.5f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.z, -0.5f, 1e-6);
    /* Three non-zero angles (30, 40, 50) exercise every term of the
     * reference formula: (0.86004217, 0.08080469, 0.40219849, 0.30337177). */
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(movie_float_track_set_value(&node.tracks.rotation[i], 0.0f,
                                                30.0f + 10.0f * (f32)i, false));
    }
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_FLOAT_EQ(e.rot.w, 0.86004217f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.x, 0.08080469f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.y, 0.40219849f, 1e-6);
    ASSERT_FLOAT_EQ(e.rot.z, 0.30337177f, 1e-6);
    ASSERT_EQ(e.rot_writes, 2u);
    /* The entity holding -q is the same rotation: no write. */
    e.rot.w = -e.rot.w;
    e.rot.x = -e.rot.x;
    e.rot.y = -e.rot.y;
    e.rot.z = -e.rot.z;
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_EQ(e.rot_writes, 2u);
}

/* A scale below 0.01 on any axis is ignored (the reference warning). */
TEST(scale_below_the_minimum_is_ignored) {
    static MovieEntityNode node;
    Entity e;
    node_start(&node, &e);
    node.tracks.has_scale = true;
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(movie_float_track_set_value(&node.tracks.scale[i], 0.0f, 2.0f, false));
    }
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_EQ(e.scale_writes, 1u);
    ASSERT_FLOAT_EQ(e.scale.y, 2.0f, 0.0);
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.scale[1], 0.0f, 0.005f, false));
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_EQ(e.scale_writes, 1u);
    ASSERT_FLOAT_EQ(e.scale.y, 2.0f, 0.0);
}

/* Events fire when the active key changes or the time sits exactly on the
 * key; not while resetting. Visibility hides the entity; skipped while
 * resetting. */
TEST(events_and_visibility) {
    static MovieEntityNode node;
    Entity e;
    MovieKey key;
    node_start(&node, &e);
    node.tracks.has_events = true;
    node.tracks.has_visible = true;
    memset(&key, 0, sizeof(key));
    key.time = 1.0f;
    strcpy(key.u.event.event, "open");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    key.time = 2.0f;
    strcpy(key.u.event.event, "close");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 1);
    memset(&key, 0, sizeof(key));
    key.time = 1.5f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.visible, &key), 0);
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(e.events, "");
    ASSERT_FALSE(e.hidden);
    ASSERT_EQ(e.hide_writes, 1u);
    movie_entity_node_animate(&node, 1.0f, false);
    movie_entity_node_animate(&node, 1.0f, false);
    movie_entity_node_animate(&node, 1.2f, false);
    ASSERT_STR_EQ(e.events, "open;open;");
    movie_entity_node_animate(&node, 1.6f, false);
    ASSERT_TRUE(e.hidden);
    movie_entity_node_animate(&node, 2.5f, true);
    ASSERT_STR_EQ(e.events, "open;open;");
    ASSERT_EQ(e.hide_writes, 5u);
    movie_entity_node_animate(&node, 2.5f, false);
    ASSERT_STR_EQ(e.events, "open;open;close;");
    movie_entity_node_reset(&node);
    movie_entity_node_animate(&node, 2.6f, false);
    ASSERT_STR_EQ(e.events, "open;open;close;close;");
}

/* No tracks with keys: nothing is written. */
TEST(empty_node_writes_nothing) {
    static MovieEntityNode node;
    Entity e;
    node_start(&node, &e);
    node.tracks.has_position = true;
    node.tracks.has_visible = true;
    movie_entity_node_animate(&node, 3.0f, false);
    ASSERT_EQ(e.pos_writes + e.rot_writes + e.scale_writes + e.hide_writes, 0u);
    movie_entity_node_animate(NULL, 0.0f, false);
    movie_entity_node_animate(&node, NAN, false);
    ASSERT_EQ(e.pos_writes, 0u);
}

/* The Noise track (APARAM_NOISE, four sub-tracks: position amplitude and
 * frequency, rotation amplitude and frequency) adds Perlin noise
 * (Noise1D(time * freq + (15, 55.1, 101.2) * freq) * amp) to the node's
 * last position each frame, and to its last rotation's XYZ angles in
 * degrees; the result accumulates because the node keeps what it wrote.
 * Values from the Python port of the reference noise (seed 5489). */
TEST(the_noise_track_shakes_position_and_rotation) {
    static MovieEntityNode node;
    static MovieNoise noise;
    Entity e;
    static const f32 pos[2][3] = {{0.82625729f, 1.96311259f, 3.03065085f},
                                  {0.82625729f, 1.90093637f, 3.06137800f}};
    static const f32 rot[2][4] = {{0.99986142f, 0.00559539f, 0.00256043f, -0.01546844f},
                                  {0.99947758f, 0.00612608f, 0.00523407f, -0.03129917f}};
    static const f32 times[2] = {0.25f, 0.5f};
    movie_noise_init(&noise, 5489u);
    node_start(&node, &e);
    node.noise = &noise;
    node.pos = (MovieVec3){1.0f, 2.0f, 3.0f};
    e.pos = node.pos;
    node.tracks.has_noise = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[0], 0.0f, 0.5f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[1], 0.0f, 2.0f, false));
    for (u32 i = 0u; i < 2u; ++i) {
        movie_entity_node_animate(&node, times[i], false);
        ASSERT_FLOAT_EQ(e.pos.x, pos[i][0], 1e-5);
        ASSERT_FLOAT_EQ(e.pos.y, pos[i][1], 1e-5);
        ASSERT_FLOAT_EQ(e.pos.z, pos[i][2], 1e-5);
    }
    ASSERT_EQ(e.rot_writes, 0u);
    node_start(&node, &e);
    node.noise = &noise;
    node.tracks.has_noise = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[2], 0.0f, 10.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[3], 0.0f, 1.0f, false));
    for (u32 i = 0u; i < 2u; ++i) {
        movie_entity_node_animate(&node, times[i], false);
        ASSERT_FLOAT_EQ(e.rot.w, rot[i][0], 2e-6);
        ASSERT_FLOAT_EQ(e.rot.x, rot[i][1], 2e-6);
        ASSERT_FLOAT_EQ(e.rot.y, rot[i][2], 2e-6);
        ASSERT_FLOAT_EQ(e.rot.z, rot[i][3], 2e-6);
    }
    ASSERT_EQ(e.pos_writes, 0u);
}

/* A Noise track with no keys is skipped like every empty track (the
 * reference checks GetNumKeys first); amplitudes of 0 add nothing; without
 * the noise generator nothing is added either. */
TEST(noise_needs_keys_an_amplitude_and_the_generator) {
    static MovieEntityNode node;
    static MovieNoise noise;
    Entity e;
    movie_noise_init(&noise, 5489u);
    node_start(&node, &e);
    node.noise = &noise;
    node.tracks.has_noise = true;
    /* defaults only (no keys): amplitude 1, frequency 2 would move the
     * entity, but a track without keys is skipped */
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[0], 0.0f, 1.0f, true));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[1], 0.0f, 2.0f, true));
    movie_entity_node_animate(&node, 0.25f, false);
    ASSERT_EQ(e.pos_writes, 0u);
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[1], 0.0f, 2.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[0], 0.0f, 0.0f, false));
    movie_entity_node_animate(&node, 0.25f, false);
    ASSERT_EQ(e.pos_writes, 0u);
    ASSERT_EQ(e.rot_writes, 0u);
    node_start(&node, &e);
    node.tracks.has_noise = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.noise[1], 0.0f, 2.0f, false));
    movie_entity_node_animate(&node, 0.25f, false);
    ASSERT_EQ(e.pos_writes, 0u);
}

/* ---- the LookAt track (APARAM_LOOKAT, CAnimEntityNode::AnimateLookAt) ---- */

typedef struct Looker {
    char log[512];
} Looker;

static u32 look_find(void *user, const char *name) {
    (void)user;
    if (strcmp(name, "target") == 0) return 7u;
    if (strcmp(name, "other") == 0) return 8u;
    return 0u;
}

static void look_at(void *user, u32 target, bool allow_additional, const f32 blends[5]) {
    Looker *l = (Looker *)user;
    char line[96];
    if (target == 0u) {
        snprintf(line, sizeof(line), "off;");
    } else {
        snprintf(line, sizeof(line), "%u %d %g/%g;", (unsigned)target, allow_additional ? 1 : 0,
                 (double)blends[3], (double)blends[4]);
    }
    strncat(l->log, line, sizeof(l->log) - strlen(l->log) - 1u);
}

static MovieKey look_key(f32 time, const char *name, bool relative, i32 bone_set) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.look_at.selection, sizeof(key.u.look_at.selection), "%s", name);
    key.u.look_at.allow_additional_transforms = relative;
    key.u.look_at.bone_set = bone_set;
    return key;
}

/* Each frame (not while resetting) the active key's target is looked up by
 * name and the look IK is set on it with the key's bone set blends (eyes 0,
 * head+eyes 0.6 on the last, spine+head+eyes 0.04 0.06 0.08 0.15 0.6) and
 * "additional transforms"; before the first key, or with a target that does
 * not exist, the look IK is switched off. */
TEST(the_look_at_track_aims_the_look_ik) {
    static MovieEntityNode node;
    Entity e;
    Looker l;
    MovieKey key;
    memset(&l, 0, sizeof(l));
    node_start(&node, &e);
    node.look_at_hooks.user = &l;
    node.look_at_hooks.find_entity = look_find;
    node.look_at_hooks.look_at = look_at;
    node.tracks.has_look_at = true;
    key = look_key(0.5f, "target", false, MOVIE_LOOK_AT_HEAD_EYES);
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 0);
    key = look_key(1.0f, "other", true, MOVIE_LOOK_AT_SPINE_HEAD_EYES);
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 1);
    key = look_key(1.5f, "nobody", false, MOVIE_LOOK_AT_EYES);
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 2);
    movie_entity_node_animate(&node, 0.25f, false);
    movie_entity_node_animate(&node, 0.5f, false);
    movie_entity_node_animate(&node, 0.75f, false);
    movie_entity_node_animate(&node, 1.0f, false);
    movie_entity_node_animate(&node, 1.5f, false);
    movie_entity_node_animate(&node, 1.5f, true);
    ASSERT_STR_EQ(l.log, "off;7 0 0/0.6;7 0 0/0.6;8 1 0.15/0.6;off;");
    ASSERT_EQ(node.look_at_entity, 0u);
    ASSERT_EQ(node.look_at_bone_set, MOVIE_LOOK_AT_EYES);
}

/* The target is looked up again only when the key's name changes, or when
 * the last lookup found nothing for a non-empty name (the reference
 * condition m_lookAtTarget[0] && !m_lookAtEntityId). Reset and Activate
 * forget the target. An empty track is skipped (no keys). */
TEST(look_at_lookups_and_reset) {
    static MovieEntityNode node;
    Entity e;
    Looker l;
    MovieKey key;
    memset(&l, 0, sizeof(l));
    node_start(&node, &e);
    node.look_at_hooks.user = &l;
    node.look_at_hooks.find_entity = look_find;
    node.look_at_hooks.look_at = look_at;
    node.tracks.has_look_at = true;
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_STR_EQ(l.log, "");
    key = look_key(0.0f, "target", false, 99);
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 0);
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_EQ(node.look_at_entity, 7u);
    /* the lookup is cached: rename the target in the host, the node keeps 7 */
    node.look_at_hooks.find_entity = NULL;
    movie_entity_node_animate(&node, 0.1f, false);
    ASSERT_EQ(node.look_at_entity, 7u);
    movie_entity_node_reset(&node);
    ASSERT_EQ(node.look_at_entity, 0u);
    ASSERT_STR_EQ(node.look_at_target, "");
    ASSERT_EQ(node.look_at_bone_set, MOVIE_LOOK_AT_HEAD_EYES);
    ASSERT_TRUE(node.look_at_allow_additional);
    movie_entity_node_animate(&node, 0.1f, false);
    ASSERT_EQ(node.look_at_entity, 0u);
    /* an unknown bone set uses the head+eyes blends */
    node.look_at_hooks.find_entity = look_find;
    movie_entity_node_reset(&node);
    l.log[0] = '\0';
    movie_entity_node_animate(&node, 0.1f, false);
    ASSERT_STR_EQ(l.log, "7 0 0/0.6;");
    node.look_at_entity = 3u;
    movie_entity_node_activate(&node);
    ASSERT_EQ(node.look_at_entity, 0u);
}

static bool g_target_exists;
static u32 late_find(void *user, const char *name) {
    (void)user;
    return g_target_exists && strcmp(name, "target") == 0 ? 7u : 0u;
}

/* A target that was not found is looked up again every frame until it
 * exists (the reference retries while m_lookAtTarget is set and
 * m_lookAtEntityId is 0). Leaving the keys (before the first one) clears
 * the remembered name, so coming back looks the target up again. */
TEST(look_at_retries_a_missing_target) {
    static MovieEntityNode node;
    Entity e;
    Looker l;
    MovieKey key;
    memset(&l, 0, sizeof(l));
    node_start(&node, &e);
    node.look_at_hooks.user = &l;
    node.look_at_hooks.find_entity = late_find;
    node.look_at_hooks.look_at = look_at;
    node.tracks.has_look_at = true;
    key = look_key(0.5f, "target", false, MOVIE_LOOK_AT_HEAD_EYES);
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 0);
    g_target_exists = false;
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_EQ(node.look_at_entity, 0u);
    g_target_exists = true;
    movie_entity_node_animate(&node, 0.6f, false);
    ASSERT_EQ(node.look_at_entity, 7u);
    /* back before the key: the name is forgotten */
    movie_entity_node_animate(&node, 0.0f, false);
    ASSERT_STR_EQ(node.look_at_target, "");
    ASSERT_EQ(node.look_at_entity, 0u);
}

/* ---- the Sound track (APARAM_SOUND1, CAnimEntityNode::ApplySoundKey) ---- */

typedef struct Speaker {
    char log[1024];
    u32 next;
    i32 length_ms;
} Speaker;

static void spk(Speaker *s, const char *line) {
    strncat(s->log, line, sizeof(s->log) - strlen(s->log) - 1u);
}

static u32 snd_create(void *user, const MovieKey *key, i32 *out_length_ms) {
    Speaker *s = (Speaker *)user;
    char line[192];
    if (strcmp(key->u.sound.filename, "missing.wav") == 0) {
        spk(s, "fail;");
        return 0u;
    }
    *out_length_ms = s->length_ms;
    snprintf(line, sizeof(line), "new%u %s%s;", (unsigned)(s->next + 1u), key->u.sound.filename,
             key->u.sound.loop ? " loop" : "");
    spk(s, line);
    return ++s->next;
}

static void snd_stop(void *user, u32 sound) {
    char line[32];
    snprintf(line, sizeof(line), "stop%u;", (unsigned)sound);
    spk((Speaker *)user, line);
}

static void snd_start(void *user, u32 sound, const MovieKey *key, i32 offset_ms, bool play) {
    char line[128];
    snprintf(line, sizeof(line), "start%u v%g o%d%s;", (unsigned)sound, (double)key->u.sound.volume,
             (int)offset_ms, play ? " play" : "");
    spk((Speaker *)user, line);
}

static void snd_update(void *user, u32 sound) {
    char line[32];
    snprintf(line, sizeof(line), "upd%u;", (unsigned)sound);
    spk((Speaker *)user, line);
}

static MovieKey sound_key(f32 time, const char *file, bool loop, bool is_3d) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.sound.filename, sizeof(key.u.sound.filename), "%s", file);
    key.u.sound.volume = 1.0f;
    key.u.sound.pan = 127u;
    key.u.sound.loop = loop;
    key.u.sound.is_3d = is_3d;
    key.u.sound.lip_sync = true;
    return key;
}

static void sound_node(MovieEntityNode *node, Entity *e, Speaker *s) {
    node_start(node, e);
    memset(s, 0, sizeof(*s));
    s->length_ms = 990;
    node->sound_hooks.user = s;
    node->sound_hooks.create = snd_create;
    node->sound_hooks.stop = snd_stop;
    node->sound_hooks.start = snd_start;
    node->sound_hooks.update = snd_update;
    ASSERT_EQ(movie_entity_node_add_sound_track(node), 0);
}

/* A key starts its sound when it becomes active: the sound is created
 * from the key, the key's duration becomes (length + 10) / 1000, and it is
 * started and played. While the key holds a 3D sound is updated; past the
 * key's end a non-looping key is no longer active, which stops it. The
 * next key stops the previous sound and starts its own. */
TEST(the_sound_track_plays_and_stops_sounds) {
    static MovieEntityNode node;
    Entity e;
    Speaker s;
    MovieKey key;
    sound_node(&node, &e, &s);
    key = sound_key(0.5f, "door.wav", false, true);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    key = sound_key(3.0f, "bell.wav", false, false);
    key.u.sound.volume = 0.5f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 1);
    movie_entity_node_animate(&node, 0.25f, false);
    ASSERT_STR_EQ(s.log, "");
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(s.log, "new1 door.wav;start1 v1 o-1 play;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.sounds[0], 0)->u.sound.duration, 1.0f, 1e-6);
    s.log[0] = '\0';
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_STR_EQ(s.log, "upd1;");
    s.log[0] = '\0';
    movie_entity_node_animate(&node, 1.75f, false);
    ASSERT_STR_EQ(s.log, "stop1;");
    s.log[0] = '\0';
    movie_entity_node_animate(&node, 2.0f, false);
    ASSERT_STR_EQ(s.log, "");
    /* 2D: no update while it holds */
    movie_entity_node_animate(&node, 3.0f, false);
    movie_entity_node_animate(&node, 3.25f, false);
    ASSERT_STR_EQ(s.log, "new2 bell.wav;start2 v0.5 o-1 play;");
}

/* Entering a key late starts the sound at the offset (milliseconds) when
 * that is above 30 and inside the sound; a non-looping key entered past
 * its sound's length is not played (the reference creates it first, so it
 * is created and then left). A looping key stays active past its length. */
TEST(sound_offsets_loops_and_late_starts) {
    static MovieEntityNode node;
    Entity e;
    Speaker s;
    MovieKey key;
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "loop.wav", true, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(s.log, "new1 loop.wav loop;start1 v1 o500 play;");
    s.log[0] = '\0';
    movie_entity_node_animate(&node, 5.0f, false);
    ASSERT_STR_EQ(s.log, "");
    /* a non-looping key whose duration is not known yet (0) is no longer
     * active right after its time: entering it 20 ms late starts nothing
     * (the reference test key.time + fDuration < ec.time); with a saved
     * duration the 20 ms offset is under the 30 ms threshold: no seek */
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "a.wav", false, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 0.02f, false);
    ASSERT_STR_EQ(s.log, "");
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "a.wav", false, false);
    key.u.sound.duration = 1.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 0.02f, false);
    ASSERT_STR_EQ(s.log, "new1 a.wav;start1 v1 o-1 play;");
    /* entering a key with a known length past its end: it is not active
     * (time + duration < now) and nothing starts */
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "b.wav", false, false);
    key.u.sound.duration = 0.5f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 0.75f, false);
    ASSERT_STR_EQ(s.log, "");
    /* entered inside the stored duration but past the real length (the
     * duration is only updated once the sound is created) */
    sound_node(&node, &e, &s);
    s.length_ms = 200;
    key = sound_key(0.0f, "c.wav", false, false);
    key.u.sound.duration = 5.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_STR_EQ(s.log, "new1 c.wav;start1 v1 o-1;");
}

/* An empty file name is a key that only stops the previous sound; a sound
 * that cannot be created starts nothing; a single frame (a seek) applies
 * the key again, which for the same key changes nothing; Reset stops the
 * sounds and forgets the keys, resetting skips the track. */
TEST(sound_stop_keys_failures_and_reset) {
    static MovieEntityNode node;
    Entity e;
    Speaker s;
    MovieKey key;
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "hum.wav", true, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    key = sound_key(1.0f, "", false, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 1);
    key = sound_key(2.0f, "missing.wav", false, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 2);
    movie_entity_node_animate(&node, 0.0f, false);
    movie_entity_node_animate_frame(&node, 0.5f, 0.0f, true, false);
    movie_entity_node_animate(&node, 1.0f, false);
    ASSERT_STR_EQ(s.log, "new1 hum.wav loop;start1 v1 o-1 play;stop1;");
    s.log[0] = '\0';
    movie_entity_node_animate(&node, 2.0f, false);
    ASSERT_STR_EQ(s.log, "fail;");
    s.log[0] = '\0';
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "hum.wav", true, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 0.0f, false);
    movie_entity_node_animate(&node, 0.5f, true);
    movie_entity_node_reset(&node);
    ASSERT_STR_EQ(s.log, "new1 hum.wav loop;start1 v1 o-1 play;stop1;");
    ASSERT_EQ(node.sounds[0].last_key, -1);
    ASSERT_EQ(node.sounds[0].sound, 0u);
    /* after the reset the same key starts again */
    s.log[0] = '\0';
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(s.log, "new2 hum.wav loop;start2 v1 o500 play;");
    for (u32 i = 1u; i < MOVIE_ENTITY_SOUND_TRACKS; ++i) {
        ASSERT_EQ(movie_entity_node_add_sound_track(&node), (i32)i);
    }
    ASSERT_EQ(movie_entity_node_add_sound_track(&node), -1);
}

/* A single frame (a seek, the stop's last frame) goes through
 * ApplySoundKey instead of the per-frame update, so a held 3D sound is not
 * updated on it (the same key returns early). Resetting skips the Sound
 * tracks entirely: a new key is not started and the last key is kept. */
TEST(sound_single_frames_and_resetting) {
    static MovieEntityNode node;
    Entity e;
    Speaker s;
    MovieKey key;
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "a.wav", true, true);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    key = sound_key(1.0f, "b.wav", true, true);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 1);
    movie_entity_node_animate_frame(&node, 0.0f, 0.0f, false, false);
    s.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 0.5f, 0.0f, false, false);
    ASSERT_STR_EQ(s.log, "upd1;");
    s.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 0.75f, 0.0f, true, false);
    ASSERT_STR_EQ(s.log, "");
    movie_entity_node_animate_frame(&node, 1.5f, 0.0f, false, true);
    ASSERT_STR_EQ(s.log, "");
    ASSERT_EQ(node.sounds[0].last_key, 0);
    movie_entity_node_animate_frame(&node, 1.5f, 0.0f, false, false);
    ASSERT_STR_EQ(s.log, "stop1;new2 b.wav loop;start2 v1 o500 play;");
}

/* A looping key entered very late: the offset in milliseconds is past
 * what an i32 holds and saturates instead of overflowing the conversion,
 * so the sound plays from its start. */
TEST(sound_offset_far_past_a_looping_key_saturates) {
    static MovieEntityNode node;
    Entity e;
    Speaker s;
    MovieKey key;
    sound_node(&node, &e, &s);
    key = sound_key(0.0f, "loop.wav", true, false);
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_entity_node_animate(&node, 3.0e6f, false);
    ASSERT_STR_EQ(s.log, "new1 loop.wav loop;start1 v1 o-1 play;");
}

/* ---- the Expression track (APARAM_EXPRESSION1, AnimateExpressionTrack) ---- */

static char g_morphs[1024];
static void on_morph(void *user, const MovieKey *key, f32 start_time) {
    char line[256];
    (void)user;
    snprintf(line, sizeof(line), "%s a%g i%g h%g o%g @%g;", key->u.expression.name,
             (double)key->u.expression.amplitude, (double)key->u.expression.blend_in,
             (double)key->u.expression.hold, (double)key->u.expression.blend_out,
             (double)start_time);
    strncat(g_morphs, line, sizeof(g_morphs) - strlen(g_morphs) - 1u);
}

static MovieKey expr_key(f32 time, const char *name, f32 in, f32 hold, f32 out) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.expression.name, sizeof(key.u.expression.name), "%s", name);
    key.u.expression.amplitude = 1.0f;
    key.u.expression.blend_in = in;
    key.u.expression.hold = hold;
    key.u.expression.blend_out = out;
    return key;
}

/* Every key is visited each frame (expressions overlap): a key whose span
 * (blend in + hold + blend out) covers the time restarts its morph target
 * at the offset (time - key time) with speed 0, so the sequence drives it;
 * a key not yet reached or already over is skipped; the first key with an
 * empty name ends the pass (the reference returns there). Not while
 * resetting. */
TEST(the_expression_track_drives_overlapping_morphs) {
    static MovieEntityNode node;
    Entity e;
    MovieKey key;
    node_start(&node, &e);
    node.expression_hooks.morph = on_morph;
    ASSERT_EQ(movie_entity_node_add_expression_track(&node), 0);
    key = expr_key(0.0f, "smile", 0.5f, 1.0f, 0.5f);
    key.u.expression.amplitude = 0.75f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.expressions[0], &key), 0);
    key = expr_key(1.0f, "blink", 0.1f, 0.0f, 0.1f);
    ASSERT_EQ(movie_track_add_key(&node.tracks.expressions[0], &key), 1);
    key = expr_key(1.5f, "", 1.0f, 1.0f, 1.0f);
    ASSERT_EQ(movie_track_add_key(&node.tracks.expressions[0], &key), 2);
    key = expr_key(1.6f, "frown", 1.0f, 1.0f, 1.0f);
    ASSERT_EQ(movie_track_add_key(&node.tracks.expressions[0], &key), 3);
    g_morphs[0] = '\0';
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(g_morphs, "smile a0.75 i0.5 h1 o0.5 @0.5;");
    g_morphs[0] = '\0';
    movie_entity_node_animate(&node, 1.125f, false);
    ASSERT_STR_EQ(g_morphs, "smile a0.75 i0.5 h1 o0.5 @1.125;blink a1 i0.1 h0 o0.1 @0.125;");
    g_morphs[0] = '\0';
    /* 2: smile is over (2 >= 2), blink too; the empty key stops the pass
     * before frown */
    movie_entity_node_animate(&node, 2.0f, false);
    ASSERT_STR_EQ(g_morphs, "");
    movie_entity_node_animate(&node, 0.5f, true);
    ASSERT_STR_EQ(g_morphs, "");
    for (u32 i = 1u; i < MOVIE_ENTITY_EXPRESSION_TRACKS; ++i) {
        ASSERT_EQ(movie_entity_node_add_expression_track(&node), (i32)i);
    }
    ASSERT_EQ(movie_entity_node_add_expression_track(&node), -1);
}

/* ---- the Facial Sequence track (APARAM_FACE_SEQUENCE, AnimateFacialSequence) ---- */

typedef struct Face {
    char log[512];
    char playing[64];
} Face;

static bool face_load(void *user, const char *name, f32 *out_length) {
    (void)user;
    if (strcmp(name, "talk") == 0) *out_length = 2.0f;
    else if (strcmp(name, "nod") == 0) *out_length = 0.5f;
    else return false;
    return true;
}

static bool face_is_playing(void *user, const char *name) {
    return strcmp(((Face *)user)->playing, name) == 0;
}

static void face_play(void *user, const char *name) {
    Face *f = (Face *)user;
    snprintf(f->playing, sizeof(f->playing), "%s", name);
    strncat(f->log, "play;", sizeof(f->log) - strlen(f->log) - 1u);
}

static void face_seek(void *user, f32 t) {
    Face *f = (Face *)user;
    char line[32];
    snprintf(line, sizeof(line), "seek%g;", (double)t);
    strncat(f->log, line, sizeof(f->log) - strlen(f->log) - 1u);
}

static void face_stop(void *user) {
    Face *f = (Face *)user;
    f->playing[0] = '\0';
    strncat(f->log, "stop;", sizeof(f->log) - strlen(f->log) - 1u);
}

static MovieKey face_key(f32 time, const char *name) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.select.selection, sizeof(key.u.select.selection), "%s", name);
    return key;
}

/* The active key's facial sequence plays paused on the track view layer
 * and is sought to time - key time while that is within its length (the
 * key's duration becomes the length); past the end it is stopped. A key
 * whose sequence cannot be loaded, or no active key, leaves the face
 * alone. Not while resetting. */
TEST(the_facial_sequence_track_seeks_the_sequence) {
    static MovieEntityNode node;
    Entity e;
    Face f;
    MovieKey key;
    memset(&f, 0, sizeof(f));
    node_start(&node, &e);
    node.face_hooks.user = &f;
    node.face_hooks.load = face_load;
    node.face_hooks.is_playing = face_is_playing;
    node.face_hooks.play_paused = face_play;
    node.face_hooks.seek = face_seek;
    node.face_hooks.stop = face_stop;
    node.tracks.has_face = true;
    key = face_key(1.0f, "talk");
    ASSERT_EQ(movie_track_add_key(&node.tracks.face, &key), 0);
    key = face_key(4.0f, "nobody");
    ASSERT_EQ(movie_track_add_key(&node.tracks.face, &key), 1);
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(f.log, "");
    movie_entity_node_animate(&node, 1.5f, false);
    ASSERT_STR_EQ(f.log, "play;seek0.5;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.face, 0)->u.select.duration, 2.0f, 0.0);
    movie_entity_node_animate(&node, 3.0f, false);
    ASSERT_STR_EQ(f.log, "play;seek0.5;seek2;");
    movie_entity_node_animate(&node, 3.5f, false);
    ASSERT_STR_EQ(f.log, "play;seek0.5;seek2;stop;");
    movie_entity_node_animate(&node, 3.75f, false);
    ASSERT_STR_EQ(f.log, "play;seek0.5;seek2;stop;");
    movie_entity_node_animate(&node, 4.0f, false);
    movie_entity_node_animate(&node, 1.5f, true);
    ASSERT_STR_EQ(f.log, "play;seek0.5;seek2;stop;");
}

/* Reset stops the Track View face sequence (ReleaseAllAnims ->
 * ReleaseAllFacialSequences) and Activate gives every key the length of its
 * sequence (PrepareAnimations, which needs the animation set). */
static bool anim_duration(void *user, const char *name, f32 *out);

TEST(reset_stops_and_activate_prepares_the_facial_sequence) {
    static MovieEntityNode node;
    Entity e;
    Face f;
    MovieKey key;
    memset(&f, 0, sizeof(f));
    node_start(&node, &e);
    node.face_hooks.user = &f;
    node.face_hooks.load = face_load;
    node.face_hooks.is_playing = face_is_playing;
    node.face_hooks.play_paused = face_play;
    node.face_hooks.seek = face_seek;
    node.face_hooks.stop = face_stop;
    node.tracks.has_face = true;
    key = face_key(1.0f, "talk");
    ASSERT_EQ(movie_track_add_key(&node.tracks.face, &key), 0);
    key = face_key(4.0f, "nod");
    ASSERT_EQ(movie_track_add_key(&node.tracks.face, &key), 1);
    key = face_key(6.0f, "nobody");
    key.u.select.duration = 7.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.face, &key), 2);
    movie_entity_node_activate(&node);
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.face, 0)->u.select.duration, 0.0f, 0.0);
    node.character_hooks.duration = anim_duration;
    movie_entity_node_activate(&node);
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.face, 0)->u.select.duration, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.face, 1)->u.select.duration, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.face, 2)->u.select.duration, 7.0f, 0.0);
    movie_entity_node_reset(&node);
    ASSERT_STR_EQ(f.log, "stop;");
}

/* ---- the character animation track (APARAM_CHARACTER1, AnimateCharacterTrack) ---- */

typedef struct Character {
    char log[1024];
    bool driven_motion;
} Character;

static void character_log(Character *c, const char *line) {
    strncat(c->log, line, sizeof(c->log) - strlen(c->log) - 1u);
}

static bool anim_driven_motion(void *user) { return ((Character *)user)->driven_motion; }

static void anim_start(void *user, const MovieKey *key, i32 layer) {
    char line[128];
    snprintf(line, sizeof(line), "start %s %d b%g%s%s;", key->u.character.animation, layer,
             (double)key->u.character.blend_time, key->u.character.loop ? " loop" : "",
             key->u.character.in_place ? " inplace" : "");
    character_log((Character *)user, line);
}

static bool anim_duration(void *user, const char *name, f32 *out) {
    (void)user;
    if (strcmp(name, "walk") == 0) *out = 2.0f;
    else if (strcmp(name, "run") == 0) *out = 1.0f;
    else if (strcmp(name, "talk") == 0) *out = 3.0f;
    else return false;
    return true;
}

static void anim_seek(void *user, i32 layer, f32 normalized, bool manual) {
    char line[64];
    snprintf(line, sizeof(line), "seek%d:%g%s;", layer, (double)normalized, manual ? "m" : "");
    character_log((Character *)user, line);
}

static void anim_stop(void *user, bool driven_motion) {
    character_log((Character *)user, driven_motion ? "stop1;" : "stop0;");
}

static void character_start(MovieEntityNode *node, Entity *e, Character *c) {
    memset(c, 0, sizeof(*c));
    node_start(node, e);
    node->character_hooks.user = c;
    node->character_hooks.driven_motion = anim_driven_motion;
    node->character_hooks.start = anim_start;
    node->character_hooks.duration = anim_duration;
    node->character_hooks.seek = anim_seek;
    node->character_hooks.stop = anim_stop;
}

static MovieKey character_key(f32 time, const char *animation) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    key.u.character.speed = 1.0f;
    key.u.character.blend_time = 0.25f;
    snprintf(key.u.character.animation, sizeof(key.u.character.animation), "%s", animation);
    return key;
}

/* A key whose length is still 0 does not start; Activate gives it the
 * animation's length. Entering the key starts the animation on the track's
 * layer, then every frame seeks it to (start + (time - key) * speed) /
 * length, manually only when dt > 0.0001; past the length it stops. Going
 * back in time or landing on the key time starts it again. Reset stops a
 * playing animation once; nothing happens while resetting. */
TEST(the_character_track_starts_seeks_and_stops_its_animation) {
    static MovieEntityNode node;
    Entity e;
    Character c;
    MovieKey key;
    character_start(&node, &e, &c);
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(1.0f, "walk");
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 1.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "");
    movie_entity_node_activate(&node);
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.characters[0], 0)->u.character.duration, 2.0f,
                    0.0);
    movie_entity_node_animate_frame(&node, 0.5f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "");
    movie_entity_node_animate_frame(&node, 1.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start walk 0 b0.25;seek0:0m;");
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 2.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 2.0f, 0.0f, false, false);
    ASSERT_STR_EQ(c.log, "seek0:0.5m;seek0:0.5;");
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 3.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 3.5f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "stop0;");
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 1.5f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start walk 0 b0.25;seek0:0.25m;");
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 1.5f, 0.1f, false, true);
    ASSERT_STR_EQ(c.log, "");
    movie_entity_node_reset(&node);
    movie_entity_node_reset(&node);
    ASSERT_STR_EQ(c.log, "stop0;");
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 1.5f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start walk 0 b0.25;seek0:0.25m;");
}

/* A looping key wraps its time by the length and never ends; speed and
 * start offset scale and shift it; the driven motion seen before the first
 * animation is put back when the last one stops. Every start counts one
 * playing animation but a layer only uncounts once (the reference
 * m_nPlayingAnimations), so after a second key on the same layer the
 * animation is only stopped by Reset. An unknown animation keeps its key
 * length; an empty name starts nothing. Only the first three character
 * tracks are animated, each on its own layer. */
TEST(character_keys_loop_count_and_use_their_layers) {
    static MovieEntityNode node;
    Entity e;
    Character c;
    MovieKey key;
    character_start(&node, &e, &c);
    c.driven_motion = true;
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "run");
    key.u.character.loop = true;
    key.u.character.in_place = true;
    key.u.character.speed = 2.0f;
    key.u.character.start_time = 0.5f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 1.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start run 0 b0.25 loop inplace;seek0:0.5m;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.characters[0], 0)->u.character.duration, 1.0f,
                    0.0);
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 50.125f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "seek0:0.75m;");
    c.log[0] = '\0';
    movie_entity_node_reset(&node);
    ASSERT_STR_EQ(c.log, "stop1;");

    character_start(&node, &e, &c);
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "run");
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    key = character_key(0.5f, "walk");
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 1);
    movie_entity_node_activate(&node);
    movie_entity_node_animate_frame(&node, 0.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 0.5f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 3.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start run 0 b0.25;seek0:0m;start walk 0 b0.25;seek0:0m;");
    c.log[0] = '\0';
    movie_entity_node_reset(&node);
    ASSERT_STR_EQ(c.log, "stop0;");

    character_start(&node, &e, &c);
    for (i32 i = 0; i < 4; ++i) {
        static const char *const names[4] = {"nope", "", "talk", "walk"};
        ASSERT_EQ(movie_entity_node_add_character_track(&node), i);
        key = character_key(0.0f, names[i]);
        key.u.character.duration = 4.0f;
        ASSERT_EQ(movie_track_add_key(&node.tracks.characters[i], &key), 0);
    }
    ASSERT_EQ(movie_entity_node_add_character_track(&node), -1);
    movie_entity_node_animate_frame(&node, 1.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start nope 0 b0.25;seek0:0.25m;seek1:0.25m;start talk 2 b0.25;seek2:0.333333m;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.characters[0], 0)->u.character.duration, 4.0f,
                    0.0);
    ASSERT_FLOAT_EQ(movie_track_key(&node.tracks.characters[3], 0)->u.character.duration, 4.0f,
                    0.0);
}

/* Starting is gated by the same scaled time as seeking: a start offset at
 * or past a non-looping animation's length starts nothing, and neither does
 * a backwards jump whose scaled time is past it. Landing exactly on the key
 * time starts the active key again. A zero-length loop starts but is never
 * sought. A normal last stop restores the driven motion seen at the first
 * start, not just Reset's stop. */
TEST(character_start_gates_retrigger_and_restore_driven_motion) {
    static MovieEntityNode node;
    Entity e;
    Character c;
    MovieKey key;
    character_start(&node, &e, &c);
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(1.0f, "walk");
    key.u.character.duration = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 1.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 1.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start walk 0 b0.25;seek0:0m;start walk 0 b0.25;seek0:0m;");

    character_start(&node, &e, &c);
    c.driven_motion = true;
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "walk");
    key.u.character.duration = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 0.0f, 0.1f, false, false);
    c.log[0] = '\0';
    movie_entity_node_animate_frame(&node, 2.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "stop1;");

    character_start(&node, &e, &c);
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "run");
    key.u.character.duration = 1.0f;
    key.u.character.start_time = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 0.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "");

    character_start(&node, &e, &c);
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "run");
    key.u.character.duration = 1.0f;
    key.u.character.speed = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 2.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 0.75f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "");

    character_start(&node, &e, &c);
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "nope");
    key.u.character.loop = true;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_entity_node_animate_frame(&node, 0.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start nope 0 b0.25 loop;stop0;");
}

/* The driven motion is read again at each first start: after a stop that
 * restored it, a later first start with it off restores off. */
TEST(character_first_start_reads_the_driven_motion_again) {
    static MovieEntityNode node;
    Entity e;
    Character c;
    MovieKey key;
    character_start(&node, &e, &c);
    c.driven_motion = true;
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    key = character_key(0.0f, "walk");
    key.u.character.duration = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    key = character_key(4.0f, "walk");
    key.u.character.duration = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 1);
    movie_entity_node_animate_frame(&node, 0.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 3.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start walk 0 b0.25;seek0:0m;stop1;");
    c.log[0] = '\0';
    c.driven_motion = false;
    movie_entity_node_animate_frame(&node, 4.0f, 0.1f, false, false);
    movie_entity_node_animate_frame(&node, 7.0f, 0.1f, false, false);
    ASSERT_STR_EQ(c.log, "start walk 0 b0.25;seek0:0m;stop0;");
}

/* StillUpdate is only another LookAt evaluation at the last animated time:
 * a target that has since appeared is found, without advancing time or
 * firing the node's other tracks. */
TEST(still_update_re_evaluates_only_look_at) {
    static MovieEntityNode node;
    Entity e;
    Looker l;
    MovieKey key;
    memset(&l, 0, sizeof(l));
    node_start(&node, &e);
    node.look_at_hooks.user = &l;
    node.look_at_hooks.find_entity = late_find;
    node.look_at_hooks.look_at = look_at;
    node.tracks.has_look_at = true;
    node.tracks.has_events = true;
    movie_entity_node_still_update(&node);
    ASSERT_STR_EQ(l.log, "");
    key = look_key(0.5f, "target", false, MOVIE_LOOK_AT_HEAD_EYES);
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 0);
    memset(&key, 0, sizeof(key));
    key.time = 0.5f;
    snprintf(key.u.event.event, sizeof(key.u.event.event), "fire");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    g_target_exists = false;
    movie_entity_node_animate(&node, 0.5f, false);
    ASSERT_STR_EQ(l.log, "off;");
    ASSERT_STR_EQ(e.events, "fire;");
    g_target_exists = true;
    movie_entity_node_still_update(&node);
    ASSERT_EQ(node.look_at_entity, 7u);
    ASSERT_STR_EQ(l.log, "off;7 0 0/0.6;");
    ASSERT_STR_EQ(e.events, "fire;");
    ASSERT_FLOAT_EQ(node.time, 0.5f, 0.0);
}

static void record_velocity(void *u, MovieVec3 linear, MovieVec3 angular) {
    Entity *e = (Entity *)u;
    e->velocity_writes++;
    e->linear_velocity = linear;
    e->angular_velocity = angular;
}

static bool entity_is_hidden(void *u) { return ((Entity *)u)->hidden; }

static MovieVec3 expected_angular_velocity(MovieQuat q, MovieQuat old, f32 dt) {
    MovieVec3 result;
    result.x = (-q.w * old.x + q.x * old.w - q.y * old.z + q.z * old.y) * (2.0f / dt);
    result.y = (-q.w * old.y + q.y * old.w - q.z * old.x + q.x * old.z) * (2.0f / dt);
    result.z = (-q.w * old.z + q.z * old.w - q.x * old.y + q.y * old.x) * (2.0f / dt);
    return result;
}

/* pe_action_set_velocity after an ordinary animation frame: linear and
 * angular deltas from the previous node transform, only under 0.1 seconds.
 * Zero and backwards time steps write zero; hidden entities, single frames
 * and resets are skipped. */
TEST(animation_writes_reference_physics_velocity) {
    static MovieEntityNode node;
    Entity e;
    MovieVec3 old_position;
    MovieQuat old_rotation;
    MovieVec3 expected;
    node_start(&node, &e);
    node.hooks.set_velocity = record_velocity;
    node.hooks.is_hidden = entity_is_hidden;
    node.tracks.has_position = true;
    node.tracks.has_rotation = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 2.0f, 4.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.rotation[2], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.rotation[2], 2.0f, 90.0f, false));
    movie_entity_node_animate_frame(&node, 1.0f, 1.0f, false, false);
    ASSERT_EQ(e.velocity_writes, 0u);
    node.time = 0.0f;
    movie_entity_node_animate_frame(&node, 0.1f, 0.1f, false, false);
    ASSERT_EQ(e.velocity_writes, 0u);
    node.time = 1.0f;
    old_position = node.pos;
    old_rotation = node.rotate;
    movie_entity_node_animate_frame(&node, 1.05f, 0.05f, false, false);
    ASSERT_EQ(e.velocity_writes, 1u);
    ASSERT_FLOAT_EQ(e.linear_velocity.x, (node.pos.x - old_position.x) / 0.05f, 1e-4);
    ASSERT_FLOAT_EQ(e.linear_velocity.y, 0.0f, 0.0);
    expected = expected_angular_velocity(node.rotate, old_rotation, 0.05f);
    ASSERT_FLOAT_EQ(e.angular_velocity.x, expected.x, 1e-4);
    ASSERT_FLOAT_EQ(e.angular_velocity.y, expected.y, 1e-4);
    ASSERT_FLOAT_EQ(e.angular_velocity.z, expected.z, 1e-4);
    e.hidden = true;
    movie_entity_node_animate_frame(&node, 1.10f, 0.05f, false, false);
    ASSERT_EQ(e.velocity_writes, 1u);
    e.hidden = false;
    movie_entity_node_animate_frame(&node, 1.10f, 0.05f, true, false);
    movie_entity_node_animate_frame(&node, 1.10f, 0.05f, false, true);
    movie_entity_node_animate_frame(&node, 1.20f, 0.10f, false, false);
    ASSERT_EQ(e.velocity_writes, 1u);
    movie_entity_node_animate_frame(&node, 1.15f, -0.05f, false, false);
    ASSERT_EQ(e.velocity_writes, 2u);
    ASSERT_FLOAT_EQ(e.linear_velocity.x, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(e.angular_velocity.z, 0.0f, 0.0);
    movie_entity_node_animate_frame(&node, 1.20f, 0.05f, false, false);
    ASSERT_EQ(e.velocity_writes, 3u);
    movie_entity_node_animate_frame(&node, 1.20f, 0.0f, false, false);
    ASSERT_EQ(e.velocity_writes, 4u);
    ASSERT_FLOAT_EQ(e.linear_velocity.x, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(e.angular_velocity.z, 0.0f, 0.0);
    node.hooks.is_hidden = NULL;
    node.visible = false;
    movie_entity_node_animate_frame(&node, 1.25f, 0.05f, false, false);
    ASSERT_EQ(e.velocity_writes, 4u);
    node.visible = true;
    movie_entity_node_animate_frame(&node, 1.30f, 0.05f, false, false);
    ASSERT_EQ(e.velocity_writes, 5u);
}

/* trackMask filters by EAnimTrackType, not by parameter id. Position (5)
 * leaves events and visibility untouched but still writes physical velocity;
 * Event (8) alone does not move the entity. Zero enables everything. */
TEST(track_mask_filters_entity_tracks_by_track_type) {
    static MovieEntityNode node;
    Entity e;
    MovieKey event;
    node_start(&node, &e);
    node.hooks.set_velocity = record_velocity;
    node.tracks.has_position = true;
    node.tracks.has_visible = true;
    node.tracks.has_events = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 1.0f, 2.0f, false));
    ASSERT_EQ(movie_track_add_key(&node.tracks.visible, &(MovieKey){0}), 0);
    memset(&event, 0, sizeof(event));
    snprintf(event.u.event.event, sizeof(event.u.event.event), "fire");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &event), 0);
    node.track_mask = 1u << 5;
    movie_entity_node_animate_frame(&node, 1.0f, 1.0f, false, false);
    ASSERT_FLOAT_EQ(e.pos.x, 2.0f, 1e-5);
    ASSERT_STR_EQ(e.events, "");
    ASSERT_EQ(e.hide_writes, 0u);
    ASSERT_EQ(e.velocity_writes, 0u);
    node.track_mask = 1u << 8;
    movie_entity_node_animate_frame(&node, 0.5f, 0.0f, false, false);
    ASSERT_STR_EQ(e.events, "fire;");
    ASSERT_FLOAT_EQ(e.pos.x, 2.0f, 1e-5);
    ASSERT_EQ(e.hide_writes, 0u);
    ASSERT_EQ(e.velocity_writes, 1u);
    node.track_mask = 0u;
    movie_entity_node_animate_frame(&node, 1.0f, 0.0f, false, false);
    ASSERT_EQ(e.hide_writes, 1u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(position_track_moves_the_entity_only_when_it_changes);
    RUN_TEST(rotation_track_is_euler_degrees);
    RUN_TEST(scale_below_the_minimum_is_ignored);
    RUN_TEST(events_and_visibility);
    RUN_TEST(empty_node_writes_nothing);
    RUN_TEST(the_noise_track_shakes_position_and_rotation);
    RUN_TEST(noise_needs_keys_an_amplitude_and_the_generator);
    RUN_TEST(the_look_at_track_aims_the_look_ik);
    RUN_TEST(look_at_lookups_and_reset);
    RUN_TEST(look_at_retries_a_missing_target);
    RUN_TEST(the_sound_track_plays_and_stops_sounds);
    RUN_TEST(sound_offsets_loops_and_late_starts);
    RUN_TEST(sound_stop_keys_failures_and_reset);
    RUN_TEST(sound_single_frames_and_resetting);
    RUN_TEST(sound_offset_far_past_a_looping_key_saturates);
    RUN_TEST(the_expression_track_drives_overlapping_morphs);
    RUN_TEST(the_facial_sequence_track_seeks_the_sequence);
    RUN_TEST(reset_stops_and_activate_prepares_the_facial_sequence);
    RUN_TEST(the_character_track_starts_seeks_and_stops_its_animation);
    RUN_TEST(character_keys_loop_count_and_use_their_layers);
    RUN_TEST(character_start_gates_retrigger_and_restore_driven_motion);
    RUN_TEST(character_first_start_reads_the_driven_motion_again);
    RUN_TEST(animation_writes_reference_physics_velocity);
    RUN_TEST(still_update_re_evaluates_only_look_at);
    RUN_TEST(track_mask_filters_entity_tracks_by_track_type);
TEST_MAIN_END()
