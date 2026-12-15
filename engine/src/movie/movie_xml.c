#include "movie_xml.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>

/* The reference AnimParamType and EAnimTrackType values used here. */
#define PARAM_FOV 0
#define PARAM_POS 1
#define PARAM_ROT 2
#define PARAM_SCL 3
#define PARAM_EVENT 4
#define PARAM_VISIBLE 5
#define PARAM_CAMERA 6
#define PARAM_SEQUENCE 13
#define PARAM_CONSOLE 17
#define PARAM_MUSIC 18
#define PARAM_FLOAT_1 19
#define PARAM_TRACKEVENT 22
#define PARAM_SHAKEMULT 27
#define PARAM_DEPTH_OF_FIELD 30
#define PARAM_SOUND1 7
#define PARAM_CHARACTER1 10
#define PARAM_EXPRESSION1 14
#define PARAM_FACE_SEQUENCE 20
#define PARAM_LOOKAT 21
#define PARAM_CAPTURE 34
#define PARAM_NOISE 35
#define PARAM_TIMEWARP 36
#define PARAM_FOCUS_ENTITY 100 /* the camera node's APARAM_USER */
#define TRACK_DEFAULT -1
#define TRACK_BEZIER_FLOAT 4
#define TRACK_POSITION_XYZ 5
#define TRACK_EULER_XYZ 6
#define TRACK_BOOL 7
#define TRACK_EVENT 8
#define TRACK_SELECT 9
#define TRACK_CHARACTER 10
#define TRACK_CONSOLE 13
#define TRACK_MUSIC 14
#define TRACK_CAMERASHAKE 19
#define TRACK_DEPTH_OF_FIELD 20
#define TRACK_SOUND 11
#define TRACK_EXPRESSION 12
#define TRACK_FACESEQ 15
#define TRACK_LOOKAT 16
#define TRACK_TRACKEVENT 17
#define TRACK_SEQUENCE 18
#define TRACK_GOTO 21
#define TRACK_CAPTURE 22
#define TRACK_NOISE 23

typedef struct Loader {
    const BreakXmlDocument *doc;
    MovieXmlSequence *out;
    const char *capture_folder;
} Loader;

static MovieXmlStatus fail(Loader *l, MovieXmlStatus status, const char *format, ...) {
    va_list args;
    if (l->out->error[0] == '\0') {
        va_start(args, format);
        vsnprintf(l->out->error, sizeof(l->out->error), format, args);
        va_end(args);
    }
    return status;
}

/* XmlNode::getAttr: the attribute's string, NULL when absent. */
static const char *attr(const Loader *l, u32 node, const char *name) {
    const u32 count = break_xml_attribute_count(l->doc, node);
    for (u32 i = 0u; i < count; ++i) {
        const char *key = NULL;
        const char *value = NULL;
        if (break_xml_attribute(l->doc, node, i, &key, &value) && strcmp(key, name) == 0) {
            return value;
        }
    }
    return NULL;
}

/* getAttr(int): atoi. */
static bool attr_int(const Loader *l, u32 node, const char *name, i32 *out) {
    const char *v = attr(l, node, name);
    if (!v) return false;
    *out = (i32)atoi(v);
    return true;
}

/* getAttr(float): atof. */
static bool attr_float(const Loader *l, u32 node, const char *name, f32 *out) {
    const char *v = attr(l, node, name);
    if (!v) return false;
    *out = (f32)atof(v);
    return true;
}

/* getAttr(Vec2): sscanf "%f,%f". */
static bool attr_vec2(const Loader *l, u32 node, const char *name, MovieVec2 *out) {
    const char *v = attr(l, node, name);
    float x, y;
    if (!v || sscanf(v, "%f,%f", &x, &y) != 2) return false;
    out->x = x;
    out->y = y;
    return true;
}

/* getAttr(Vec3): sscanf "%f,%f,%f"; getAttr(Quat): "%f,%f,%f,%f" as w, x,
 * y, z. The value is left as it was when the attribute is absent or does not
 * parse. */
static void attr_vec3(const Loader *l, u32 node, const char *name, MovieVec3 *out) {
    const char *v = attr(l, node, name);
    float x, y, z;
    if (v && sscanf(v, "%f,%f,%f", &x, &y, &z) == 3) {
        out->x = x;
        out->y = y;
        out->z = z;
    }
}

static void attr_quat(const Loader *l, u32 node, const char *name, MovieQuat *out) {
    const char *v = attr(l, node, name);
    float w, x, y, z;
    if (v && sscanf(v, "%f,%f,%f,%f", &w, &x, &y, &z) == 4) {
        out->w = w;
        out->x = x;
        out->y = y;
        out->z = z;
    }
}

static bool vec3_finite(MovieVec3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }

/* CAnimEntityNode::Serialize: the node's starting transform. False when a
 * value read is not finite. */
static bool load_entity_transform(const Loader *l, u32 xn, MovieEntityNode *node) {
    attr_vec3(l, xn, "Pos", &node->pos);
    attr_quat(l, xn, "Rotate", &node->rotate);
    attr_vec3(l, xn, "Scale", &node->scale);
    return vec3_finite(node->pos) && vec3_finite(node->scale) && isfinite(node->rotate.w) &&
           isfinite(node->rotate.x) && isfinite(node->rotate.y) && isfinite(node->rotate.z);
}

/* CAnimCameraNode::Serialize: FOV, the depth of field and the two shakes'
 * parameters; both phases are reset. False when a value read is not
 * finite. */
static bool load_camera_shake(const Loader *l, u32 xn, MovieCameraNode *camera) {
    bool finite;
    static const char *const names[2][7] = {
        {"AmplitudeA", "AmplitudeAMult", "FrequencyA", "FrequencyAMult", "NoiseAAmpMult",
         "NoiseAFreqMult", "TimeOffsetA"},
        {"AmplitudeB", "AmplitudeBMult", "FrequencyB", "FrequencyBMult", "NoiseBAmpMult",
         "NoiseBFreqMult", "TimeOffsetB"},
    };
    (void)attr_float(l, xn, "FOV", &camera->fov_degrees);
    attr_vec3(l, xn, "DepthOfField", &camera->dof_value);
    finite = isfinite(camera->fov_degrees) && vec3_finite(camera->dof_value);
    for (u32 i = 0u; i < MOVIE_CAMERA_SHAKE_COUNT; ++i) {
        MovieCameraShake *s = &camera->shake[i];
        attr_vec3(l, xn, names[i][0], &s->amplitude);
        (void)attr_float(l, xn, names[i][1], &s->amplitude_mult);
        attr_vec3(l, xn, names[i][2], &s->frequency);
        (void)attr_float(l, xn, names[i][3], &s->frequency_mult);
        (void)attr_float(l, xn, names[i][4], &s->noise_amp_mult);
        (void)attr_float(l, xn, names[i][5], &s->noise_freq_mult);
        (void)attr_float(l, xn, names[i][6], &s->time_offset);
        s->reset_phase = true;
        finite = finite && vec3_finite(s->amplitude) && isfinite(s->amplitude_mult) &&
                 vec3_finite(s->frequency) && isfinite(s->frequency_mult) &&
                 isfinite(s->noise_amp_mult) && isfinite(s->noise_freq_mult) &&
                 isfinite(s->time_offset);
    }
    return finite;
}

static void copy_string(char *dst, usize size, const char *src) {
    /* strncpy then terminate, as the reference SerializeKey does */
    strncpy(dst, src ? src : "", size);
    dst[size - 1u] = '\0';
}

static void element_children(const Loader *l, u32 node, u32 *out, u32 capacity, u32 *count) {
    u32 n = 0u;
    for (u32 c = break_xml_first_child(l->doc, node); c != BREAK_XML_NONE;
         c = break_xml_next_sibling(l->doc, c)) {
        if (break_xml_kind(l->doc, c) != BREAK_XML_ELEMENT) continue;
        if (n < capacity) out[n] = c;
        n++;
    }
    *count = n;
}

static u32 find_child(const Loader *l, u32 node, const char *name) {
    for (u32 c = break_xml_first_child(l->doc, node); c != BREAK_XML_NONE;
         c = break_xml_next_sibling(l->doc, c)) {
        if (break_xml_kind(l->doc, c) == BREAK_XML_ELEMENT &&
            strcmp(break_xml_name(l->doc, c), name) == 0) {
            return c;
        }
    }
    return BREAK_XML_NONE;
}

/* TAnimSplineTrack<Vec2>::Serialize loading. */
static MovieXmlStatus load_float_track(Loader *l, u32 node, MovieFloatTrack *track) {
    u32 keys[MOVIE_SPLINE_MAX_KEYS];
    u32 count;
    i32 flags = 0;
    MovieVec2 def;
    movie_float_track_init(track);
    (void)attr_int(l, node, "Flags", &flags);
    if (attr_vec2(l, node, "defaultValue", &def)) {
        (void)movie_float_track_set_value(track, def.x, def.y, true);
    }
    movie_float_track_set_flags(track, flags);
    element_children(l, node, keys, MOVIE_SPLINE_MAX_KEYS, &count);
    if (count > MOVIE_SPLINE_MAX_KEYS) return fail(l, MOVIE_XML_OVERLOAD, "float track keys");
    for (u32 i = 0u; i < count; ++i) {
        f32 time;
        MovieVec2 value, ds, dd;
        i32 key_flags = 0;
        if (!attr_float(l, keys[i], "time", &time) || !attr_vec2(l, keys[i], "value", &value) ||
            !attr_vec2(l, keys[i], "ds", &ds) || !attr_vec2(l, keys[i], "dd", &dd)) {
            return fail(l, MOVIE_XML_INVALID, "float key %u: time, value, ds or dd missing", i);
        }
        (void)attr_int(l, keys[i], "flags", &key_flags);
        if (!movie_float_track_load_key(track, time, value, key_flags, ds, dd)) {
            return fail(l, MOVIE_XML_INVALID, "float key %u not finite", i);
        }
    }
    return MOVIE_XML_OK;
}

/* CCompoundSplineTrack::Serialize: one <NewSubTrack> per axis. */
static MovieXmlStatus load_compound(Loader *l, u32 node, MovieFloatTrack tracks[3]) {
    u32 subs[3];
    u32 count;
    element_children(l, node, subs, 3u, &count);
    if (count != 3u) return fail(l, MOVIE_XML_INVALID, "compound track needs 3 sub-tracks");
    for (u32 i = 0u; i < 3u; ++i) {
        MovieXmlStatus status;
        if (strcmp(break_xml_name(l->doc, subs[i]), "NewSubTrack") != 0) {
            /* <SubTrack> is the old TCB float format */
            return fail(l, MOVIE_XML_UNSUPPORTED, "legacy <%s> sub-track",
                        break_xml_name(l->doc, subs[i]));
        }
        status = load_float_track(l, subs[i], &tracks[i]);
        if (status != MOVIE_XML_OK) return status;
    }
    return MOVIE_XML_OK;
}

/* TAnimTrack<KeyType>::Serialize loading with each SerializeKey. */
static MovieXmlStatus load_key_track(Loader *l, u32 node, MovieTrack *track, MovieKeyKind kind) {
    u32 keys[MOVIE_TRACK_MAX_KEYS];
    u32 count;
    i32 flags = 0;
    f32 range_start = 0.0f;
    f32 range_end = 0.0f;
    movie_track_init(track, kind);
    (void)attr_int(l, node, "Flags", &flags);
    movie_track_set_flags(track, flags);
    (void)attr_float(l, node, "StartTime", &range_start);
    (void)attr_float(l, node, "EndTime", &range_end);
    movie_track_set_time_range(track, range_start, range_end);
    element_children(l, node, keys, MOVIE_TRACK_MAX_KEYS, &count);
    if (count > MOVIE_TRACK_MAX_KEYS) return fail(l, MOVIE_XML_OVERLOAD, "track keys");
    for (u32 i = 0u; i < count; ++i) {
        MovieKey key;
        memset(&key, 0, sizeof(key));
        (void)attr_float(l, keys[i], "time", &key.time);
        switch (kind) {
        case MOVIE_KEY_EVENT:
            copy_string(key.u.event.event, sizeof(key.u.event.event), attr(l, keys[i], "event"));
            copy_string(key.u.event.event_value, sizeof(key.u.event.event_value),
                        attr(l, keys[i], "eventValue"));
            copy_string(key.u.event.animation, sizeof(key.u.event.animation),
                        attr(l, keys[i], "anim"));
            key.u.event.duration = 0;
            (void)attr_float(l, keys[i], "length", &key.u.event.duration);
            break;
        case MOVIE_KEY_CONSOLE:
            copy_string(key.u.command, sizeof(key.u.command), attr(l, keys[i], "command"));
            break;
        case MOVIE_KEY_SELECT:
            copy_string(key.u.select.selection, sizeof(key.u.select.selection),
                        attr(l, keys[i], "node"));
            break;
        case MOVIE_KEY_EXPRESSION:
            /* CExprTrack::SerializeKey; absent values keep IExprKey's */
            key.u.expression.amplitude = 1.0f;
            key.u.expression.blend_in = 0.5f;
            key.u.expression.hold = 1.0f;
            key.u.expression.blend_out = 0.5f;
            copy_string(key.u.expression.name, sizeof(key.u.expression.name),
                        attr(l, keys[i], "name"));
            (void)attr_float(l, keys[i], "amp", &key.u.expression.amplitude);
            (void)attr_float(l, keys[i], "blendin", &key.u.expression.blend_in);
            (void)attr_float(l, keys[i], "hold", &key.u.expression.hold);
            (void)attr_float(l, keys[i], "blendout", &key.u.expression.blend_out);
            break;
        case MOVIE_KEY_SOUND: {
            /* CSoundTrack::SerializeKey; absent attributes keep the
             * ISoundKey defaults. The reference turns a voice file name
             * into a dialog key through the sound system; Break keeps the
             * name. */
            i32 flag = 0;
            key.u.sound.volume = 1.0f;
            key.u.sound.pan = 127u;
            key.u.sound.lip_sync = true;
            copy_string(key.u.sound.filename, sizeof(key.u.sound.filename),
                        attr(l, keys[i], "filename"));
            (void)attr_float(l, keys[i], "volume", &key.u.sound.volume);
            if (attr_int(l, keys[i], "pan", &flag)) key.u.sound.pan = (u8)flag;
            (void)attr_float(l, keys[i], "duration", &key.u.sound.duration);
            (void)attr_float(l, keys[i], "InRadius", &key.u.sound.in_radius);
            (void)attr_float(l, keys[i], "OutRadius", &key.u.sound.out_radius);
            if (attr_int(l, keys[i], "Stream", &flag)) key.u.sound.stream = flag != 0;
            if (attr_int(l, keys[i], "Is3D", &flag)) key.u.sound.is_3d = flag != 0;
            if (attr_int(l, keys[i], "Loop", &flag)) key.u.sound.loop = flag != 0;
            if (attr_int(l, keys[i], "Voice", &flag)) key.u.sound.voice = flag != 0;
            if (attr_int(l, keys[i], "LipSync", &flag)) key.u.sound.lip_sync = flag != 0;
            copy_string(key.u.sound.description, sizeof(key.u.sound.description),
                        attr(l, keys[i], "desc"));
            break;
        }
        case MOVIE_KEY_CHARACTER: {
            /* CCharacterTrack::SerializeKey resets these defaults rather
             * than keeping ICharacterKey's 0.2 blend time. */
            i32 flag = 0;
            copy_string(key.u.character.animation, sizeof(key.u.character.animation),
                        attr(l, keys[i], "anim"));
            (void)attr_float(l, keys[i], "length", &key.u.character.duration);
            (void)attr_float(l, keys[i], "blend", &key.u.character.blend_time);
            key.u.character.speed = 1.0f;
            (void)attr_float(l, keys[i], "speed", &key.u.character.speed);
            (void)attr_float(l, keys[i], "start", &key.u.character.start_time);
            key.u.character.loop = attr_int(l, keys[i], "loop", &flag) && flag != 0;
            flag = 0;
            key.u.character.unload = attr_int(l, keys[i], "unload", &flag) && flag != 0;
            flag = 0;
            key.u.character.in_place = attr_int(l, keys[i], "inplace", &flag) && flag != 0;
            break;
        }
        case MOVIE_KEY_CAPTURE: {
            /* CCaptureTrack::SerializeKey over ICaptureKey's defaults. */
            const char *format;
            i32 flag = 0;
            key.u.capture.time_step = 0.033f;
            copy_string(key.u.capture.folder, sizeof(key.u.capture.folder), l->capture_folder);
            format = attr(l, keys[i], "format");
            key.u.capture.format = format && strcmp(format, "jpg") == 0 ? MOVIE_CAPTURE_JPG
                                   : format && strcmp(format, "bmp") == 0 ? MOVIE_CAPTURE_BMP
                                   : format && strcmp(format, "hdr") == 0 ? MOVIE_CAPTURE_HDR
                                                                          : MOVIE_CAPTURE_TGA;
            (void)attr_float(l, keys[i], "duration", &key.u.capture.duration);
            (void)attr_float(l, keys[i], "timeStep", &key.u.capture.time_step);
            copy_string(key.u.capture.folder, sizeof(key.u.capture.folder),
                        attr(l, keys[i], "folder"));
            key.u.capture.once = attr_int(l, keys[i], "once", &flag) && flag != 0;
            break;
        }
        case MOVIE_KEY_MUSIC:
            /* CMusicTrack::SerializeKey: SetMood when type is absent. */
            copy_string(key.u.music.mood, sizeof(key.u.music.mood), attr(l, keys[i], "mood"));
            (void)attr_int(l, keys[i], "type", &key.u.music.type);
            (void)attr_float(l, keys[i], "volramp_time", &key.u.music.time);
            break;
        case MOVIE_KEY_LOOK_AT: {
            /* CLookAtTrack::SerializeKey: "relative" is the additional
             * transforms (false when absent), a missing or out-of-range
             * boneSet (above COUNT; COUNT itself passes, as in the
             * reference) is head and eyes */
            i32 flag = 0;
            i32 bone_set = -1;
            copy_string(key.u.look_at.selection, sizeof(key.u.look_at.selection),
                        attr(l, keys[i], "node"));
            key.u.look_at.allow_additional_transforms =
                attr_int(l, keys[i], "relative", &flag) && flag != 0;
            if (!attr_int(l, keys[i], "boneSet", &bone_set)) bone_set = -1;
            if (bone_set < 0 || bone_set > 3) bone_set = 1;
            key.u.look_at.bone_set = bone_set;
            break;
        }
        case MOVIE_KEY_SEQUENCE: {
            /* CSequenceTrack::SerializeKey: getAttr(bool) is atoi != 0; the
             * start and end times are read only with overridetimes */
            i32 flag = 0;
            copy_string(key.u.sequence.selection, sizeof(key.u.sequence.selection),
                        attr(l, keys[i], "node"));
            key.u.sequence.override_times = attr_int(l, keys[i], "overridetimes", &flag) && flag != 0;
            flag = 0;
            key.u.sequence.do_not_stop = attr_int(l, keys[i], "donotstop", &flag) && flag != 0;
            if (key.u.sequence.override_times) {
                (void)attr_float(l, keys[i], "starttime", &key.u.sequence.start_time);
                (void)attr_float(l, keys[i], "endtime", &key.u.sequence.end_time);
            }
            break;
        }
        case MOVIE_KEY_DISCRETE_FLOAT:
            key.u.discrete_value = -1.0f;
            (void)attr_float(l, keys[i], "value", &key.u.discrete_value);
            (void)attr_int(l, keys[i], "flags", &key.flags);
            break;
        case MOVIE_KEY_BOOL:
        default:
            break;
        }
        if (movie_track_add_key(track, &key) < 0) {
            return fail(l, MOVIE_XML_INVALID, "key %u not finite", i);
        }
    }
    return MOVIE_XML_OK;
}

static MovieXmlStatus load_entity_track(Loader *l, u32 track_node, i32 param, i32 type,
                                        MovieEntityNode *node, MovieCameraNode *camera) {
    MovieEntityNodeTracks *t = &node->tracks;
    switch (param) {
    case PARAM_POS:
        if (type != TRACK_POSITION_XYZ) break;
        t->has_position = true;
        return load_compound(l, track_node, t->position);
    case PARAM_ROT:
        if (type != TRACK_EULER_XYZ) break;
        t->has_rotation = true;
        return load_compound(l, track_node, t->rotation);
    case PARAM_SCL:
        if (type != TRACK_POSITION_XYZ) break;
        t->has_scale = true;
        return load_compound(l, track_node, t->scale);
    case PARAM_VISIBLE:
        if (type != TRACK_BOOL) break;
        t->has_visible = true;
        return load_key_track(l, track_node, &t->visible, MOVIE_KEY_BOOL);
    case PARAM_EVENT:
        if (type != TRACK_EVENT) break;
        t->has_events = true;
        return load_key_track(l, track_node, &t->events, MOVIE_KEY_EVENT);
    case PARAM_SOUND1: {
        i32 index;
        if (type != TRACK_SOUND) break;
        index = movie_entity_node_add_sound_track(node);
        if (index < 0) return fail(l, MOVIE_XML_OVERLOAD, "sound tracks");
        return load_key_track(l, track_node, &t->sounds[index], MOVIE_KEY_SOUND);
    }
    case PARAM_CHARACTER1: {
        i32 index;
        if (camera || type != TRACK_CHARACTER) break;
        index = movie_entity_node_add_character_track(node);
        if (index < 0) return fail(l, MOVIE_XML_OVERLOAD, "character tracks");
        return load_key_track(l, track_node, &t->characters[index], MOVIE_KEY_CHARACTER);
    }
    case PARAM_EXPRESSION1: {
        i32 index;
        if (type != TRACK_EXPRESSION) break;
        index = movie_entity_node_add_expression_track(node);
        if (index < 0) return fail(l, MOVIE_XML_OVERLOAD, "expression tracks");
        return load_key_track(l, track_node, &t->expressions[index], MOVIE_KEY_EXPRESSION);
    }
    case PARAM_FACE_SEQUENCE:
        if (type != TRACK_FACESEQ) break;
        t->has_face = true;
        return load_key_track(l, track_node, &t->face, MOVIE_KEY_SELECT);
    case PARAM_LOOKAT:
        if (type != TRACK_LOOKAT) break;
        t->has_look_at = true;
        return load_key_track(l, track_node, &t->look_at, MOVIE_KEY_LOOK_AT);
    case PARAM_NOISE: {
        u32 subs[4];
        u32 count;
        if (type != TRACK_NOISE) break;
        element_children(l, track_node, subs, 4u, &count);
        if (count != 4u) return fail(l, MOVIE_XML_INVALID, "noise track needs 4 sub-tracks");
        t->has_noise = true;
        for (u32 i = 0u; i < 4u; ++i) {
            MovieXmlStatus status;
            if (strcmp(break_xml_name(l->doc, subs[i]), "NewSubTrack") != 0) {
                return fail(l, MOVIE_XML_UNSUPPORTED, "legacy <%s> sub-track",
                            break_xml_name(l->doc, subs[i]));
            }
            status = load_float_track(l, subs[i], &t->noise[i]);
            if (status != MOVIE_XML_OK) return status;
        }
        return MOVIE_XML_OK;
    }
    case PARAM_SHAKEMULT: {
        u32 subs[4];
        u32 count;
        if (!camera || type != TRACK_CAMERASHAKE) break;
        /* SerializeAnims makes the track with CreateTrackInternal, not the
         * camera node's CreateTrack, so the sub-tracks start at 0 rather
         * than the node's multipliers. */
        element_children(l, track_node, subs, 4u, &count);
        if (count != 4u) return fail(l, MOVIE_XML_INVALID, "shake track needs 4 sub-tracks");
        camera->has_shake_mult = true;
        for (u32 i = 0u; i < 4u; ++i) {
            MovieXmlStatus status;
            if (strcmp(break_xml_name(l->doc, subs[i]), "NewSubTrack") != 0) {
                return fail(l, MOVIE_XML_UNSUPPORTED, "legacy <%s> sub-track",
                            break_xml_name(l->doc, subs[i]));
            }
            status = load_float_track(l, subs[i], &camera->shake_mult[i]);
            if (status != MOVIE_XML_OK) return status;
        }
        return MOVIE_XML_OK;
    }
    case PARAM_DEPTH_OF_FIELD:
        if (!camera || type != TRACK_DEPTH_OF_FIELD) break;
        camera->has_dof = true;
        return load_compound(l, track_node, camera->dof);
    case PARAM_FOCUS_ENTITY:
        if (!camera || type != TRACK_SELECT) break;
        camera->has_focus = true;
        return load_key_track(l, track_node, &camera->focus, MOVIE_KEY_SELECT);
    case PARAM_FOV:
        if (!camera || type != TRACK_BEZIER_FLOAT) break;
        camera->has_fov = true;
        return load_float_track(l, track_node, &camera->fov);
    default:
        break;
    }
    return fail(l, MOVIE_XML_UNSUPPORTED, "track ParamId %d Type %d", param, type);
}

static MovieXmlStatus load_scene_track(Loader *l, u32 track_node, i32 param, i32 type,
                                       MovieSceneNode *scene) {
    switch (param) {
    case PARAM_CAMERA:
        if (type != TRACK_SELECT) break;
        scene->has_camera = true;
        return load_key_track(l, track_node, &scene->camera, MOVIE_KEY_SELECT);
    case PARAM_SOUND1: {
        i32 index;
        if (type != TRACK_SOUND) break;
        index = movie_scene_node_add_sound_track(scene);
        if (index < 0) return fail(l, MOVIE_XML_OVERLOAD, "scene sound tracks");
        return load_key_track(l, track_node, &scene->sounds[index], MOVIE_KEY_SOUND);
    }
    case PARAM_EVENT:
        if (type != TRACK_EVENT) break;
        scene->has_events = true;
        return load_key_track(l, track_node, &scene->events, MOVIE_KEY_EVENT);
    case PARAM_CONSOLE:
        if (type != TRACK_CONSOLE) break;
        scene->has_console = true;
        return load_key_track(l, track_node, &scene->console, MOVIE_KEY_CONSOLE);
    case PARAM_MUSIC:
        if (type != TRACK_MUSIC) break;
        scene->has_music = true;
        return load_key_track(l, track_node, &scene->music, MOVIE_KEY_MUSIC);
    case PARAM_CAPTURE:
        if (type != TRACK_CAPTURE) break;
        scene->has_capture = true;
        return load_key_track(l, track_node, &scene->capture, MOVIE_KEY_CAPTURE);
    case PARAM_TIMEWARP:
        if (type != TRACK_BEZIER_FLOAT) break;
        scene->has_time_warp = true;
        return load_float_track(l, track_node, &scene->time_warp);
    case PARAM_SEQUENCE:
        if (type != TRACK_SEQUENCE) break;
        scene->has_sequence = true;
        return load_key_track(l, track_node, &scene->sequence, MOVIE_KEY_SEQUENCE);
    case PARAM_FLOAT_1:
        if (type != TRACK_GOTO) break;
        scene->has_go_to = true;
        return load_key_track(l, track_node, &scene->go_to, MOVIE_KEY_DISCRETE_FLOAT);
    default:
        break;
    }
    return fail(l, MOVIE_XML_UNSUPPORTED, "director track ParamId %d Type %d", param, type);
}

static MovieXmlStatus load_node(Loader *l, u32 xn, u32 index, i32 type, const MovieXmlHooks *hooks) {
    MovieXmlSequence *out = l->out;
    const char *name = attr(l, xn, "Name");
    u32 tracks[64];
    u32 track_count;
    i32 id = 0;
    (void)attr_int(l, xn, "Id", &id);
    out->node_ids[index] = (u32)id;
    copy_string(out->node_names[index], MOVIE_XML_NAME_SIZE, name);
    out->kinds[index] = (MovieNodeKind)type;
    if (type == MOVIE_NODE_ENTITY) {
        movie_entity_node_init(&out->entities[index], hooks ? &hooks->entity : NULL);
        if (!load_entity_transform(l, xn, &out->entities[index])) {
            return fail(l, MOVIE_XML_INVALID, "node %u transform not finite", index);
        }
    } else if (type == MOVIE_NODE_CAMERA) {
        const u32 entity =
            hooks && hooks->entity_id ? hooks->entity_id(hooks->user, out->node_names[index]) : 0u;
        movie_camera_node_init(&out->cameras[index], out->node_names[index], entity,
                               hooks ? &hooks->camera_entity : NULL,
                               hooks ? hooks->camera_params : NULL);
        if (!load_entity_transform(l, xn, &out->cameras[index].entity)) {
            return fail(l, MOVIE_XML_INVALID, "node %u transform not finite", index);
        }
        if (!load_camera_shake(l, xn, &out->cameras[index])) {
            return fail(l, MOVIE_XML_INVALID, "node %u camera attributes not finite", index);
        }
    } else if (type == MOVIE_NODE_EVENT) {
        movie_event_node_init(&out->events[index]);
    } else if (type == MOVIE_NODE_GROUP) {
        memset(&out->groups[index], 0, sizeof(out->groups[index]));
    } else if (type == MOVIE_NODE_MATERIAL) {
        movie_material_node_init(&out->materials[index], out->node_names[index],
                                 hooks ? &hooks->material : NULL);
    } else if (type == MOVIE_NODE_SCRIPT_VAR) {
        movie_script_var_node_init(&out->script_vars[index], out->node_names[index],
                                   hooks ? &hooks->script_var : NULL);
    } else if (type == MOVIE_NODE_CVAR) {
        movie_cvar_node_init(&out->cvars[index], out->node_names[index],
                             hooks ? &hooks->cvar : NULL);
    } else if (type == MOVIE_NODE_SCENE) {
        MovieSceneNodeHooks scene_hooks;
        memset(&scene_hooks, 0, sizeof(scene_hooks));
        if (hooks) scene_hooks = hooks->scene;
        movie_scene_node_init(&out->scenes[index], &scene_hooks,
                              hooks ? hooks->camera_params : NULL);
    } else {
        return fail(l, MOVIE_XML_UNSUPPORTED, "node Type %d", type);
    }
    element_children(l, xn, tracks, 64u, &track_count);
    if (track_count > 64u) return fail(l, MOVIE_XML_OVERLOAD, "tracks on node %u", index);
    for (u32 i = 0u; i < track_count; ++i) {
        i32 param = -1;
        i32 track_type = TRACK_DEFAULT;
        MovieXmlStatus status;
        (void)attr_int(l, tracks[i], "ParamId", &param);
        (void)attr_int(l, tracks[i], "Type", &track_type);
        if (track_type == TRACK_DEFAULT) {
            /* the reference reads these as its older engine generation's TCB tracks */
            return fail(l, MOVIE_XML_UNSUPPORTED, "legacy track without Type");
        }
        if (type == MOVIE_NODE_SCENE) {
            status = load_scene_track(l, tracks[i], param, track_type, &out->scenes[index]);
        } else if (type == MOVIE_NODE_MATERIAL) {
            /* float parameters are Bezier tracks, the colours compound
             * tracks of three (CreateTrackInternalFloat / Vector) */
            const bool color = movie_material_param_is_color(param);
            MovieMaterialTrack *track = NULL;
            if (movie_material_param_supported(param) &&
                track_type == (color ? TRACK_POSITION_XYZ : TRACK_BEZIER_FLOAT)) {
                track = movie_material_node_add_track(&out->materials[index], param);
                if (!track) return fail(l, MOVIE_XML_OVERLOAD, "material tracks");
            }
            if (!track) {
                return fail(l, MOVIE_XML_UNSUPPORTED, "material track ParamId %d Type %d", param,
                            track_type);
            }
            status = color ? load_compound(l, tracks[i], track->tracks)
                           : load_float_track(l, tracks[i], &track->tracks[0]);
        } else if (type == MOVIE_NODE_GROUP) {
            /* a group has no parameters: the reference CreateTrackInternal
             * finds no param info and drops the track; Break reports it */
            return fail(l, MOVIE_XML_UNSUPPORTED, "group track ParamId %d Type %d", param,
                        track_type);
        } else if (type == MOVIE_NODE_SCRIPT_VAR) {
            if (param != PARAM_FLOAT_1 || track_type != TRACK_BEZIER_FLOAT) {
                return fail(l, MOVIE_XML_UNSUPPORTED, "script var track ParamId %d Type %d",
                            param, track_type);
            }
            out->script_vars[index].has_value = true;
            status = load_float_track(l, tracks[i], &out->script_vars[index].track);
        } else if (type == MOVIE_NODE_EVENT) {
            if (param != PARAM_TRACKEVENT || track_type != TRACK_TRACKEVENT) {
                return fail(l, MOVIE_XML_UNSUPPORTED, "event track ParamId %d Type %d", param,
                            track_type);
            }
            /* CTrackEventTrack::SerializeKey reads event and eventValue */
            status = load_key_track(l, tracks[i], &out->events[index].events, MOVIE_KEY_EVENT);
        } else if (type == MOVIE_NODE_CVAR) {
            /* the one Value track (APARAM_FLOAT_1); CreateTrackInternalFloat
             * makes a Bezier track for any track type but TCB */
            if (param != PARAM_FLOAT_1 || track_type != TRACK_BEZIER_FLOAT) {
                return fail(l, MOVIE_XML_UNSUPPORTED, "cvar track ParamId %d Type %d", param,
                            track_type);
            }
            out->cvars[index].has_value = true;
            status = load_float_track(l, tracks[i], &out->cvars[index].track);
        } else if (type == MOVIE_NODE_CAMERA) {
            status = load_entity_track(l, tracks[i], param, track_type,
                                       &out->cameras[index].entity, &out->cameras[index]);
        } else {
            status = load_entity_track(l, tracks[i], param, track_type, &out->entities[index],
                                       NULL);
        }
        if (status != MOVIE_XML_OK) return status;
    }
    return MOVIE_XML_OK;
}

/* zeroed: out is already all zero (fresh calloc), so the clear is skipped and
 * only the pages the loaded nodes use are touched. */
static MovieXmlStatus load_sequence(const BreakXmlDocument *document, u32 element, u32 id,
                                    const MovieXmlHooks *hooks, MovieXmlSequence *out,
                                    bool zeroed) {
    Loader l = {document, out, hooks ? hooks->capture_folder : NULL};
    u32 nodes_element;
    u32 xnodes[MOVIE_XML_MAX_NODES];
    i32 parent_ids[MOVIE_XML_MAX_NODES];
    u32 node_count;
    u32 loaded = 0u;
    i32 flags = 0;
    f32 start = 0.0f, end = 0.0f;
    if (!out) return MOVIE_XML_INVALID;
    if (!zeroed) memset(out, 0, sizeof(*out));
    if (!document || element == BREAK_XML_NONE ||
        break_xml_kind(document, element) != BREAK_XML_ELEMENT ||
        strcmp(break_xml_name(document, element), "Sequence") != 0) {
        return fail(&l, MOVIE_XML_INVALID, "not a <Sequence> element");
    }
    copy_string(out->name, sizeof(out->name), attr(&l, element, "Name"));
    (void)attr_int(&l, element, "Flags", &flags);
    (void)attr_float(&l, element, "StartTime", &start);
    (void)attr_float(&l, element, "EndTime", &end);
    if (!isfinite(start) || !isfinite(end)) return fail(&l, MOVIE_XML_INVALID, "time range");
    movie_sequence_init(&out->sequence, id, flags, start, end);
    nodes_element = find_child(&l, element, "Nodes");
    if (nodes_element != BREAK_XML_NONE) {
        element_children(&l, nodes_element, xnodes, MOVIE_XML_MAX_NODES, &node_count);
        if (node_count > MOVIE_XML_MAX_NODES) return fail(&l, MOVIE_XML_OVERLOAD, "nodes");
        for (u32 i = 0u; i < node_count; ++i) {
            i32 type;
            MovieXmlStatus status;
            void *node;
            /* nodes without a Type are skipped, as the reference does */
            if (!attr_int(&l, xnodes[i], "Type", &type)) continue;
            status = load_node(&l, xnodes[i], loaded, type, hooks);
            if (status != MOVIE_XML_OK) return status;
            node = type == MOVIE_NODE_ENTITY   ? (void *)&out->entities[loaded]
                   : type == MOVIE_NODE_CAMERA ? (void *)&out->cameras[loaded]
                   : type == MOVIE_NODE_CVAR   ? (void *)&out->cvars[loaded]
                   : type == MOVIE_NODE_EVENT  ? (void *)&out->events[loaded]
                   : type == MOVIE_NODE_SCRIPT_VAR ? (void *)&out->script_vars[loaded]
                   : type == MOVIE_NODE_GROUP  ? (void *)&out->groups[loaded]
                   : type == MOVIE_NODE_MATERIAL ? (void *)&out->materials[loaded]
                                               : (void *)&out->scenes[loaded];
            if (type == MOVIE_NODE_CAMERA) {
                out->camera_list[out->camera_set.count++] = &out->cameras[loaded];
            }
            if (!movie_sequence_add(&out->sequence, (MovieNodeKind)type, node)) {
                return fail(&l, MOVIE_XML_OVERLOAD, "nodes");
            }
            parent_ids[loaded] = 0;
            (void)attr_int(&l, xnodes[i], "ParentNode", &parent_ids[loaded]);
            loaded++;
        }
    }
    /* PostLoad: each loaded ParentNode id becomes the node with that Id
     * (FindNodeById over the loaded nodes; the first with the id) */
    for (u32 i = 0u; i < loaded; ++i) {
        out->parents[i] = -1;
        if (parent_ids[i] == 0) continue;
        for (u32 j = 0u; j < loaded; ++j) {
            if (out->node_ids[j] == (u32)parent_ids[i]) {
                out->parents[i] = (i32)j;
                break;
            }
        }
    }
    {
        /* <Events>: each child's Name, in order */
        const u32 events = find_child(&l, element, "Events");
        if (events != BREAK_XML_NONE) {
            u32 children[MOVIE_XML_MAX_EVENTS];
            u32 count;
            element_children(&l, events, children, MOVIE_XML_MAX_EVENTS, &count);
            if (count > MOVIE_XML_MAX_EVENTS) return fail(&l, MOVIE_XML_OVERLOAD, "events");
            for (u32 i = 0u; i < count; ++i) {
                copy_string(out->event_names[i], MOVIE_EVENT_NAME_SIZE,
                            attr(&l, children[i], "Name"));
            }
            out->event_name_count = count;
        }
    }
    out->camera_set.nodes = out->camera_list;
    for (u32 i = 0u; i < loaded; ++i) {
        if (out->kinds[i] == MOVIE_NODE_SCENE) {
            out->scenes[i].hooks.camera_fov = movie_camera_node_set_fov;
            out->scenes[i].hooks.camera_fov_user = &out->camera_set;
        }
    }
    movie_sequence_deactivate(&out->sequence);
    return MOVIE_XML_OK;
}

MovieXmlStatus movie_xml_load_sequence(const BreakXmlDocument *document, u32 element, u32 id,
                                       const MovieXmlHooks *hooks, MovieXmlSequence *out) {
    return load_sequence(document, element, id, hooks, out, false);
}

struct MovieXmlLibrary {
    MovieXmlSequence *sequences[MOVIE_XML_LIBRARY_MAX];
    u32 count;
};

static bool name_equal_nocase(const char *a, const char *b) {
    for (;; ++a, ++b) {
        const int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return false;
        if (ca == 0) return true;
    }
}

void movie_xml_library_destroy(MovieXmlLibrary *library) {
    if (!library) return;
    for (u32 i = 0u; i < library->count; ++i) free(library->sequences[i]);
    free(library);
}

static void library_error(char *error, usize size, const char *what) {
    if (error && size > 0u) snprintf(error, size, "%s", what);
}

static void sequence_error(char *error, usize size, u32 n, const char *what) {
    if (error && size > 0u) snprintf(error, size, "sequence %u: %s", (unsigned)n, what);
}

MovieXmlStatus movie_xml_library_load(const BreakXmlDocument *document, u32 root,
                                      const MovieXmlHooks *hooks, MovieXmlLibrary **out,
                                      char *error, usize error_size) {
    MovieXmlLibrary *library;
    Loader probe = {document, NULL, NULL};
    u32 children[MOVIE_XML_LIBRARY_MAX * 2u];
    u32 count = 0u;
    u32 next_id = 1u;
    if (error && error_size > 0u) error[0] = '\0';
    if (!out) return MOVIE_XML_INVALID;
    *out = NULL;
    if (!document || root == BREAK_XML_NONE || break_xml_kind(document, root) != BREAK_XML_ELEMENT) {
        library_error(error, error_size, "not an element");
        return MOVIE_XML_INVALID;
    }
    if (strcmp(break_xml_name(document, root), "Sequence") == 0) {
        children[0] = root;
        count = 1u;
    } else {
        const u32 data = find_child(&probe, root, "SequenceData");
        if (data == BREAK_XML_NONE) {
            library_error(error, error_size, "no <SequenceData> or <Sequence>");
            return MOVIE_XML_INVALID;
        }
        element_children(&probe, data, children, MOVIE_XML_LIBRARY_MAX * 2u, &count);
        if (count > MOVIE_XML_LIBRARY_MAX * 2u) {
            library_error(error, error_size, "too many sequences");
            return MOVIE_XML_OVERLOAD;
        }
    }
    library = (MovieXmlLibrary *)calloc(1u, sizeof(*library));
    if (!library) return MOVIE_XML_OVERLOAD;
    for (u32 i = 0u; i < count; ++i) {
        MovieXmlSequence *seq = (MovieXmlSequence *)calloc(1u, sizeof(*seq));
        MovieXmlStatus status;
        if (!seq) {
            movie_xml_library_destroy(library);
            sequence_error(error, error_size, i + 1u, "out of memory");
            return MOVIE_XML_OVERLOAD;
        }
        status = load_sequence(document, children[i], next_id++, hooks, seq, true);
        if (status != MOVIE_XML_OK) {
            sequence_error(error, error_size, i + 1u, seq->error);
            free(seq);
            movie_xml_library_destroy(library);
            return status;
        }
        /* LoadSequence: delete the previous sequence with the same name */
        for (u32 j = 0u; j < library->count; ++j) {
            if (name_equal_nocase(library->sequences[j]->name, seq->name)) {
                free(library->sequences[j]);
                memmove(&library->sequences[j], &library->sequences[j + 1u],
                        (library->count - j - 1u) * sizeof(library->sequences[0]));
                library->count--;
                break;
            }
        }
        if (library->count >= MOVIE_XML_LIBRARY_MAX) {
            free(seq);
            movie_xml_library_destroy(library);
            sequence_error(error, error_size, i + 1u, "too many sequences");
            return MOVIE_XML_OVERLOAD;
        }
        library->sequences[library->count++] = seq;
    }
    *out = library;
    return MOVIE_XML_OK;
}

u32 movie_xml_library_count(const MovieXmlLibrary *library) { return library ? library->count : 0u; }

MovieXmlSequence *movie_xml_library_at(MovieXmlLibrary *library, u32 index) {
    return library && index < library->count ? library->sequences[index] : NULL;
}

MovieXmlSequence *movie_xml_library_find(MovieXmlLibrary *library, const char *name) {
    if (!library || !name) return NULL;
    for (u32 i = 0u; i < library->count; ++i) {
        if (name_equal_nocase(library->sequences[i]->name, name)) return library->sequences[i];
    }
    return NULL;
}

MovieXmlSequence *movie_xml_library_by_id(MovieXmlLibrary *library, u32 id) {
    if (!library) return NULL;
    for (u32 i = 0u; i < library->count; ++i) {
        if (library->sequences[i]->sequence.id == id) return library->sequences[i];
    }
    return NULL;
}
