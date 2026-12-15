/* test_movie_sequence.c - the reference Track View sequence (CAnimSequence)
 * driving entity nodes, played by MoviePlayback. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_sequence.h>
#include <string.h>

typedef struct Entity {
    MovieVec3 pos;
    MovieQuat rot;
    MovieVec3 scale;
    u32 pos_writes;
    u32 events;
} Entity;

static void set_pos(void *u, MovieVec3 p) {
    ((Entity *)u)->pos = p;
    ((Entity *)u)->pos_writes++;
}
static void on_event(void *u, const MovieKey *key) {
    (void)key;
    ((Entity *)u)->events++;
}
static void get_tm(void *u, MovieVec3 *p, MovieQuat *q, MovieVec3 *s) {
    *p = ((Entity *)u)->pos;
    *q = ((Entity *)u)->rot;
    *s = ((Entity *)u)->scale;
}

static void entity_node(MovieEntityNode *node, Entity *e) {
    MovieEntityNodeHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    memset(e, 0, sizeof(*e));
    e->rot.w = 1.0f;
    e->scale.x = e->scale.y = e->scale.z = 1.0f;
    hooks.user = e;
    hooks.set_position = set_pos;
    hooks.event = on_event;
    hooks.get_transform = get_tm;
    movie_entity_node_init(node, &hooks);
}

/* Two keys on the y position sub-track at 0 (value 0) and 2 (value 10).
 * Played with ORT_CONSTANT off and the default GOTO_END_TIME: each update
 * animates at the time before dt, so the entity follows the track; past the
 * end the stop animates a single frame at the range end (y = 10). */
TEST(playback_moves_the_entity_along_the_track_and_stops_at_the_end) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    static MoviePlayback playback;
    Entity e;
    MovieSequence *list[1] = {&sequence};
    MovieSequenceSet set = {list, 1u};
    MoviePlaybackHooks hooks = movie_sequence_playback_hooks(&set);
    MovieSequenceDesc desc;
    entity_node(&node, &e);
    node.tracks.has_position = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[1], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[1], 2.0f, 10.0f, false));
    movie_sequence_init(&sequence, 7u, 0, 0.0f, 2.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    ASSERT_FALSE(movie_sequence_add_node(&sequence, &node));
    movie_playback_init(&playback, &hooks);
    desc = movie_sequence_desc(&sequence);
    ASSERT_TRUE(movie_playback_play(&playback, &desc, false, NAN, NAN));
    ASSERT_TRUE(sequence.active);
    movie_playback_update(&playback, 1.0f);
    ASSERT_FLOAT_EQ(e.pos.y, 0.0f, 0.0);
    movie_playback_update(&playback, 1.0f);
    ASSERT_TRUE(e.pos.y > 0.0f && e.pos.y < 10.0f);
    movie_playback_update(&playback, 1.0f);
    ASSERT_FLOAT_EQ(e.pos.y, 10.0f, 0.0);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 7u));
    ASSERT_FALSE(sequence.active);
}

/* Deactivate resets the nodes: an event already fired fires again after a
 * deactivate/activate cycle at the same key. Activate twice and deactivate
 * twice are no-ops. */
TEST(deactivate_resets_the_nodes) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    Entity e;
    MovieKey key;
    MovieAnimContext context = {1.5f, 0.0f, 60.0f, false, false, false, 0u};
    entity_node(&node, &e);
    node.tracks.has_events = true;
    memset(&key, 0, sizeof(key));
    key.time = 1.0f;
    strcpy(key.u.event.event, "go");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    movie_sequence_init(&sequence, 1u, 0, 0.0f, 5.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_activate(&sequence);
    movie_sequence_activate(&sequence);
    movie_sequence_animate(&sequence, &context);
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(e.events, 1u);
    movie_sequence_deactivate(&sequence);
    movie_sequence_deactivate(&sequence);
    ASSERT_FALSE(sequence.active);
    movie_sequence_activate(&sequence);
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(e.events, 2u);
}

/* Reset(true) on an inactive sequence: a resetting frame at the range start
 * (transform applied, events skipped), then deactivated again. Reset(false)
 * only resets the nodes. */
TEST(reset_seeks_to_the_start_without_events) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    Entity e;
    MovieKey key;
    entity_node(&node, &e);
    node.tracks.has_position = true;
    node.tracks.has_events = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 1.0f, 4.0f, false));
    memset(&key, 0, sizeof(key));
    key.time = 1.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    movie_sequence_init(&sequence, 1u, 0, 1.0f, 3.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_reset(&sequence, true);
    ASSERT_FLOAT_EQ(e.pos.x, 4.0f, 0.0);
    ASSERT_EQ(e.events, 0u);
    ASSERT_FALSE(sequence.active);
    node.last_event_key = 5;
    movie_sequence_reset(&sequence, false);
    ASSERT_EQ(node.last_event_key, -1);
}

/* ComputeTimeRange: widened by the first and last key times, start capped at
 * 0. The compound first key is the first sub-track's first key; its last is
 * the last non-empty sub-track's last key. Removing the node removes it. */
TEST(compute_time_range_and_remove) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    Entity e;
    entity_node(&node, &e);
    node.tracks.has_position = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 2.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 9.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[2], 0.5f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[2], 6.0f, 0.0f, false));
    movie_sequence_init(&sequence, 1u, 0, 3.0f, 4.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_compute_time_range(&sequence);
    /* first key = x[0] = 2 -> min(3, 2) = 2 -> capped at 0; last = z[1] = 6 */
    ASSERT_FLOAT_EQ(sequence.range_start, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(sequence.range_end, 6.0f, 0.0);
    movie_sequence_init(&sequence, 1u, 0, -2.0f, 1.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_compute_time_range(&sequence);
    ASSERT_FLOAT_EQ(sequence.range_start, -2.0f, 0.0);
    movie_sequence_remove_node(&sequence, &node);
    ASSERT_EQ(sequence.node_count, 0u);
}

static u32 find_camera(void *u, const char *name) {
    (void)u;
    return strcmp(name, "shot1") == 0 ? 31u : strcmp(name, "shot2") == 0 ? 32u : 0u;
}

static bool scene_camera_fov(void *u, const char *name, f32 time, f32 *out) {
    return movie_camera_node_set_fov(u, name, time, out);
}

/* A director node and two camera nodes in one sequence, played: the director
 * cuts from shot1 to shot2 at 1.0; each camera node writes its field of view
 * only while it is the movie camera; the director's event fires once. The
 * scene node's keys widen the time range like any other track's. */
TEST(director_and_camera_nodes_play_in_one_sequence) {
    static MovieCameraNode shot1, shot2;
    static MovieSceneNode director;
    static MovieSequence sequence;
    static MoviePlayback playback;
    MovieCameraParams params = {0u, 0.0f, false};
    MovieCameraNode *cameras[2] = {&shot1, &shot2};
    MovieCameraNodeSet camera_set = {cameras, 2u};
    MovieSceneNodeHooks scene_hooks;
    MovieSequence *list[1] = {&sequence};
    MovieSequenceSet set = {list, 1u};
    MoviePlaybackHooks hooks = movie_sequence_playback_hooks(&set);
    MovieSequenceDesc desc;
    MovieKey key;
    const f32 k = 3.14159265358979323846f / 180.0f;
    memset(&scene_hooks, 0, sizeof(scene_hooks));
    scene_hooks.user = &camera_set;
    scene_hooks.find_entity = find_camera;
    scene_hooks.camera_fov = scene_camera_fov;
    movie_camera_node_init(&shot1, "shot1", 31u, NULL, &params);
    movie_camera_node_init(&shot2, "shot2", 32u, NULL, &params);
    movie_camera_node_create_fov_track(&shot2);
    ASSERT_TRUE(movie_float_track_set_value(&shot2.fov, 0.0f, 40.0f, true));
    movie_scene_node_init(&director, &scene_hooks, &params);
    director.has_camera = true;
    memset(&key, 0, sizeof(key));
    strcpy(key.u.select.selection, "shot1");
    ASSERT_EQ(movie_track_add_key(&director.camera, &key), 0);
    key.time = 1.0f;
    strcpy(key.u.select.selection, "shot2");
    ASSERT_EQ(movie_track_add_key(&director.camera, &key), 1);
    key.time = 2.5f;
    strcpy(key.u.select.selection, "shot1");
    ASSERT_EQ(movie_track_add_key(&director.camera, &key), 2);
    movie_sequence_init(&sequence, 3u, 0, 0.0f, 1.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_SCENE, &director));
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_CAMERA, &shot1));
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_CAMERA, &shot2));
    ASSERT_FALSE(movie_sequence_add(&sequence, MOVIE_NODE_CAMERA, &shot2));
    ASSERT_FALSE(movie_sequence_add(&sequence, (MovieNodeKind)99, &key));
    movie_sequence_compute_time_range(&sequence);
    ASSERT_FLOAT_EQ(sequence.range_end, 2.5f, 0.0);
    movie_playback_init(&playback, &hooks);
    desc = movie_sequence_desc(&sequence);
    ASSERT_TRUE(movie_playback_play(&playback, &desc, false, NAN, NAN));
    movie_playback_update(&playback, 0.5f);
    ASSERT_EQ(params.camera_entity, 31u);
    ASSERT_FLOAT_EQ(params.fov, 60.0f * k, 1e-6);
    movie_playback_update(&playback, 0.5f);
    movie_playback_update(&playback, 0.5f);
    ASSERT_EQ(params.camera_entity, 32u);
    ASSERT_FLOAT_EQ(params.fov, 40.0f * k, 1e-6);
    /* While shot2 stays the camera, only the camera node itself can move the
     * fov: its track now has keys 40 -> 80 over 1..2, and frame 1.5 is set
     * by the camera node, not by the director (no cut). */
    ASSERT_TRUE(movie_float_track_set_value(&shot2.fov, 1.0f, 40.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&shot2.fov, 2.0f, 80.0f, false));
    movie_playback_update(&playback, 0.5f);
    ASSERT_EQ(params.camera_entity, 32u);
    ASSERT_TRUE(params.fov > 40.0f * k && params.fov < 80.0f * k);
    /* past the end: the stop frame at 2.5 cuts back to shot1, then the
     * deactivate resets the director, which clears its camera */
    movie_playback_update(&playback, 1.5f);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 3u));
    ASSERT_EQ(params.camera_entity, 0u);
    ASSERT_TRUE(params.just_activated);
}

static u32 g_shake_sets;
static void count_rotation(void *user, MovieQuat rotation) {
    (void)user;
    (void)rotation;
    g_shake_sets++;
}

/* The sequence hands its frame time to the camera nodes' Shake track
 * (the reference reads the frame start time), and a single frame (the
 * stop's last frame at the range end, a reset) does not shake. */
TEST(the_sequence_drives_the_camera_shake_with_its_frame_time) {
    static MovieSequence sequence;
    static MovieCameraNode shot;
    static MoviePlayback playback;
    static MovieNoise noise;
    MovieSequence *list[1] = {&sequence};
    MovieSequenceSet set = {list, 1u};
    MoviePlaybackHooks hooks = movie_sequence_playback_hooks(&set);
    MovieSequenceDesc desc;
    MovieEntityNodeHooks entity_hooks;
    f32 phase_after_first;
    memset(&entity_hooks, 0, sizeof(entity_hooks));
    entity_hooks.set_rotation = count_rotation;
    movie_noise_init(&noise, 5489u);
    movie_camera_node_init(&shot, "shot", 7u, &entity_hooks, NULL);
    shot.noise = &noise;
    movie_camera_node_create_shake_track(&shot);
    ASSERT_TRUE(movie_float_track_set_value(&shot.shake_mult[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&shot.shake_mult[2], 0.0f, 1.0f, false));
    movie_sequence_init(&sequence, 4u, 0, 0.0f, 1.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_CAMERA, &shot));
    movie_playback_init(&playback, &hooks);
    desc = movie_sequence_desc(&sequence);
    g_shake_sets = 0u;
    ASSERT_TRUE(movie_playback_play(&playback, &desc, false, NAN, NAN));
    sequence.frame_time = 10.0f;
    movie_playback_update(&playback, 0.25f);
    ASSERT_EQ(g_shake_sets, 1u);
    /* the first frame's phase x is (frame time + 15) * frequency * mult */
    ASSERT_FLOAT_EQ(shot.shake[0].phase.x, 25.0f, 0.0);
    phase_after_first = shot.shake[0].phase.x;
    sequence.frame_time = 10.5f;
    movie_playback_update(&playback, 0.25f);
    ASSERT_EQ(g_shake_sets, 2u);
    ASSERT_FLOAT_EQ(shot.shake[0].phase.x, phase_after_first + 0.5f, 1e-6);
    /* past the end: the stop's single frame at the range end does not
     * shake */
    sequence.frame_time = 11.0f;
    movie_playback_update(&playback, 1.0f);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 4u));
    ASSERT_EQ(g_shake_sets, 2u);
}

static u32 find_target(void *user, const char *name) {
    (void)user;
    return strcmp(name, "target") == 0 ? 55u : 0u;
}

/* The sequence animates the camera node's focus track: a key reached while
 * playing picks the entity; the reset at deactivate forgets the last key. */
TEST(the_sequence_drives_the_camera_focus_track) {
    static MovieSequence sequence;
    static MovieCameraNode shot;
    static MoviePlayback playback;
    MovieSequence *list[1] = {&sequence};
    MovieSequenceSet set = {list, 1u};
    MoviePlaybackHooks hooks = movie_sequence_playback_hooks(&set);
    MovieSequenceDesc desc;
    MovieKey key;
    movie_camera_node_init(&shot, "shot", 7u, NULL, NULL);
    shot.find_entity = find_target;
    shot.has_focus = true;
    memset(&key, 0, sizeof(key));
    key.time = 0.4f;
    strcpy(key.u.select.selection, "target");
    ASSERT_EQ(movie_track_add_key(&shot.focus, &key), 0);
    movie_sequence_init(&sequence, 5u, 0, 0.0f, 1.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_CAMERA, &shot));
    movie_playback_init(&playback, &hooks);
    desc = movie_sequence_desc(&sequence);
    ASSERT_TRUE(movie_playback_play(&playback, &desc, false, NAN, NAN));
    movie_playback_update(&playback, 0.25f);
    ASSERT_EQ(shot.focus_entity, 0u);
    movie_playback_update(&playback, 0.25f);
    ASSERT_EQ(shot.focus_entity, 0u);
    movie_playback_update(&playback, 0.25f);
    ASSERT_EQ(shot.focus_entity, 55u);
    ASSERT_EQ(shot.last_focus_key, 0);
    movie_playback_update(&playback, 1.0f);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 5u));
    ASSERT_EQ(shot.last_focus_key, -1);
}

static u32 g_sound_updates;
static u32 count_create(void *user, const MovieKey *key, i32 *len) {
    (void)user;
    (void)key;
    *len = 0;
    return 1u;
}
static void count_update(void *user, u32 sound) {
    (void)user;
    (void)sound;
    g_sound_updates++;
}

/* The sequence hands its single-frame flag to the entity nodes (their
 * Sound tracks read it): the single frame of a seek does not update a held
 * 3D sound, a normal frame does. */
TEST(the_sequence_passes_single_frames_to_entity_nodes) {
    static MovieSequence sequence;
    static MovieEntityNode node;
    MovieAnimContext context;
    MovieKey key;
    movie_entity_node_init(&node, NULL);
    node.sound_hooks.create = count_create;
    node.sound_hooks.update = count_update;
    ASSERT_EQ(movie_entity_node_add_sound_track(&node), 0);
    memset(&key, 0, sizeof(key));
    snprintf(key.u.sound.filename, sizeof(key.u.sound.filename), "x.wav");
    key.u.sound.loop = true;
    key.u.sound.is_3d = true;
    key.u.sound.volume = 1.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.sounds[0], &key), 0);
    movie_sequence_init(&sequence, 9u, 0, 0.0f, 5.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_ENTITY, &node));
    memset(&context, 0, sizeof(context));
    movie_sequence_animate(&sequence, &context);
    g_sound_updates = 0u;
    context.time = 1.0f;
    context.single_frame = true;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(g_sound_updates, 0u);
    context.time = 1.5f;
    context.single_frame = false;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(g_sound_updates, 1u);
}

static bool g_character_manual;
static void character_start(void *user, const MovieKey *key, i32 layer) {
    (void)user;
    (void)key;
    (void)layer;
}
static void character_seek(void *user, i32 layer, f32 normalized, bool manual) {
    (void)user;
    (void)layer;
    (void)normalized;
    g_character_manual = manual;
}

/* The context's dt reaches the entity's character track: a manual animation
 * seek needs dt > 0.0001, while a zero-dt frame only sets the layer time. */
TEST(the_sequence_passes_dt_to_character_tracks) {
    static MovieSequence sequence;
    static MovieEntityNode node;
    MovieAnimContext context;
    MovieKey key;
    movie_entity_node_init(&node, NULL);
    node.character_hooks.start = character_start;
    node.character_hooks.seek = character_seek;
    ASSERT_EQ(movie_entity_node_add_character_track(&node), 0);
    memset(&key, 0, sizeof(key));
    snprintf(key.u.character.animation, sizeof(key.u.character.animation), "walk");
    key.u.character.duration = 2.0f;
    key.u.character.speed = 1.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.characters[0], &key), 0);
    movie_sequence_init(&sequence, 10u, 0, 0.0f, 5.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_ENTITY, &node));
    memset(&context, 0, sizeof(context));
    g_character_manual = true;
    movie_sequence_animate(&sequence, &context);
    ASSERT_FALSE(g_character_manual);
    context.time = 0.5f;
    context.dt = 0.1f;
    movie_sequence_animate(&sequence, &context);
    ASSERT_TRUE(g_character_manual);
}

static bool still_target_exists;
static u32 still_find_entity(void *user, const char *name) {
    (void)user;
    (void)name;
    return still_target_exists ? 9u : 0u;
}
static void still_look_at(void *user, u32 target, bool allow, const f32 blends[5]) {
    (void)allow;
    (void)blends;
    *(u32 *)user = target;
}

/* CAnimSequence::StillUpdate forwards to its nodes without advancing time. */
TEST(the_sequence_forwards_still_update_to_entity_nodes) {
    static MovieSequence sequence;
    static MovieEntityNode node;
    static MovieCameraNode camera;
    MovieAnimContext context;
    MovieKey key;
    u32 target = 0u;
    u32 camera_target = 0u;
    movie_entity_node_init(&node, NULL);
    node.look_at_hooks.user = &target;
    node.look_at_hooks.find_entity = still_find_entity;
    node.look_at_hooks.look_at = still_look_at;
    node.tracks.has_look_at = true;
    memset(&key, 0, sizeof(key));
    snprintf(key.u.look_at.selection, sizeof(key.u.look_at.selection), "target");
    ASSERT_EQ(movie_track_add_key(&node.tracks.look_at, &key), 0);
    movie_camera_node_init(&camera, "shot", 12u, NULL, NULL);
    camera.entity.look_at_hooks.user = &camera_target;
    camera.entity.look_at_hooks.find_entity = still_find_entity;
    camera.entity.look_at_hooks.look_at = still_look_at;
    camera.entity.tracks.has_look_at = true;
    ASSERT_EQ(movie_track_add_key(&camera.entity.tracks.look_at, &key), 0);
    movie_sequence_init(&sequence, 11u, 0, 0.0f, 2.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_ENTITY, &node));
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_CAMERA, &camera));
    memset(&context, 0, sizeof(context));
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(target, 0u);
    ASSERT_EQ(camera_target, 0u);
    still_target_exists = true;
    movie_sequence_still_update(&sequence);
    ASSERT_EQ(target, 9u);
    ASSERT_EQ(camera_target, 9u);
    ASSERT_FLOAT_EQ(node.time, 0.0f, 0.0);
}

static u32 g_capture_starts;
static void sequence_capture_start(void *user, const MovieKey *key) {
    (void)user;
    (void)key;
    g_capture_starts++;
}

/* The context's editor and play-mode flags reach Capture: editor non-play
 * mode skips the start, editor play mode permits it. */
TEST(the_sequence_passes_editor_mode_to_capture_tracks) {
    static MovieSequence sequence;
    static MovieSceneNode director;
    MovieAnimContext context;
    MovieKey key;
    MovieCameraParams params = {0u, 0.0f, false};
    MovieSceneNodeHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.capture_start = sequence_capture_start;
    movie_scene_node_init(&director, &hooks, &params);
    director.has_capture = true;
    memset(&key, 0, sizeof(key));
    key.u.capture.duration = 1.0f;
    key.u.capture.time_step = 0.033f;
    ASSERT_EQ(movie_track_add_key(&director.capture, &key), 0);
    movie_sequence_init(&sequence, 12u, 0, 0.0f, 2.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_SCENE, &director));
    memset(&context, 0, sizeof(context));
    context.editor = true;
    context.editor_play_mode = false;
    g_capture_starts = 0u;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(g_capture_starts, 0u);
    context.editor_play_mode = true;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(g_capture_starts, 1u);
}

static bool preview_range(void *user, const char *name, f32 *start, f32 *end) {
    (void)user;
    (void)name;
    *start = 0.0f;
    *end = 2.0f;
    return true;
}
static MovieAnimContext g_preview;
static void preview_animate(void *user, const char *name, const MovieAnimContext *context) {
    (void)user;
    (void)name;
    g_preview = *context;
}

/* Sequence passes time, dt and fps into the editor's nested preview. */
TEST(the_sequence_previews_a_subsequence_with_its_context) {
    static MovieSequence sequence;
    static MovieSceneNode director;
    MovieSceneNodeHooks hooks;
    MovieAnimContext context;
    MovieKey key;
    memset(&hooks, 0, sizeof(hooks));
    hooks.sequence_range = preview_range;
    hooks.animate_sequence = preview_animate;
    movie_scene_node_init(&director, &hooks, NULL);
    director.has_sequence = true;
    memset(&key, 0, sizeof(key));
    key.time = 1.0f;
    snprintf(key.u.sequence.selection, sizeof(key.u.sequence.selection), "intro");
    ASSERT_EQ(movie_track_add_key(&director.sequence, &key), 0);
    movie_sequence_init(&sequence, 13u, 0, 0.0f, 4.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_SCENE, &director));
    memset(&context, 0, sizeof(context));
    context.editor = true;
    context.time = 1.5f;
    context.dt = 0.25f;
    context.fps = 60.0f;
    movie_sequence_animate(&sequence, &context);
    ASSERT_FLOAT_EQ(g_preview.time, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(g_preview.dt, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(g_preview.fps, 60.0f, 0.0);
}

/* The context's track mask reaches nodes: Event (8) is skipped until it is
 * enabled, and zero restores all tracks. */
TEST(the_sequence_passes_track_mask_to_nodes) {
    static MovieSequence sequence;
    static MovieEntityNode node;
    Entity e;
    MovieAnimContext context;
    MovieKey key;
    entity_node(&node, &e);
    node.tracks.has_events = true;
    memset(&key, 0, sizeof(key));
    snprintf(key.u.event.event, sizeof(key.u.event.event), "go");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    movie_sequence_init(&sequence, 14u, 0, 0.0f, 2.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_ENTITY, &node));
    memset(&context, 0, sizeof(context));
    context.track_mask = 1u << 5;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(e.events, 0u);
    context.track_mask = 1u << 8;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(e.events, 1u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(playback_moves_the_entity_along_the_track_and_stops_at_the_end);
    RUN_TEST(deactivate_resets_the_nodes);
    RUN_TEST(reset_seeks_to_the_start_without_events);
    RUN_TEST(compute_time_range_and_remove);
    RUN_TEST(director_and_camera_nodes_play_in_one_sequence);
    RUN_TEST(the_sequence_drives_the_camera_shake_with_its_frame_time);
    RUN_TEST(the_sequence_drives_the_camera_focus_track);
    RUN_TEST(the_sequence_passes_single_frames_to_entity_nodes);
    RUN_TEST(the_sequence_passes_dt_to_character_tracks);
    RUN_TEST(the_sequence_forwards_still_update_to_entity_nodes);
    RUN_TEST(the_sequence_passes_editor_mode_to_capture_tracks);
    RUN_TEST(the_sequence_previews_a_subsequence_with_its_context);
    RUN_TEST(the_sequence_passes_track_mask_to_nodes);
TEST_MAIN_END()
