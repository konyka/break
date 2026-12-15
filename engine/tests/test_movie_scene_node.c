/* test_movie_scene_node.c - the reference Track View director node
 * (CAnimSceneNode) camera, event, console and goto tracks. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_scene_node.h>
#include <movie/movie_spline.h>
#include <stdio.h>
#include <string.h>

typedef struct Host {
    char log[1024];
    const char *override_name;
    bool sound_playing;
    u32 jumps;
    f32 jump_to;
} Host;

static void rec(Host *h, const char *s) {
    strncat(h->log, s, sizeof(h->log) - strlen(h->log) - 1u);
}

static u32 find_entity(void *u, const char *name) {
    (void)u;
    if (strcmp(name, "cam_a") == 0) return 11u;
    if (strcmp(name, "cam_b") == 0) return 12u;
    if (strcmp(name, "cam_x") == 0) return 19u;
    return 0u;
}

/* cam_a is a camera node at 90 degrees; cam_b is an entity without one. */
static bool camera_fov(void *u, const char *name, f32 time, f32 *out) {
    (void)u;
    (void)time;
    if (strcmp(name, "cam_a") == 0 || strcmp(name, "cam_x") == 0) {
        *out = 90.0f;
        return true;
    }
    return false;
}

static void global_event(void *u, const char *name) {
    rec((Host *)u, name);
    rec((Host *)u, ";");
}

static void console(void *u, const char *command) {
    rec((Host *)u, "$");
    rec((Host *)u, command);
    rec((Host *)u, ";");
}

static void go_to_frame(void *u, f32 time) {
    ((Host *)u)->jumps++;
    ((Host *)u)->jump_to = time;
}

static const char *override_camera(void *u) { return ((Host *)u)->override_name; }

static void node_start(MovieSceneNode *node, Host *h, MovieCameraParams *cam) {
    MovieSceneNodeHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = h;
    hooks.find_entity = find_entity;
    hooks.camera_fov = camera_fov;
    hooks.global_event = global_event;
    hooks.console = console;
    hooks.go_to_frame = go_to_frame;
    hooks.override_camera = override_camera;
    memset(h, 0, sizeof(*h));
    memset(cam, 0, sizeof(*cam));
    movie_scene_node_init(node, &hooks, cam);
}

static MovieKey select_key(f32 time, const char *name) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.select.selection, sizeof(key.u.select.selection), "%s", name);
    return key;
}

/* The camera select track sets the movie camera when its active key changes:
 * cam_a (a camera node, 90 degrees -> pi/2 radians), then cam_b (an entity
 * with no camera node, field of view 0). Before the first key, the reference
 * applies the empty key: no camera. Reset clears the movie camera only while
 * it is still this node's. */
TEST(camera_track_switches_the_movie_camera) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey a = select_key(1.0f, "cam_a");
    MovieKey b = select_key(3.0f, "cam_b");
    node_start(&node, &h, &cam);
    node.has_camera = true;
    ASSERT_EQ(movie_track_add_key(&node.camera, &a), 0);
    ASSERT_EQ(movie_track_add_key(&node.camera, &b), 1);
    cam.camera_entity = 77u;
    movie_scene_node_animate(&node, 0.5f, false, false);
    ASSERT_EQ(cam.camera_entity, 77u);
    movie_scene_node_animate(&node, 1.5f, false, false);
    ASSERT_EQ(cam.camera_entity, 11u);
    ASSERT_FLOAT_EQ(cam.fov, 1.5707963f, 1e-6);
    ASSERT_TRUE(cam.just_activated);
    cam.just_activated = false;
    movie_scene_node_animate(&node, 2.0f, false, false);
    ASSERT_FALSE(cam.just_activated);
    movie_scene_node_animate(&node, 3.0f, false, false);
    ASSERT_EQ(cam.camera_entity, 12u);
    ASSERT_FLOAT_EQ(cam.fov, 0.0f, 0.0);
    /* backwards before the first key: the empty key */
    movie_scene_node_animate(&node, 0.5f, false, false);
    ASSERT_EQ(cam.camera_entity, 0u);
    movie_scene_node_animate(&node, 1.5f, false, false);
    ASSERT_EQ(cam.camera_entity, 11u);
    movie_scene_node_reset(&node);
    ASSERT_EQ(cam.camera_entity, 0u);
    ASSERT_TRUE(cam.just_activated);
    movie_scene_node_animate(&node, 1.5f, false, false);
    cam.camera_entity = 50u;
    movie_scene_node_reset(&node);
    ASSERT_EQ(cam.camera_entity, 50u);
}

/* mov_overrideCam names an entity: it wins over the track and is applied
 * only when it is not already the movie camera. An unknown name falls back
 * to the track. */
TEST(override_camera_wins_over_the_track) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey a = select_key(0.0f, "cam_a");
    node_start(&node, &h, &cam);
    node.has_camera = true;
    ASSERT_EQ(movie_track_add_key(&node.camera, &a), 0);
    h.override_name = "cam_x";
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_EQ(cam.camera_entity, 19u);
    cam.just_activated = false;
    movie_scene_node_animate(&node, 1.5f, false, false);
    ASSERT_FALSE(cam.just_activated);
    h.override_name = "nobody";
    movie_scene_node_animate(&node, 2.0f, false, false);
    ASSERT_EQ(cam.camera_entity, 11u);
}

/* Events fire once per new active key as "Event_<name>"; console commands
 * likewise, but on a single frame only when the time is exactly the key's;
 * resetting does nothing. */
TEST(events_and_console_commands) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey e1, c1, c2;
    node_start(&node, &h, &cam);
    node.has_events = true;
    node.has_console = true;
    memset(&e1, 0, sizeof(e1));
    e1.time = 1.0f;
    strcpy(e1.u.event.event, "door");
    ASSERT_EQ(movie_track_add_key(&node.events, &e1), 0);
    memset(&c1, 0, sizeof(c1));
    c1.time = 1.0f;
    strcpy(c1.u.command, "r_fog 0");
    c2 = c1;
    c2.time = 2.0f;
    strcpy(c2.u.command, "r_fog 1");
    ASSERT_EQ(movie_track_add_key(&node.console, &c1), 0);
    ASSERT_EQ(movie_track_add_key(&node.console, &c2), 1);
    movie_scene_node_animate(&node, 1.2f, false, true);
    ASSERT_STR_EQ(h.log, "");
    movie_scene_node_animate(&node, 1.2f, false, false);
    movie_scene_node_animate(&node, 1.4f, false, false);
    ASSERT_STR_EQ(h.log, "Event_door;$r_fog 0;");
    /* a single frame past the key time skips the command but takes the key */
    movie_scene_node_animate(&node, 2.5f, true, false);
    movie_scene_node_animate(&node, 2.6f, false, false);
    ASSERT_STR_EQ(h.log, "Event_door;$r_fog 0;");
    movie_scene_node_reset(&node);
    movie_scene_node_animate(&node, 2.0f, true, false);
    ASSERT_STR_EQ(h.log, "Event_door;$r_fog 0;Event_door;$r_fog 1;");
}

/* Goto jumps once per new key with a value >= 0, never on a single frame. */
TEST(goto_track_jumps) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    node_start(&node, &h, &cam);
    node.has_go_to = true;
    ASSERT_TRUE(movie_discrete_float_track_set_value(&node.go_to, 1.0f, 0.25f, false));
    ASSERT_TRUE(movie_discrete_float_track_set_value(&node.go_to, 2.0f, -1.0f, false));
    ASSERT_TRUE(movie_discrete_float_track_set_value(&node.go_to, 3.0f, 0.5f, false));
    movie_scene_node_animate(&node, 1.0f, true, false);
    ASSERT_EQ(h.jumps, 0u);
    movie_scene_node_animate(&node, 1.1f, false, false);
    ASSERT_EQ(h.jumps, 0u);
    movie_scene_node_reset(&node);
    movie_scene_node_animate(&node, 1.1f, false, false);
    movie_scene_node_animate(&node, 1.2f, false, false);
    ASSERT_EQ(h.jumps, 1u);
    ASSERT_FLOAT_EQ(h.jump_to, 0.25f, 0.0);
    movie_scene_node_animate(&node, 2.1f, false, false);
    ASSERT_EQ(h.jumps, 1u);
    movie_scene_node_animate(&node, 3.1f, false, false);
    ASSERT_EQ(h.jumps, 2u);
    ASSERT_FLOAT_EQ(h.jump_to, 0.5f, 0.0);
}

/* ---- the Sequence track (APARAM_SEQUENCE, CAnimSceneNode::ApplySequenceKey) ---- */

typedef struct SubHost {
    char log[1024];
    bool playing[4];
    f32 range_length;
} SubHost;

static void sub_rec(SubHost *h, const char *s) {
    strncat(h->log, s, sizeof(h->log) - strlen(h->log) - 1u);
}

static i32 sub_index(const char *name) {
    if (strcmp(name, "intro") == 0) return 0;
    if (strcmp(name, "fight") == 0) return 1;
    return -1;
}

static bool sub_find(void *u, const char *name, f32 *out_length) {
    const i32 i = sub_index(name);
    if (i < 0) return false;
    *out_length = ((SubHost *)u)->range_length + (f32)i;
    return true;
}

static bool sub_is_playing(void *u, const char *name) {
    const i32 i = sub_index(name);
    return i >= 0 && ((SubHost *)u)->playing[i];
}

static void sub_play(void *u, const char *name, f32 start, f32 end) {
    SubHost *h = (SubHost *)u;
    char line[96];
    const i32 i = sub_index(name);
    if (i >= 0) h->playing[i] = true;
    if (isnan(start)) snprintf(line, sizeof(line), "play %s;", name);
    else snprintf(line, sizeof(line), "play %s %g..%g;", name, (double)start, (double)end);
    sub_rec(h, line);
}

static void sub_stop(void *u, const char *name) {
    SubHost *h = (SubHost *)u;
    char line[96];
    const i32 i = sub_index(name);
    if (i >= 0) h->playing[i] = false;
    snprintf(line, sizeof(line), "stop %s;", name);
    sub_rec(h, line);
}

static void sub_node(MovieSceneNode *node, SubHost *h) {
    MovieSceneNodeHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    memset(h, 0, sizeof(*h));
    h->range_length = 2.0f;
    hooks.user = h;
    hooks.find_sequence = sub_find;
    hooks.sequence_is_playing = sub_is_playing;
    hooks.play_sequence = sub_play;
    hooks.stop_sequence = sub_stop;
    movie_scene_node_init(node, &hooks, NULL);
    node->has_sequence = true;
}

static MovieKey sequence_key(f32 time, const char *name) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.sequence.selection, sizeof(key.u.sequence.selection), "%s", name);
    return key;
}

/* A new active key stops the previous key's sequence and plays its own
 * (with the director's sequence as the parent); the key's duration becomes
 * the sequence's range length. The key is applied again whenever its
 * sequence is not playing. Before the first key nothing happens: an
 * inactive key (-1) only stops the previous one. */
TEST(sequence_track_plays_and_stops_sub_sequences) {
    static MovieSceneNode node;
    SubHost h;
    MovieKey key;
    sub_node(&node, &h);
    key = sequence_key(1.0f, "intro");
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 0);
    key = sequence_key(3.0f, "fight");
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 1);
    movie_scene_node_animate(&node, 0.5f, false, false);
    ASSERT_STR_EQ(h.log, "");
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 0)->u.sequence.duration, 2.0f, 0.0);
    movie_scene_node_animate(&node, 1.5f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;");
    /* the sub-sequence ended on its own: the same key plays it again, after
     * stopping the "previous" key, which is the same one (a no-op stop in
     * the reference, since it is not playing) */
    h.playing[0] = false;
    movie_scene_node_animate(&node, 2.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;stop intro;play intro;");
    movie_scene_node_animate(&node, 3.5f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;stop intro;play intro;stop intro;play fight;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 1)->u.sequence.duration, 3.0f, 0.0);
    /* Reset stops the last key's sequence */
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "play intro;stop intro;play intro;stop intro;play fight;stop fight;");
    ASSERT_EQ(node.last_sequence_key, -1);
}

/* Override times play the key's own range, with a duration of
 * max(0, end - start); "do not stop" keeps the previous sequence playing; a
 * key naming no known sequence is still played by name (the reference logs
 * that it is not found) and its duration is left as it was. */
TEST(sequence_keys_override_times_and_do_not_stop) {
    static MovieSceneNode node;
    SubHost h;
    MovieKey key;
    sub_node(&node, &h);
    key = sequence_key(0.0f, "intro");
    key.u.sequence.override_times = true;
    key.u.sequence.start_time = 0.5f;
    key.u.sequence.end_time = 1.25f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 0);
    key = sequence_key(1.0f, "fight");
    key.u.sequence.do_not_stop = true;
    key.u.sequence.override_times = true;
    key.u.sequence.start_time = 2.0f;
    key.u.sequence.end_time = 1.0f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 1);
    key = sequence_key(2.0f, "missing");
    key.u.sequence.duration = 7.0f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 2);
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro 0.5..1.25;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 0)->u.sequence.duration, 0.75f, 0.0);
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro 0.5..1.25;play fight 2..1;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 1)->u.sequence.duration, 0.0f, 0.0);
    movie_scene_node_animate(&node, 2.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro 0.5..1.25;play fight 2..1;stop fight;play missing;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 2)->u.sequence.duration, 7.0f, 0.0);
    /* resetting skips the whole Animate */
    movie_scene_node_reset(&node);
    h.log[0] = '\0';
    movie_scene_node_animate(&node, 2.0f, true, true);
    ASSERT_STR_EQ(h.log, "");
}

/* A key with an empty name only stops the previous sequence. With the
 * track's LOOP flag the wrap length is the last key's time plus its
 * duration (GetKeyInfo of the sequence track). */
TEST(sequence_track_empty_key_and_loop_length) {
    static MovieSceneNode node;
    SubHost h;
    MovieKey key;
    sub_node(&node, &h);
    key = sequence_key(0.0f, "intro");
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 0);
    key = sequence_key(1.0f, "");
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 1);
    movie_scene_node_animate(&node, 0.0f, false, false);
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;stop intro;");
    sub_node(&node, &h);
    movie_track_set_flags(&node.sequence, MOVIE_TRACK_LOOP);
    key = sequence_key(0.0f, "intro");
    key.u.sequence.duration = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 0);
    key = sequence_key(1.0f, "fight");
    key.u.sequence.duration = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 1);
    /* the end is 1 + 2 = 3, so time 2.5 is still key 1, 3.5 wraps to key 0 */
    ASSERT_EQ(movie_track_active_key(&node.sequence, 2.5f, &key), 1);
    ASSERT_EQ(movie_track_active_key(&node.sequence, 3.5f, &key), 0);
}

/* CAnimSceneNode::Activate(true) sets every Sequence key's duration from
 * its sequence (the override range when set), before any key is applied;
 * unknown names keep theirs. */
TEST(activate_sets_the_sequence_key_durations) {
    static MovieSceneNode node;
    SubHost h;
    MovieKey key;
    sub_node(&node, &h);
    key = sequence_key(0.0f, "intro");
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 0);
    key = sequence_key(1.0f, "fight");
    key.u.sequence.override_times = true;
    key.u.sequence.start_time = 1.0f;
    key.u.sequence.end_time = 1.5f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 1);
    key = sequence_key(2.0f, "missing");
    key.u.sequence.duration = 9.0f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 2);
    movie_scene_node_activate(&node);
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 0)->u.sequence.duration, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 1)->u.sequence.duration, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(movie_track_key(&node.sequence, 2)->u.sequence.duration, 9.0f, 0.0);
    ASSERT_STR_EQ(h.log, "");
}

static void music_events(void *u, bool enable) {
    rec((Host *)u, enable ? "enable;" : "disable;");
}
static void music_mood(void *u, const char *mood) {
    rec((Host *)u, "mood ");
    rec((Host *)u, mood);
    rec((Host *)u, ";");
}

/* SetMood disables event processing and sets the mood on a new active key;
 * Reset re-enables only after a SetMood. VolumeRamp has no animate action,
 * but volramp_time is the key's duration for LOOP. */
TEST(music_keys_set_mood_reset_and_loop_duration) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey key;
    node_start(&node, &h, &cam);
    node.hooks.music_enable_events = music_events;
    node.hooks.music_set_mood = music_mood;
    node.has_music = true;
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "");
    memset(&key, 0, sizeof(key));
    key.time = 0.0f;
    key.u.music.type = 0;
    snprintf(key.u.music.mood, sizeof(key.u.music.mood), "calm");
    ASSERT_EQ(movie_track_add_key(&node.music, &key), 0);
    key.time = 1.0f;
    key.u.music.type = 1;
    key.u.music.time = 2.0f;
    ASSERT_EQ(movie_track_add_key(&node.music, &key), 1);
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(h.log, "disable;mood calm;");
    movie_scene_node_animate(&node, 0.5f, true, false);
    ASSERT_STR_EQ(h.log, "disable;mood calm;");
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "disable;mood calm;");
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "disable;mood calm;enable;");
    ASSERT_FALSE(node.music_mood_set);
    movie_scene_node_animate(&node, 0.5f, true, false);
    ASSERT_STR_EQ(h.log, "disable;mood calm;enable;");
    movie_scene_node_animate(&node, 0.0f, true, false);
    /* the mismatched single frame already made key 0 the last key, so the
     * exact frame does not apply it again (the reference updates last too) */
    ASSERT_STR_EQ(h.log, "disable;mood calm;enable;");
    movie_track_set_flags(&node.music, MOVIE_TRACK_LOOP);
    ASSERT_EQ(movie_track_active_key(&node.music, 2.5f, &key), 1);
    ASSERT_EQ(movie_track_active_key(&node.music, 3.5f, &key), 0);
}

static void time_scale(void *u, f32 value) {
    char line[48];
    snprintf(line, sizeof(line), "scale%g;", (double)value);
    rec((Host *)u, line);
}

/* Timewarp writes even an empty track's default zero; negative values clamp
 * to zero and Reset restores one whenever the track exists. */
TEST(time_warp_clamps_and_resets) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    node_start(&node, &h, &cam);
    node.hooks.set_time_scale = time_scale;
    node.has_time_warp = true;
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(h.log, "scale0;");
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "scale0;scale1;");
    ASSERT_TRUE(movie_float_track_set_value(&node.time_warp, 0.0f, 2.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.time_warp, 1.0f, -1.0f, false));
    movie_scene_node_animate(&node, 0.0f, false, false);
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "scale0;scale1;scale2;scale0;");
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "scale0;scale1;scale2;scale0;scale1;");
}

static void capture_start(void *u, const MovieKey *key) {
    char line[320];
    static const char *const formats[] = {"tga", "jpg", "bmp", "hdr"};
    snprintf(line, sizeof(line), "start %s %s %g;", formats[key->u.capture.format],
             key->u.capture.folder, (double)key->u.capture.time_step);
    rec((Host *)u, line);
}
static void capture_end(void *u) { rec((Host *)u, "end;"); }

/* Capture starts on a new key, ends after duration, and a once key leaves no
 * open capture. Reset ends an open one. Single frames and editor non-play
 * mode never start. */
TEST(capture_track_starts_ends_and_resets) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey key;
    node_start(&node, &h, &cam);
    node.hooks.capture_start = capture_start;
    node.hooks.capture_end = capture_end;
    node.has_capture = true;
    memset(&key, 0, sizeof(key));
    key.u.capture.format = MOVIE_CAPTURE_JPG;
    key.u.capture.duration = 0.1f;
    key.u.capture.time_step = 0.02f;
    snprintf(key.u.capture.folder, sizeof(key.u.capture.folder), "shots");
    ASSERT_EQ(movie_track_add_key(&node.capture, &key), 0);
    key.time = 0.2f;
    key.u.capture.format = MOVIE_CAPTURE_TGA;
    key.u.capture.duration = 0.0f;
    key.u.capture.time_step = 0.033f;
    key.u.capture.folder[0] = '\0';
    key.u.capture.once = true;
    ASSERT_EQ(movie_track_add_key(&node.capture, &key), 1);
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(h.log, "start jpg shots 0.02;");
    ASSERT_FALSE(node.capture_ended);
    movie_scene_node_animate(&node, 0.05f, false, false);
    movie_scene_node_animate(&node, 0.10f, false, false);
    ASSERT_STR_EQ(h.log, "start jpg shots 0.02;");
    movie_scene_node_animate(&node, 0.11f, false, false);
    ASSERT_STR_EQ(h.log, "start jpg shots 0.02;end;");
    ASSERT_TRUE(node.capture_ended);
    movie_scene_node_animate(&node, 0.2f, false, false);
    ASSERT_STR_EQ(h.log, "start jpg shots 0.02;end;start tga  0.033;");
    ASSERT_TRUE(node.capture_ended);
    movie_scene_node_animate(&node, 0.3f, false, false);
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "start jpg shots 0.02;end;start tga  0.033;");
    ASSERT_EQ(node.last_capture_key, -1);
    h.log[0] = '\0';
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_FALSE(node.capture_ended);
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log, "start jpg shots 0.02;end;");
    h.log[0] = '\0';
    movie_scene_node_animate(&node, 0.0f, true, false);
    node.editor = true;
    node.editor_play_mode = false;
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(h.log, "");
}

static bool scene_sound_create(void *u, const MovieKey *key, u32 *out_sound, i32 *out_length,
                               bool *out_event) {
    char line[160];
    (void)key;
    *out_sound = 1u;
    *out_length = 1000;
    *out_event = strcmp(key->u.sound.filename, "b.wav") == 0;
    snprintf(line, sizeof(line), "create %s;", key->u.sound.filename);
    rec((Host *)u, line);
    return true;
}
static void scene_sound_stop(void *u, u32 sound) {
    (void)sound;
    ((Host *)u)->sound_playing = false;
    rec((Host *)u, "stop;");
}
static void scene_sound_configure(void *u, u32 sound, const MovieKey *key) {
    (void)sound;
    (void)key;
    rec((Host *)u, "config;");
}
static void scene_sound_seek(void *u, u32 sound, i32 offset_ms) {
    char line[48];
    (void)sound;
    snprintf(line, sizeof(line), "seek%d;", offset_ms);
    rec((Host *)u, line);
}
static void scene_sound_play(void *u, u32 sound) {
    (void)sound;
    if (!((Host *)u)->sound_playing) rec((Host *)u, "play;");
    ((Host *)u)->sound_playing = true;
}
static void scene_sound_subtitles(void *u, u32 sound) {
    (void)sound;
    rec((Host *)u, "subs;");
}

static const char *scene_dialog_key(void *u, const char *filename) {
    (void)u;
    (void)filename;
    return "dlg.wav";
}

/* Scene sounds are always 2D. Only a newly created sound is configured and
 * played; later frames seek it without replaying, past the length does not
 * start it. Empty keys and Reset stop it, CUT_SCENE requests subtitles. */
TEST(scene_sound_keys_create_seek_play_and_stop) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey key;
    node_start(&node, &h, &cam);
    node.sound_hooks.user = &h;
    node.sound_hooks.dialog_key = scene_dialog_key;
    node.sound_hooks.create = scene_sound_create;
    node.sound_hooks.stop = scene_sound_stop;
    node.sound_hooks.configure = scene_sound_configure;
    node.sound_hooks.seek = scene_sound_seek;
    node.sound_hooks.play = scene_sound_play;
    node.sound_hooks.play_subtitles = scene_sound_subtitles;
    node.cut_scene = true;
    ASSERT_EQ(movie_scene_node_add_sound_track(&node), 0);
    memset(&key, 0, sizeof(key));
    key.u.sound.volume = 1.0f;
    key.u.sound.pan = 127u;
    key.u.sound.voice = true;
    snprintf(key.u.sound.filename, sizeof(key.u.sound.filename), "a.wav");
    ASSERT_EQ(movie_track_add_key(&node.sounds[0], &key), 0);
    key.time = 1.2f;
    snprintf(key.u.sound.filename, sizeof(key.u.sound.filename), "b.wav");
    ASSERT_EQ(movie_track_add_key(&node.sounds[0], &key), 1);
    key.time = 2.3f;
    key.u.sound.filename[0] = '\0';
    ASSERT_EQ(movie_track_add_key(&node.sounds[0], &key), 2);
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(h.log, "create a.wav;config;seek0;subs;play;");
    ASSERT_FLOAT_EQ(movie_track_key(&node.sounds[0], 0)->u.sound.duration, 1.0f, 0.0);
    ASSERT_STR_EQ(movie_track_key(&node.sounds[0], 0)->u.sound.filename, "dlg.wav");
    movie_scene_node_animate(&node, 0.1f, false, false);
    ASSERT_STR_EQ(h.log, "create a.wav;config;seek0;subs;play;seek100;");
    movie_scene_node_animate(&node, 1.1f, false, false);
    movie_scene_node_animate(&node, 2.2f, false, false);
    movie_scene_node_animate(&node, 2.21f, false, false);
    ASSERT_STR_EQ(h.log,
                  "create a.wav;config;seek0;subs;play;seek100;stop;create b.wav;subs;play;");
    movie_scene_node_animate(&node, 2.3f, false, false);
    ASSERT_STR_EQ(h.log,
                  "create a.wav;config;seek0;subs;play;seek100;stop;create b.wav;subs;play;stop;");
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log,
                  "create a.wav;config;seek0;subs;play;seek100;stop;create b.wav;subs;play;stop;");
    node.cut_scene = false;
    movie_scene_node_animate(&node, 0.0f, true, false);
    ASSERT_STR_EQ(h.log,
                  "create a.wav;config;seek0;subs;play;seek100;stop;create b.wav;subs;play;stop;"
                  "create dlg.wav;config;seek0;play;");
    movie_scene_node_animate(&node, -0.1f, false, false);
    ASSERT_STR_EQ(h.log,
                  "create a.wav;config;seek0;subs;play;seek100;stop;create b.wav;subs;play;stop;"
                  "create dlg.wav;config;seek0;play;stop;");
    movie_scene_node_reset(&node);
    ASSERT_STR_EQ(h.log,
                  "create a.wav;config;seek0;subs;play;seek100;stop;create b.wav;subs;play;stop;"
                  "create dlg.wav;config;seek0;play;stop;");
    ASSERT_EQ(movie_scene_node_add_sound_track(&node), 1);
    ASSERT_EQ(movie_scene_node_add_sound_track(&node), 2);
    ASSERT_EQ(movie_scene_node_add_sound_track(&node), -1);
}

static const char *scene_no_dialog_key(void *u, const char *filename) {
    (void)u;
    (void)filename;
    return NULL;
}

static const char *scene_same_dialog_key(void *u, const char *filename) {
    (void)u;
    return filename;
}

/* A dialog key hook with no key (NULL) or the name itself keeps the
 * original filename. */
TEST(scene_sound_dialog_key_without_a_key_keeps_the_name) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey key;
    node_start(&node, &h, &cam);
    node.sound_hooks.user = &h;
    node.sound_hooks.dialog_key = scene_no_dialog_key;
    node.sound_hooks.create = scene_sound_create;
    node.sound_hooks.stop = scene_sound_stop;
    node.sound_hooks.play = scene_sound_play;
    ASSERT_EQ(movie_scene_node_add_sound_track(&node), 0);
    memset(&key, 0, sizeof(key));
    key.u.sound.voice = true;
    snprintf(key.u.sound.filename, sizeof(key.u.sound.filename), "a.wav");
    ASSERT_EQ(movie_track_add_key(&node.sounds[0], &key), 0);
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(movie_track_key(&node.sounds[0], 0)->u.sound.filename, "a.wav");
    ASSERT_STR_EQ(node.sounds_state[0].last_filename, "a.wav");
    movie_scene_node_reset(&node);
    node.sound_hooks.dialog_key = scene_same_dialog_key;
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_STR_EQ(movie_track_key(&node.sounds[0], 0)->u.sound.filename, "a.wav");
}

static bool sub_range(void *u, const char *name, f32 *out_start, f32 *out_end) {
    const i32 i = sub_index(name);
    if (i < 0) return false;
    *out_start = 0.0f;
    *out_end = ((SubHost *)u)->range_length + (f32)i;
    return true;
}

static void sub_animate(void *u, const char *name, const MovieAnimContext *context) {
    char line[128];
    snprintf(line, sizeof(line), "animate %s %g dt%g%s;", name, (double)context->time,
             (double)context->dt, context->single_frame ? " single" : "");
    sub_rec((SubHost *)u, line);
}

/* In the editor the Sequence track also animates its subsequence at the
 * parent-relative time, clamped to the end. Override times replace the
 * sequence's own start and end. */
TEST(sequence_track_previews_subsequence_in_the_editor) {
    static MovieSceneNode node;
    SubHost h;
    MovieKey key = sequence_key(1.0f, "intro");
    sub_node(&node, &h);
    node.hooks.sequence_range = sub_range;
    node.hooks.animate_sequence = sub_animate;
    node.editor = true;
    node.dt = 0.1f;
    node.fps = 60.0f;
    ASSERT_EQ(movie_track_add_key(&node.sequence, &key), 0);
    movie_scene_node_animate(&node, 2.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;animate intro 1 dt0.1;");
    movie_scene_node_animate(&node, 3.0f, false, false);
    ASSERT_STR_EQ(h.log, "play intro;animate intro 1 dt0.1;animate intro 2 dt0.1;");
    movie_scene_node_animate(&node, 3.0f, true, false);
    ASSERT_STR_EQ(h.log,
                  "play intro;animate intro 1 dt0.1;animate intro 2 dt0.1;animate intro 2 dt0.1 single;");
    key.u.sequence.override_times = true;
    key.u.sequence.start_time = 1.0f;
    key.u.sequence.end_time = 1.5f;
    ASSERT_TRUE(movie_track_set_key(&node.sequence, 0u, &key));
    movie_scene_node_animate(&node, 2.25f, false, false);
    movie_scene_node_animate(&node, 3.0f, false, false);
    ASSERT_STR_EQ(h.log,
                  "play intro;animate intro 1 dt0.1;animate intro 2 dt0.1;animate intro 2 dt0.1 single;"
                  "animate intro 1.5 dt0.1;animate intro 1.5 dt0.1;");
    node.editor = false;
    movie_scene_node_animate(&node, 2.25f, false, false);
    ASSERT_STR_EQ(h.log,
                  "play intro;animate intro 1 dt0.1;animate intro 2 dt0.1;animate intro 2 dt0.1 single;"
                  "animate intro 1.5 dt0.1;animate intro 1.5 dt0.1;");
}

/* Director tracks use the same type mask: console (13) does not select a
 * camera or set music; Music (14) alone sets the mood. */
TEST(track_mask_filters_director_tracks) {
    static MovieSceneNode node;
    Host h;
    MovieCameraParams cam;
    MovieKey key;
    node_start(&node, &h, &cam);
    node.has_camera = true;
    node.has_console = true;
    node.has_music = true;
    node.hooks.music_enable_events = music_events;
    node.hooks.music_set_mood = music_mood;
    key = select_key(0.0f, "cam_a");
    ASSERT_EQ(movie_track_add_key(&node.camera, &key), 0);
    memset(&key, 0, sizeof(key));
    snprintf(key.u.command, sizeof(key.u.command), "go");
    ASSERT_EQ(movie_track_add_key(&node.console, &key), 0);
    key.time = 1.0f;
    snprintf(key.u.command, sizeof(key.u.command), "later");
    ASSERT_EQ(movie_track_add_key(&node.console, &key), 1);
    key.u.music.type = 0;
    snprintf(key.u.music.mood, sizeof(key.u.music.mood), "calm");
    ASSERT_EQ(movie_track_add_key(&node.music, &key), 0);
    node.track_mask = 1u << 13;
    movie_scene_node_animate(&node, 0.0f, false, false);
    ASSERT_EQ(cam.camera_entity, 0u);
    ASSERT_STR_EQ(h.log, "$go;");
    node.track_mask = 1u << 14;
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "$go;disable;mood calm;");
    ASSERT_EQ(cam.camera_entity, 0u);
    node.track_mask = 0u;
    movie_scene_node_animate(&node, 1.0f, false, false);
    ASSERT_STR_EQ(h.log, "$go;disable;mood calm;$later;");
    ASSERT_EQ(cam.camera_entity, 11u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(camera_track_switches_the_movie_camera);
    RUN_TEST(override_camera_wins_over_the_track);
    RUN_TEST(events_and_console_commands);
    RUN_TEST(goto_track_jumps);
    RUN_TEST(sequence_track_plays_and_stops_sub_sequences);
    RUN_TEST(sequence_keys_override_times_and_do_not_stop);
    RUN_TEST(sequence_track_empty_key_and_loop_length);
    RUN_TEST(activate_sets_the_sequence_key_durations);
    RUN_TEST(music_keys_set_mood_reset_and_loop_duration);
    RUN_TEST(time_warp_clamps_and_resets);
    RUN_TEST(capture_track_starts_ends_and_resets);
    RUN_TEST(scene_sound_keys_create_seek_play_and_stop);
    RUN_TEST(scene_sound_dialog_key_without_a_key_keeps_the_name);
    RUN_TEST(sequence_track_previews_subsequence_in_the_editor);
    RUN_TEST(track_mask_filters_director_tracks);
TEST_MAIN_END()
