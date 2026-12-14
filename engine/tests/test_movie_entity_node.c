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
    MovieEntityNodeHooks hooks = {e, set_pos, set_rot, set_scale, set_hidden, on_event, get_tm};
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
TEST_MAIN_END()
