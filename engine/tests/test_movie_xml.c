/* test_movie_xml.c - loading a Track View sequence from the reference XML
 * layout (CAnimSequence::Serialize and the track Serialize/SerializeKey
 * loading paths) and playing it. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_xml.h>
#include <string.h>

/* The layout the reference editor saves: an entity node with a position
 * track (three NewSubTrack Bezier sub-tracks with time/value/ds/dd/flags) and
 * an event track, a camera node with a FOV track, and a director node with a
 * camera select track and a console track. */
static const char kSequence[] =
    "<Sequence Name=\"intro\" Flags=\"0\" StartTime=\"0\" EndTime=\"2\">"
    " <Nodes>"
    "  <Node Id=\"1\" Type=\"1\" Name=\"door\" Pos=\"0,0,0\" Rotate=\"1,0,0,0\" Scale=\"1,1,1\">"
    "   <Track ParamId=\"1\" Type=\"5\">"
    "    <NewSubTrack Flags=\"0\" defaultValue=\"0,0\">"
    "     <Key time=\"0\" value=\"0,0\" flags=\"0\" ds=\"0,0\" dd=\"0.666667,0\"/>"
    "     <Key time=\"2\" value=\"2,4\" flags=\"0\" ds=\"0.666667,0\" dd=\"0,0\"/>"
    "    </NewSubTrack>"
    "    <NewSubTrack Flags=\"0\" defaultValue=\"0,1.5\"/>"
    "    <NewSubTrack Flags=\"0\" defaultValue=\"0,0\"/>"
    "   </Track>"
    "   <Track ParamId=\"4\" Type=\"8\">"
    "    <Key time=\"1\" event=\"open\" eventValue=\"fast\"/>"
    "   </Track>"
    "  </Node>"
    "  <Node Id=\"2\" Type=\"3\" Name=\"cam1\">"
    "   <Track ParamId=\"0\" Type=\"4\" Flags=\"0\" defaultValue=\"0,75\"/>"
    "  </Node>"
    "  <Node Id=\"3\" Type=\"2\" Name=\"Director\">"
    "   <Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"cam1\"/></Track>"
    "   <Track ParamId=\"17\" Type=\"13\"><Key time=\"0.5\" command=\"r_fog 0\"/></Track>"
    "  </Node>"
    "  <Node Id=\"9\" Name=\"no type is skipped\"/>"
    " </Nodes>"
    "</Sequence>";

typedef struct Host {
    MovieVec3 pos;
    MovieQuat rot;
    MovieVec3 scale;
    char log[256];
} Host;

static void set_pos(void *u, MovieVec3 p) { ((Host *)u)->pos = p; }
static void get_tm(void *u, MovieVec3 *p, MovieQuat *q, MovieVec3 *s) {
    *p = ((Host *)u)->pos;
    *q = ((Host *)u)->rot;
    *s = ((Host *)u)->scale;
}
static void on_event(void *u, const MovieKey *key) {
    Host *h = (Host *)u;
    strncat(h->log, key->u.event.event, sizeof(h->log) - strlen(h->log) - 2u);
    strcat(h->log, "/");
    strncat(h->log, key->u.event.event_value, sizeof(h->log) - strlen(h->log) - 2u);
    strcat(h->log, ";");
}
static void on_console(void *u, const char *command) {
    Host *h = (Host *)u;
    strncat(h->log, command, sizeof(h->log) - strlen(h->log) - 2u);
    strcat(h->log, ";");
}
static u32 entity_id(void *u, const char *name) {
    (void)u;
    return strcmp(name, "cam1") == 0 ? 40u : 0u;
}

/* One loaded sequence (about 140 MB) shared by the tests. */
static MovieXmlSequence loaded;

static BreakXmlDocument *parse(const char *text) {
    const BreakXmlLimits limits = {64u * 1024u, 1024u, 4096u, 16u, 64u * 1024u};
    BreakXmlDocument *doc = break_xml_create(&limits);
    if (doc && break_xml_parse(doc, text, strlen(text)) != BREAK_XML_OK) {
        break_xml_destroy(doc);
        return NULL;
    }
    return doc;
}

TEST(a_reference_layout_sequence_loads_and_plays) {
    static MoviePlayback playback;
    BreakXmlDocument *doc = parse(kSequence);
    Host host;
    MovieCameraParams cam = {0u, 0.0f, false};
    MovieXmlHooks hooks;
    MovieSequence *list[1];
    MovieSequenceSet set;
    MoviePlaybackHooks play_hooks;
    MovieSequenceDesc desc;
    const f32 k = 3.14159265358979323846f / 180.0f;
    ASSERT_NOT_NULL(doc);
    memset(&host, 0, sizeof(host));
    host.rot.w = 1.0f;
    host.scale.x = host.scale.y = host.scale.z = 1.0f;
    memset(&hooks, 0, sizeof(hooks));
    hooks.entity.user = &host;
    hooks.entity.set_position = set_pos;
    hooks.entity.get_transform = get_tm;
    hooks.entity.event = on_event;
    hooks.scene.user = &host;
    hooks.scene.find_entity = entity_id;
    hooks.scene.console = on_console;
    hooks.camera_params = &cam;
    hooks.entity_id = entity_id;
    hooks.user = &host;
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 5u, &hooks, &loaded), MOVIE_XML_OK);
    ASSERT_STR_EQ(loaded.name, "intro");
    ASSERT_EQ(loaded.sequence.node_count, 3u);
    ASSERT_EQ(loaded.kinds[0], MOVIE_NODE_ENTITY);
    ASSERT_EQ(loaded.kinds[1], MOVIE_NODE_CAMERA);
    ASSERT_EQ(loaded.kinds[2], MOVIE_NODE_SCENE);
    ASSERT_EQ(loaded.node_ids[2], 3u);
    ASSERT_STR_EQ(loaded.node_names[1], "cam1");
    ASSERT_EQ(loaded.cameras[1].entity_id, 40u);
    ASSERT_FALSE(loaded.sequence.active);
    ASSERT_EQ(movie_float_track_key_count(&loaded.entities[0].tracks.position[0]), 2u);
    ASSERT_FLOAT_EQ(movie_float_track_key(&loaded.entities[0].tracks.position[0], 1u)->ds.x,
                    0.666667f, 1e-6);

    list[0] = &loaded.sequence;
    set.sequences = list;
    set.count = 1u;
    play_hooks = movie_sequence_playback_hooks(&set);
    movie_playback_init(&playback, &play_hooks);
    desc = movie_sequence_desc(&loaded.sequence);
    ASSERT_TRUE(movie_playback_play(&playback, &desc, false, NAN, NAN));
    movie_playback_update(&playback, 0.75f);
    /* time 0: the director picks cam1 with the FOV track's default 75 */
    ASSERT_EQ(cam.camera_entity, 40u);
    ASSERT_FLOAT_EQ(cam.fov, 75.0f * k, 1e-6);
    /* y comes from the empty sub-track's default value 1.5 */
    ASSERT_FLOAT_EQ(host.pos.x, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(host.pos.y, 1.5f, 0.0);
    movie_playback_update(&playback, 0.75f);
    /* time 0.75: the console key at 0.5 has fired. The loaded keys have
     * flags 0 (default tangents), so the next evaluation's comp_deriv
     * replaces the saved ds/dd with (v1 - v0) / 3 = (2/3, 4/3): both curves
     * are straight lines and x(0.75) = 4 * 0.375 = 1.5. */
    ASSERT_STR_EQ(host.log, "r_fog 0;");
    ASSERT_FLOAT_EQ(host.pos.x, 1.5f, 1e-5);
    movie_playback_update(&playback, 0.75f);
    ASSERT_STR_EQ(host.log, "r_fog 0;open/fast;");
    break_xml_destroy(doc);
}

/* Reported, not guessed: an unported node kind, an unported track, a legacy
 * track without Type, a legacy <SubTrack>, a missing key attribute, and a
 * non-Sequence root. */
TEST(unported_and_malformed_input_is_reported) {
    static const char *const cases[][2] = {
        {"<Sequence><Nodes><Node Type=\"9\"/></Nodes></Sequence>", "node Type 9"},
        {"<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"11\" Type=\"10\"/></Node></Nodes>"
         "</Sequence>",
         "track ParamId 11 Type 10"},
        {"<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"1\"/></Node></Nodes></Sequence>",
         "legacy track without Type"},
        {"<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"1\" Type=\"5\"><SubTrack/>"
         "<SubTrack/><SubTrack/></Track></Node></Nodes></Sequence>",
         "legacy <SubTrack> sub-track"},
        {"<Sequence><Nodes><Node Type=\"3\"><Track ParamId=\"0\" Type=\"4\">"
         "<Key time=\"0\" value=\"0,1\"/></Track></Node></Nodes></Sequence>",
         "float key 0: time, value, ds or dd missing"},
        {"<Nodes/>", "not a <Sequence> element"},
    };
    const MovieXmlStatus expected[] = {MOVIE_XML_UNSUPPORTED, MOVIE_XML_UNSUPPORTED,
                                       MOVIE_XML_UNSUPPORTED, MOVIE_XML_UNSUPPORTED,
                                       MOVIE_XML_INVALID,     MOVIE_XML_INVALID};
    for (u32 i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        BreakXmlDocument *doc = parse(cases[i][0]);
        ASSERT_NOT_NULL(doc);
        ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
                  expected[i]);
        ASSERT_STR_EQ(loaded.error, cases[i][1]);
        break_xml_destroy(doc);
    }
    ASSERT_EQ(movie_xml_load_sequence(NULL, 0u, 1u, NULL, NULL), MOVIE_XML_INVALID);
}

/* Keys saved with UNIFIED (custom) tangent flags keep the saved ds/dd:
 * flags 73 = custom in (1) | custom out (1 << 3) | unify (1 << 6). With
 * dd0 = (1, 0) and ds1 = (1/3, 0) on keys (0, 0) and (1, 3) this is the
 * curve test_movie_spline derives: y(0.75) = 1.5. */
TEST(saved_custom_tangents_are_kept) {
    static const char text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Type=\"3\" Name=\"c\">"
        "<Track ParamId=\"0\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,0\" flags=\"73\" ds=\"1,0\" dd=\"1,0\"/>"
        "<Key time=\"1\" value=\"1,3\" flags=\"73\" ds=\"0.333333,0\" dd=\"0.333333,0\"/>"
        "</Track></Node></Nodes></Sequence>";
    BreakXmlDocument *doc = parse(text);
    f32 v = 0.0f;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded), MOVIE_XML_OK);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.cameras[0].fov, 0.75f, &v));
    ASSERT_FLOAT_EQ(v, 1.5f, 0.01f);
    ASSERT_EQ(movie_float_track_key(&loaded.cameras[0].fov, 0u)->flags, 73);
    break_xml_destroy(doc);
}

/* CAnimEntityNode::Serialize reads the node's starting Pos, Rotate (w,x,y,z)
 * and Scale; a missing or unparsable one keeps the default (scale 1). Camera
 * nodes read it too. */
TEST(entity_node_reads_its_starting_transform) {
    static const char text[] =
        "<Sequence><Nodes>"
        "<Node Type=\"1\" Pos=\"1,2,3\" Rotate=\"0.5,0.1,0.2,0.3\" Scale=\"2,2,2\"/>"
        "<Node Type=\"3\" Name=\"c\" Pos=\"4,5,6\" Scale=\"bad\"/>"
        "</Nodes></Sequence>";
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded), MOVIE_XML_OK);
    ASSERT_FLOAT_EQ(loaded.entities[0].pos.z, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(loaded.entities[0].rotate.w, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(loaded.entities[0].rotate.x, 0.1f, 0.0);
    ASSERT_FLOAT_EQ(loaded.entities[0].rotate.z, 0.3f, 0.0);
    ASSERT_FLOAT_EQ(loaded.entities[0].scale.y, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(loaded.cameras[1].entity.pos.y, 5.0f, 0.0);
    ASSERT_FLOAT_EQ(loaded.cameras[1].entity.scale.x, 1.0f, 0.0);
    break_xml_destroy(doc);
}

/* atof and sscanf("%f") accept nan, inf and out-of-range values; a node
 * attribute that reads as one of them is refused instead of reaching the
 * entity, the view FOV or the shake noise. */
TEST(non_finite_node_attributes_are_refused) {
    static const char *const cases[][2] = {
        {"<Sequence><Nodes><Node Type=\"1\" Pos=\"nan,0,0\"/></Nodes></Sequence>",
         "node 0 transform not finite"},
        {"<Sequence><Nodes><Node Type=\"1\"/><Node Type=\"1\" Rotate=\"1,inf,0,0\"/></Nodes>"
         "</Sequence>",
         "node 1 transform not finite"},
        {"<Sequence><Nodes><Node Type=\"3\" Scale=\"1,1,1e999\"/></Nodes></Sequence>",
         "node 0 transform not finite"},
        {"<Sequence><Nodes><Node Type=\"3\" FOV=\"nan\"/></Nodes></Sequence>",
         "node 0 camera attributes not finite"},
        {"<Sequence><Nodes><Node Type=\"3\" DepthOfField=\"0,-inf,0\"/></Nodes></Sequence>",
         "node 0 camera attributes not finite"},
        {"<Sequence><Nodes><Node Type=\"3\" FrequencyB=\"0,1e999,0\"/></Nodes></Sequence>",
         "node 0 camera attributes not finite"},
        {"<Sequence><Nodes><Node Type=\"3\" TimeOffsetA=\"inf\"/></Nodes></Sequence>",
         "node 0 camera attributes not finite"},
    };
    for (u32 i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        BreakXmlDocument *doc = parse(cases[i][0]);
        ASSERT_NOT_NULL(doc);
        ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
                  MOVIE_XML_INVALID);
        ASSERT_STR_EQ(loaded.error, cases[i][1]);
        break_xml_destroy(doc);
    }
}

/* A camera node's Shake track (ParamId 27, Type 19: four sub-tracks,
 * amplitude A and B, frequency A and B multipliers) and the node's shake
 * attributes (CAnimCameraNode::Serialize). Sub-tracks without a default
 * start at 0, not at the node's multipliers. */
TEST(camera_shake_track_and_attributes_load) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Type=\"3\" Name=\"c\" FOV=\"45\""
        " AmplitudeA=\"1,2,3\" AmplitudeAMult=\"0.5\" FrequencyA=\"4,5,6\" FrequencyAMult=\"2\""
        " NoiseAAmpMult=\"0.25\" NoiseAFreqMult=\"0.75\" TimeOffsetA=\"1.5\""
        " AmplitudeB=\"7,8,9\" AmplitudeBMult=\"3\" TimeOffsetB=\"-2\">"
        "<Track ParamId=\"27\" Type=\"19\">"
        "<NewSubTrack><Key time=\"0\" value=\"0,1\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"2\" value=\"2,1\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
        "<NewSubTrack/><NewSubTrack defaultValue=\"0,4\"/><NewSubTrack/>"
        "</Track></Node></Nodes></Sequence>";
    static const char *const bad[][2] = {
        {"<Sequence><Nodes><Node Type=\"3\"><Track ParamId=\"27\" Type=\"19\">"
         "<NewSubTrack/><NewSubTrack/><NewSubTrack/></Track></Node></Nodes></Sequence>",
         "shake track needs 4 sub-tracks"},
        {"<Sequence><Nodes><Node Type=\"3\"><Track ParamId=\"27\" Type=\"19\">"
         "<NewSubTrack/><SubTrack/><NewSubTrack/><NewSubTrack/></Track></Node></Nodes>"
         "</Sequence>",
         "legacy <SubTrack> sub-track"},
        {"<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"27\" Type=\"19\">"
         "<NewSubTrack/><NewSubTrack/><NewSubTrack/><NewSubTrack/></Track></Node></Nodes>"
         "</Sequence>",
         "track ParamId 27 Type 19"},
    };
    const MovieCameraShake *a, *b;
    f32 v = -1.0f;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded), MOVIE_XML_OK);
    break_xml_destroy(doc);
    a = &loaded.cameras[0].shake[0];
    b = &loaded.cameras[0].shake[1];
    ASSERT_FLOAT_EQ(loaded.cameras[0].fov_degrees, 45.0f, 0.0);
    ASSERT_FLOAT_EQ(a->amplitude.y, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(a->amplitude_mult, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(a->frequency.z, 6.0f, 0.0);
    ASSERT_FLOAT_EQ(a->frequency_mult, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(a->noise_amp_mult, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(a->noise_freq_mult, 0.75f, 0.0);
    ASSERT_FLOAT_EQ(a->time_offset, 1.5f, 0.0);
    ASSERT_TRUE(a->reset_phase);
    ASSERT_FLOAT_EQ(b->amplitude.x, 7.0f, 0.0);
    ASSERT_FLOAT_EQ(b->amplitude_mult, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(b->frequency.x, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(b->time_offset, -2.0f, 0.0);
    ASSERT_TRUE(loaded.cameras[0].has_shake_mult);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.cameras[0].shake_mult[0], 1.0f, &v));
    ASSERT_FLOAT_EQ(v, 1.0f, 1e-6);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.cameras[0].shake_mult[1], 1.0f, &v));
    ASSERT_FLOAT_EQ(v, 0.0f, 0.0);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.cameras[0].shake_mult[2], 1.0f, &v));
    ASSERT_FLOAT_EQ(v, 4.0f, 0.0);
    for (u32 i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        doc = parse(bad[i][0]);
        ASSERT_NOT_NULL(doc);
        ASSERT_TRUE(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded) !=
                    MOVIE_XML_OK);
        ASSERT_STR_EQ(loaded.error, bad[i][1]);
        break_xml_destroy(doc);
    }
}

/* The camera node's depth of field track (ParamId 30, Type 20: focus
 * distance, range, blur sub-tracks), its DepthOfField attribute and the
 * FocusEntity select track (ParamId 100, Type 9). */
TEST(camera_dof_and_focus_tracks_load) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Type=\"3\" Name=\"c\" DepthOfField=\"1,2,3\">"
        "<Track ParamId=\"30\" Type=\"20\">"
        "<NewSubTrack defaultValue=\"0,4\"/><NewSubTrack defaultValue=\"0,0.5\"/>"
        "<NewSubTrack/></Track>"
        "<Track ParamId=\"100\" Type=\"9\"><Key time=\"0.5\" node=\"target\"/></Track>"
        "</Node></Nodes></Sequence>";
    static const char *const bad[][2] = {
        {"<Sequence><Nodes><Node Type=\"3\"><Track ParamId=\"30\" Type=\"20\">"
         "<NewSubTrack/><NewSubTrack/></Track></Node></Nodes></Sequence>",
         "compound track needs 3 sub-tracks"},
        {"<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"30\" Type=\"20\">"
         "<NewSubTrack/><NewSubTrack/><NewSubTrack/></Track></Node></Nodes></Sequence>",
         "track ParamId 30 Type 20"},
        {"<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"100\" Type=\"9\"/></Node></Nodes>"
         "</Sequence>",
         "track ParamId 100 Type 9"},
    };
    MovieKey key;
    f32 v = -1.0f;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded), MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_FLOAT_EQ(loaded.cameras[0].dof_value.y, 2.0f, 0.0);
    ASSERT_TRUE(loaded.cameras[0].has_dof);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.cameras[0].dof[0], 1.0f, &v));
    ASSERT_FLOAT_EQ(v, 4.0f, 0.0);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.cameras[0].dof[1], 1.0f, &v));
    ASSERT_FLOAT_EQ(v, 0.5f, 0.0);
    ASSERT_TRUE(loaded.cameras[0].has_focus);
    ASSERT_EQ(movie_track_active_key(&loaded.cameras[0].focus, 1.0f, &key), 0);
    ASSERT_STR_EQ(key.u.select.selection, "target");
    for (u32 i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        doc = parse(bad[i][0]);
        ASSERT_NOT_NULL(doc);
        ASSERT_TRUE(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded) !=
                    MOVIE_XML_OK);
        ASSERT_STR_EQ(loaded.error, bad[i][1]);
        break_xml_destroy(doc);
    }
}

/* The director's Sequence track (ParamId 13, Type 18): each key's node
 * name, overridetimes with starttime/endtime (0 when absent; ignored and 0
 * without overridetimes) and donotstop. */
TEST(director_sequence_track_loads) {
    static const char text[] =
        "<Sequence EndTime=\"4\"><Nodes><Node Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"13\" Type=\"18\">"
        "<Key time=\"0.5\" node=\"intro\"/>"
        "<Key time=\"1\" node=\"fight\" overridetimes=\"1\" starttime=\"0.25\" endtime=\"2\""
        " donotstop=\"1\"/>"
        "<Key time=\"2\" node=\"end\" starttime=\"3\" endtime=\"4\"/>"
        "<Key time=\"3\" node=\"half\" overridetimes=\"1\" endtime=\"1.5\"/>"
        "</Track></Node></Nodes></Sequence>";
    const MovieKey *k;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded), MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.scenes[0].has_sequence);
    ASSERT_EQ(movie_track_key_count(&loaded.scenes[0].sequence), 4u);
    k = movie_track_key(&loaded.scenes[0].sequence, 0u);
    ASSERT_STR_EQ(k->u.sequence.selection, "intro");
    ASSERT_FALSE(k->u.sequence.override_times);
    ASSERT_FALSE(k->u.sequence.do_not_stop);
    k = movie_track_key(&loaded.scenes[0].sequence, 1u);
    ASSERT_TRUE(k->u.sequence.override_times);
    ASSERT_TRUE(k->u.sequence.do_not_stop);
    ASSERT_FLOAT_EQ(k->u.sequence.start_time, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(k->u.sequence.end_time, 2.0f, 0.0);
    k = movie_track_key(&loaded.scenes[0].sequence, 2u);
    ASSERT_FALSE(k->u.sequence.override_times);
    ASSERT_FLOAT_EQ(k->u.sequence.start_time, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.sequence.end_time, 0.0f, 0.0);
    k = movie_track_key(&loaded.scenes[0].sequence, 3u);
    ASSERT_FLOAT_EQ(k->u.sequence.start_time, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.sequence.end_time, 1.5f, 0.0);
}

/* CMovieSystem::Serialize: every child of <SequenceData> is loaded as a
 * sequence; a later one with the same name (stricmp) replaces the earlier
 * one; FindSequence is case-insensitive. A bare <Sequence> root is one
 * sequence (LoadSequence on a file). Ids follow the load order from 1. */
TEST(sequence_data_loads_a_library) {
    static const char text[] =
        "<Level><SequenceData>"
        "<Sequence Name=\"intro\" EndTime=\"2\"><Nodes><Node Type=\"1\" Name=\"a\"/></Nodes>"
        "</Sequence>"
        "<Sequence Name=\"fight\" Flags=\"8\" EndTime=\"3\"/>"
        "<Sequence Name=\"INTRO\" EndTime=\"5\"/>"
        "</SequenceData></Level>";
    MovieXmlLibrary *library = NULL;
    MovieXmlSequence *found;
    char error[160];
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                     sizeof(error)),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_NOT_NULL(library);
    ASSERT_EQ(movie_xml_library_count(library), 2u);
    found = movie_xml_library_find(library, "Fight");
    ASSERT_NOT_NULL(found);
    ASSERT_STR_EQ(found->name, "fight");
    ASSERT_EQ(found->sequence.flags, 8);
    ASSERT_EQ(found->sequence.id, 2u);
    found = movie_xml_library_find(library, "intro");
    ASSERT_NOT_NULL(found);
    ASSERT_STR_EQ(found->name, "INTRO");
    ASSERT_FLOAT_EQ(found->sequence.range_end, 5.0f, 0.0);
    ASSERT_EQ(found->sequence.id, 3u);
    ASSERT_TRUE(movie_xml_library_find(library, "nope") == NULL);
    ASSERT_TRUE(movie_xml_library_at(library, 0u) == movie_xml_library_find(library, "fight"));
    ASSERT_TRUE(movie_xml_library_at(library, 1u) == found);
    ASSERT_TRUE(movie_xml_library_at(library, 2u) == NULL);
    ASSERT_TRUE(movie_xml_library_by_id(library, 3u) == found);
    ASSERT_TRUE(movie_xml_library_by_id(library, 1u) == NULL);
    movie_xml_library_destroy(library);
}

/* A bare <Sequence> is a library of one; a failing child stops the load
 * (the reference returns at the first failed LoadSequence) and reports its
 * error; a root with neither is invalid. */
TEST(sequence_library_single_root_and_errors) {
    MovieXmlLibrary *library = NULL;
    char error[160];
    BreakXmlDocument *doc = parse("<Sequence Name=\"solo\" EndTime=\"1\"/>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                     sizeof(error)),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(movie_xml_library_count(library), 1u);
    ASSERT_NOT_NULL(movie_xml_library_find(library, "SOLO"));
    movie_xml_library_destroy(library);
    library = NULL;
    doc = parse("<Level><SequenceData><Sequence Name=\"a\"/>"
                "<Sequence Name=\"b\"><Nodes><Node Type=\"9\"/></Nodes></Sequence>"
                "</SequenceData></Level>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                     sizeof(error)),
              MOVIE_XML_UNSUPPORTED);
    ASSERT_TRUE(library == NULL);
    ASSERT_STR_EQ(error, "sequence 2: node Type 9");
    break_xml_destroy(doc);
    doc = parse("<Level><Other/></Level>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                     sizeof(error)),
              MOVIE_XML_INVALID);
    ASSERT_STR_EQ(error, "no <SequenceData> or <Sequence>");
    break_xml_destroy(doc);
    ASSERT_EQ(movie_xml_library_load(NULL, 0u, NULL, &library, error, sizeof(error)),
              MOVIE_XML_INVALID);
    movie_xml_library_destroy(NULL);
}

/* Ids keep counting after a replacement: replacing the first of three
 * sequences gives the new one id 4, not a reused id. The list holds at most
 * MOVIE_XML_LIBRARY_MAX sequences: one more is OVERLOAD and nothing is
 * kept; exactly that many load, and at() stops at the count. */
TEST(sequence_library_ids_and_capacity) {
    static char text[8192];
    MovieXmlLibrary *library = NULL;
    MovieXmlSequence *found;
    char error[160];
    usize used;
    BreakXmlDocument *doc =
        parse("<L><SequenceData><Sequence Name=\"a\"/><Sequence Name=\"b\"/>"
              "<Sequence Name=\"c\"/><Sequence Name=\"A\"/></SequenceData></L>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                     sizeof(error)),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(movie_xml_library_count(library), 3u);
    found = movie_xml_library_find(library, "a");
    ASSERT_EQ(found->sequence.id, 4u);
    ASSERT_TRUE(movie_xml_library_at(library, 2u) == found);
    ASSERT_EQ(movie_xml_library_at(library, 0u)->sequence.id, 2u);
    movie_xml_library_destroy(library);
    /* a, A, b: the replacement leaves one sequence, and b is still id 3 */
    library = NULL;
    doc = parse("<L><SequenceData><Sequence Name=\"a\"/><Sequence Name=\"A\"/>"
                "<Sequence Name=\"b\"/></SequenceData></L>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                     sizeof(error)),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(movie_xml_library_find(library, "a")->sequence.id, 2u);
    ASSERT_EQ(movie_xml_library_find(library, "b")->sequence.id, 3u);
    movie_xml_library_destroy(library);
    for (u32 n = MOVIE_XML_LIBRARY_MAX; n <= MOVIE_XML_LIBRARY_MAX + 1u; ++n) {
        library = NULL;
        used = (usize)snprintf(text, sizeof(text), "<L><SequenceData>");
        for (u32 i = 0u; i < n; ++i) {
            used += (usize)snprintf(text + used, sizeof(text) - used, "<Sequence Name=\"s%u\"/>",
                                    (unsigned)i);
        }
        (void)snprintf(text + used, sizeof(text) - used, "</SequenceData></L>");
        doc = parse(text);
        ASSERT_NOT_NULL(doc);
        if (n == MOVIE_XML_LIBRARY_MAX) {
            ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                             sizeof(error)),
                      MOVIE_XML_OK);
            ASSERT_EQ(movie_xml_library_count(library), MOVIE_XML_LIBRARY_MAX);
            ASSERT_NOT_NULL(movie_xml_library_at(library, MOVIE_XML_LIBRARY_MAX - 1u));
            ASSERT_TRUE(movie_xml_library_at(library, MOVIE_XML_LIBRARY_MAX) == NULL);
            movie_xml_library_destroy(library);
        } else {
            ASSERT_EQ(movie_xml_library_load(doc, break_xml_root(doc), NULL, &library, error,
                                             sizeof(error)),
                      MOVIE_XML_OVERLOAD);
            ASSERT_TRUE(library == NULL);
            ASSERT_STR_EQ(error, "sequence 33: too many sequences");
        }
        break_xml_destroy(doc);
    }
}

typedef struct CVarHost {
    f32 fog;
    u32 sets;
} CVarHost;

static bool host_get_cvar(void *user, const char *name, f32 *out) {
    if (strcmp(name, "r_fog") != 0) return false;
    *out = ((CVarHost *)user)->fog;
    return true;
}

static bool host_set_cvar(void *user, const char *name, f32 value) {
    if (strcmp(name, "r_fog") != 0) return false;
    ((CVarHost *)user)->fog = value;
    ((CVarHost *)user)->sets++;
    return true;
}

/* A console variable node (Type 4) named after the variable, with its
 * Value track (ParamId 19, Type 4): it reads the variable when it loads,
 * sets it while the sequence animates, widens the time range with its
 * keys, and any other track is refused. */
TEST(cvar_node_loads_and_drives_its_variable) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"4\" Name=\"r_fog\">"
        "<Track ParamId=\"19\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,0\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"3\" value=\"3,6\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "</Nodes></Sequence>";
    static const char *const bad[][2] = {
        {"<Sequence><Nodes><Node Type=\"4\" Name=\"v\"><Track ParamId=\"1\" Type=\"4\"/>"
         "</Node></Nodes></Sequence>",
         "cvar track ParamId 1 Type 4"},
        {"<Sequence><Nodes><Node Type=\"4\" Name=\"v\"><Track ParamId=\"19\" Type=\"1\"/>"
         "</Node></Nodes></Sequence>",
         "cvar track ParamId 19 Type 1"},
    };
    CVarHost host = {0.25f, 0u};
    MovieXmlHooks hooks;
    MovieAnimContext context;
    BreakXmlDocument *doc = parse(text);
    memset(&hooks, 0, sizeof(hooks));
    hooks.cvar.user = &host;
    hooks.cvar.get = host_get_cvar;
    hooks.cvar.set = host_set_cvar;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, &hooks, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.kinds[0], MOVIE_NODE_CVAR);
    ASSERT_FLOAT_EQ(loaded.cvars[0].value, 0.25f, 0.0);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 3.0f, 0.0);
    memset(&context, 0, sizeof(context));
    context.time = 3.0f;
    movie_sequence_animate(&loaded.sequence, &context);
    ASSERT_EQ(host.sets, 1u);
    ASSERT_FLOAT_EQ(host.fog, 6.0f, 1e-5);
    /* the deactivate resets the node, so the same value is set again */
    movie_sequence_activate(&loaded.sequence);
    movie_sequence_deactivate(&loaded.sequence);
    movie_sequence_animate(&loaded.sequence, &context);
    ASSERT_EQ(host.sets, 2u);
    for (u32 i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        doc = parse(bad[i][0]);
        ASSERT_NOT_NULL(doc);
        ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
                  MOVIE_XML_UNSUPPORTED);
        ASSERT_STR_EQ(loaded.error, bad[i][1]);
        break_xml_destroy(doc);
    }
}

static char g_track_events[256];
static void collect_track_event(void *user, u32 sequence, const char *event, const char *value) {
    (void)user;
    (void)sequence;
    strncat(g_track_events, event, sizeof(g_track_events) - strlen(g_track_events) - 1u);
    strncat(g_track_events, ":", sizeof(g_track_events) - strlen(g_track_events) - 1u);
    strncat(g_track_events, value, sizeof(g_track_events) - strlen(g_track_events) - 1u);
    strncat(g_track_events, ";", sizeof(g_track_events) - strlen(g_track_events) - 1u);
}

/* An event node (Type 7) with its Track Event track (ParamId 22, Type 17):
 * keys keep event and eventValue; the sequence's <Events> list is read in
 * order (CAnimSequence::Serialize). Any other track on the node is
 * refused. */
TEST(event_node_and_sequence_events_load) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"7\" Name=\"Events\">"
        "<Track ParamId=\"22\" Type=\"17\">"
        "<Key time=\"0.5\" event=\"alarm\" eventValue=\"on\"/>"
        "<Key time=\"1\" event=\"alarm\" eventValue=\"off\"/></Track></Node></Nodes>"
        "<Events><Event Name=\"alarm\"/><Event Name=\"lights\"/></Events></Sequence>";
    MovieAnimContext context;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.kinds[0], MOVIE_NODE_EVENT);
    ASSERT_EQ(movie_track_key_count(&loaded.events[0].events), 2u);
    ASSERT_EQ(loaded.event_name_count, 2u);
    ASSERT_STR_EQ(loaded.event_names[0], "alarm");
    ASSERT_STR_EQ(loaded.event_names[1], "lights");
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
    g_track_events[0] = '\0';
    movie_sequence_set_track_event_listener(&loaded.sequence, collect_track_event, NULL);
    memset(&context, 0, sizeof(context));
    context.time = 0.5f;
    movie_sequence_animate(&loaded.sequence, &context);
    context.time = 1.5f;
    movie_sequence_animate(&loaded.sequence, &context);
    ASSERT_STR_EQ(g_track_events, "alarm:on;alarm:off;");
    doc = parse("<Sequence><Nodes><Node Type=\"7\"><Track ParamId=\"4\" Type=\"8\"/></Node>"
                "</Nodes></Sequence>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    ASSERT_STR_EQ(loaded.error, "event track ParamId 4 Type 8");
    break_xml_destroy(doc);
    doc = parse("<Sequence><Nodes><Node Type=\"7\"><Track ParamId=\"22\" Type=\"8\"/></Node>"
                "</Nodes></Sequence>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    ASSERT_STR_EQ(loaded.error, "event track ParamId 22 Type 8");
    break_xml_destroy(doc);
}

static char g_script_log[256];
static void script_global(void *user, const char *name, f32 value) {
    char line[96];
    (void)user;
    snprintf(line, sizeof(line), "%s=%g;", name, (double)value);
    strncat(g_script_log, line, sizeof(g_script_log) - strlen(g_script_log) - 1u);
}

/* A script variable node (Type 5) with its Value track (ParamId 19, Type
 * 4) sets its global while the sequence animates; other tracks are refused
 * and its keys widen the time range. */
TEST(script_var_node_loads_and_sets_its_global) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"5\" Name=\"g_speed\">"
        "<Track ParamId=\"19\" Type=\"4\"><Key time=\"0\" value=\"0,1\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"2\" value=\"2,1\" ds=\"0,0\" dd=\"0,0\"/></Track></Node></Nodes></Sequence>";
    MovieXmlHooks hooks;
    MovieAnimContext context;
    BreakXmlDocument *doc = parse(text);
    memset(&hooks, 0, sizeof(hooks));
    hooks.script_var.set_global = script_global;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, &hooks, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.kinds[0], MOVIE_NODE_SCRIPT_VAR);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 2.0f, 0.0);
    g_script_log[0] = '\0';
    memset(&context, 0, sizeof(context));
    context.time = 1.0f;
    movie_sequence_animate(&loaded.sequence, &context);
    movie_sequence_animate(&loaded.sequence, &context);
    ASSERT_STR_EQ(g_script_log, "g_speed=1;");
    movie_sequence_activate(&loaded.sequence);
    movie_sequence_deactivate(&loaded.sequence);
    movie_sequence_animate(&loaded.sequence, &context);
    ASSERT_STR_EQ(g_script_log, "g_speed=1;g_speed=1;");
    doc = parse("<Sequence><Nodes><Node Type=\"5\" Name=\"v\"><Track ParamId=\"19\" Type=\"8\"/>"
                "</Node></Nodes></Sequence>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    ASSERT_STR_EQ(loaded.error, "script var track ParamId 19 Type 8");
    break_xml_destroy(doc);
}

/* A group node (Type 8) has no tracks and does nothing when animated; any
 * node's ParentNode id is resolved to the node with that Id after all
 * nodes load (CAnimNode::PostLoad), 0 / unknown ids leave it without a
 * parent. Ids of nodes skipped for having no Type do not resolve. */
TEST(group_nodes_and_parent_links_load) {
    static const char text[] =
        "<Sequence EndTime=\"1\"><Nodes>"
        "<Node Id=\"10\" Type=\"1\" Name=\"a\" ParentNode=\"12\"/>"
        "<Node Id=\"11\" Name=\"untyped\"/>"
        "<Node Id=\"12\" Type=\"8\" Name=\"Folder\" ParentNode=\"13\"/>"
        "<Node Id=\"13\" Type=\"8\" Name=\"Root\"/>"
        "<Node Id=\"14\" Type=\"1\" Name=\"b\" ParentNode=\"11\"/>"
        "<Node Id=\"15\" Type=\"1\" Name=\"c\" ParentNode=\"99\"/>"
        "</Nodes></Sequence>";
    MovieAnimContext context;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.sequence.node_count, 5u);
    ASSERT_EQ(loaded.kinds[1], MOVIE_NODE_GROUP);
    ASSERT_EQ(loaded.kinds[2], MOVIE_NODE_GROUP);
    /* node indices: a 0, Folder 1, Root 2, b 3, c 4 */
    ASSERT_EQ(loaded.parents[0], 1);
    ASSERT_EQ(loaded.parents[1], 2);
    ASSERT_EQ(loaded.parents[2], -1);
    ASSERT_EQ(loaded.parents[3], -1);
    ASSERT_EQ(loaded.parents[4], -1);
    memset(&context, 0, sizeof(context));
    movie_sequence_animate(&loaded.sequence, &context);
    movie_sequence_activate(&loaded.sequence);
    movie_sequence_deactivate(&loaded.sequence);
    movie_sequence_reset(&loaded.sequence, true);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
    doc = parse("<Sequence><Nodes><Node Type=\"8\"><Track ParamId=\"1\" Type=\"5\"/></Node>"
                "</Nodes></Sequence>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    ASSERT_STR_EQ(loaded.error, "group track ParamId 1 Type 5");
    break_xml_destroy(doc);
}

/* ParentNode="0" is no parent even when a node has Id 0 (the reference
 * only resolves a non-zero loaded id); with two nodes of the same Id the
 * first one is the parent (FindNodeById stops at the first). */
TEST(parent_links_skip_zero_and_take_the_first_id) {
    static const char text[] =
        "<Sequence><Nodes>"
        "<Node Id=\"0\" Type=\"8\" Name=\"zero\"/>"
        "<Node Id=\"5\" Type=\"8\" Name=\"first\"/>"
        "<Node Id=\"5\" Type=\"8\" Name=\"second\"/>"
        "<Node Id=\"6\" Type=\"1\" Name=\"a\" ParentNode=\"0\"/>"
        "<Node Id=\"7\" Type=\"1\" Name=\"b\" ParentNode=\"5\"/>"
        "</Nodes></Sequence>";
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.parents[3], -1);
    ASSERT_EQ(loaded.parents[4], 1);
}

static char g_material_log[256];
static bool material_find(void *user, const char *name, i32 sub, u32 *out) {
    (void)user;
    (void)sub;
    *out = 1u;
    return strcmp(name, "Glass") == 0;
}
static void material_float(void *user, const char *name, i32 sub, MovieMaterialParam param,
                           u32 index, f32 value) {
    char line[64];
    (void)user;
    (void)name;
    (void)sub;
    snprintf(line, sizeof(line), "%d[%u]=%g;", (int)param, (unsigned)index, (double)value);
    strncat(g_material_log, line, sizeof(g_material_log) - strlen(g_material_log) - 1u);
}
static void material_color(void *user, const char *name, i32 sub, MovieMaterialParam param,
                           MovieVec3 v) {
    char line[64];
    (void)user;
    (void)name;
    (void)sub;
    snprintf(line, sizeof(line), "%d=%g,%g,%g;", (int)param, (double)v.x, (double)v.y,
             (double)v.z);
    strncat(g_material_log, line, sizeof(g_material_log) - strlen(g_material_log) - 1u);
}

/* A material node (Type 6): float parameters are Bezier tracks (Type 4),
 * colours compound tracks of three sub-tracks (Type 5); unsupported
 * parameters and track types are refused, the keys widen the range. */
TEST(material_node_loads_and_animates) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"6\" Name=\"Glass\">"
        "<Track ParamId=\"101\" Type=\"4\"><Key time=\"0\" value=\"0,1\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"2\" value=\"2,1\" ds=\"0,0\" dd=\"0,0\"/></Track>"
        "<Track ParamId=\"103\" Type=\"5\"><NewSubTrack defaultValue=\"0,0.25\"/>"
        "<NewSubTrack/><NewSubTrack defaultValue=\"0,1\"/></Track>"
        "<Track ParamId=\"200\" Type=\"4\" defaultValue=\"0,3\"/>"
        "</Node></Nodes></Sequence>";
    static const char *const bad[][2] = {
        {"<Sequence><Nodes><Node Type=\"6\" Name=\"m\"><Track ParamId=\"107\" Type=\"4\"/>"
         "</Node></Nodes></Sequence>",
         "material track ParamId 107 Type 4"},
        {"<Sequence><Nodes><Node Type=\"6\" Name=\"m\"><Track ParamId=\"101\" Type=\"5\"/>"
         "</Node></Nodes></Sequence>",
         "material track ParamId 101 Type 5"},
        {"<Sequence><Nodes><Node Type=\"6\" Name=\"m\"><Track ParamId=\"104\" Type=\"4\"/>"
         "</Node></Nodes></Sequence>",
         "material track ParamId 104 Type 4"},
    };
    MovieXmlHooks hooks;
    MovieAnimContext context;
    BreakXmlDocument *doc = parse(text);
    memset(&hooks, 0, sizeof(hooks));
    hooks.material.find = material_find;
    hooks.material.set_float = material_float;
    hooks.material.set_color = material_color;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, &hooks, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.kinds[0], MOVIE_NODE_MATERIAL);
    ASSERT_EQ(loaded.materials[0].track_count, 3u);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 2.0f, 0.0);
    g_material_log[0] = '\0';
    memset(&context, 0, sizeof(context));
    context.time = 1.0f;
    movie_sequence_animate(&loaded.sequence, &context);
    ASSERT_STR_EQ(g_material_log, "101[0]=1;103=0.25,0,1;200[0]=3;");
    for (u32 i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        doc = parse(bad[i][0]);
        ASSERT_NOT_NULL(doc);
        ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
                  MOVIE_XML_UNSUPPORTED);
        ASSERT_STR_EQ(loaded.error, bad[i][1]);
        break_xml_destroy(doc);
    }
}

/* The entity Noise track (ParamId 35, Type 23: four sub-tracks) loads on
 * entity and camera nodes and widens the time range; a wrong sub-track
 * count is invalid. */
TEST(entity_noise_track_loads) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"1\" Name=\"e\"><Track ParamId=\"35\" Type=\"23\">"
        "<NewSubTrack><Key time=\"0\" value=\"0,1\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"3\" value=\"3,1\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
        "<NewSubTrack defaultValue=\"0,2\"/><NewSubTrack/><NewSubTrack/></Track></Node>"
        "<Node Type=\"3\" Name=\"c\"><Track ParamId=\"35\" Type=\"23\"><NewSubTrack/>"
        "<NewSubTrack/><NewSubTrack/><NewSubTrack/></Track></Node></Nodes></Sequence>";
    f32 v = -1.0f;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.entities[0].tracks.has_noise);
    ASSERT_TRUE(movie_float_track_get_value(&loaded.entities[0].tracks.noise[1], 1.0f, &v));
    ASSERT_FLOAT_EQ(v, 2.0f, 0.0);
    ASSERT_TRUE(loaded.cameras[1].entity.tracks.has_noise);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 3.0f, 0.0);
    doc = parse("<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"35\" Type=\"23\">"
                "<NewSubTrack/></Track></Node></Nodes></Sequence>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_INVALID);
    ASSERT_STR_EQ(loaded.error, "noise track needs 4 sub-tracks");
    break_xml_destroy(doc);
}

/* The LookAt track (ParamId 21, Type 16): node, relative (additional
 * transforms, false when absent) and boneSet (missing or out of range ->
 * head and eyes; the reference lets the COUNT value 3 through). */
TEST(look_at_track_loads) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"1\" Name=\"e\"><Track ParamId=\"21\" Type=\"16\">"
        "<Key time=\"0\" node=\"a\"/><Key time=\"1\" node=\"b\" relative=\"1\" boneSet=\"2\"/>"
        "<Key time=\"2\" node=\"c\" boneSet=\"7\"/><Key time=\"3\" node=\"d\" boneSet=\"3\"/>"
        "<Key time=\"4\" node=\"e\" boneSet=\"-1\"/></Track></Node></Nodes></Sequence>";
    static const i32 sets[5] = {1, 2, 1, 3, 1};
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.entities[0].tracks.has_look_at);
    ASSERT_EQ(movie_track_key_count(&loaded.entities[0].tracks.look_at), 5u);
    for (u32 i = 0u; i < 5u; ++i) {
        const MovieKey *k = movie_track_key(&loaded.entities[0].tracks.look_at, i);
        ASSERT_EQ(k->u.look_at.bone_set, sets[i]);
        ASSERT_EQ(k->u.look_at.allow_additional_transforms, i == 1u);
    }
    ASSERT_STR_EQ(movie_track_key(&loaded.entities[0].tracks.look_at, 1u)->u.look_at.selection,
                  "b");
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 4.0f, 0.0);
}

/* Sound tracks (ParamId 7, Type 11; several per node) read every
 * ISoundKey attribute (CSoundTrack::SerializeKey); a missing attribute
 * keeps the key default (volume 1, pan 127, LipSync true). */
TEST(sound_tracks_load) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"1\" Name=\"e\">"
        "<Track ParamId=\"7\" Type=\"11\" StartTime=\"0\" EndTime=\"6\"><Key time=\"0.5\" filename=\"a.wav\" volume=\"0.5\""
        " pan=\"10\" duration=\"2\" InRadius=\"1\" OutRadius=\"9\" Stream=\"1\" Is3D=\"1\""
        " Loop=\"1\" Voice=\"1\" LipSync=\"0\" desc=\"hello\"/></Track>"
        "<Track ParamId=\"7\" Type=\"11\"><Key time=\"1\" filename=\"b.wav\"/></Track>"
        "</Node></Nodes></Sequence>";
    const MovieKey *k;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.entities[0].tracks.sound_count, 2u);
    k = movie_track_key(&loaded.entities[0].tracks.sounds[0], 0u);
    ASSERT_STR_EQ(k->u.sound.filename, "a.wav");
    ASSERT_FLOAT_EQ(k->u.sound.volume, 0.5f, 0.0);
    ASSERT_EQ(k->u.sound.pan, 10u);
    ASSERT_FLOAT_EQ(k->u.sound.duration, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.sound.in_radius, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.sound.out_radius, 9.0f, 0.0);
    ASSERT_TRUE(k->u.sound.stream);
    ASSERT_TRUE(k->u.sound.is_3d);
    ASSERT_TRUE(k->u.sound.loop);
    ASSERT_TRUE(k->u.sound.voice);
    ASSERT_FALSE(k->u.sound.lip_sync);
    ASSERT_STR_EQ(k->u.sound.description, "hello");
    ASSERT_FLOAT_EQ(loaded.entities[0].tracks.sounds[0].range_start, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(loaded.entities[0].tracks.sounds[0].range_end, 6.0f, 0.0);
    k = movie_track_key(&loaded.entities[0].tracks.sounds[1], 0u);
    ASSERT_FLOAT_EQ(k->u.sound.volume, 1.0f, 0.0);
    ASSERT_EQ(k->u.sound.pan, 127u);
    ASSERT_TRUE(k->u.sound.lip_sync);
    ASSERT_FALSE(k->u.sound.loop);
    /* the key end (time + duration) widens the range: 0.5 + 2 */
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
}

/* Expression tracks (ParamId 14, Type 12): name, amp, blendin, hold,
 * blendout, absent ones keep the IExprKey defaults (1, 0.5, 1, 0.5). */
TEST(expression_tracks_load) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"1\" Name=\"e\">"
        "<Track ParamId=\"14\" Type=\"12\"><Key time=\"0.5\" name=\"smile\" amp=\"0.25\""
        " blendin=\"0.1\" hold=\"2\" blendout=\"0.3\"/><Key time=\"1\" name=\"blink\"/></Track>"
        "</Node></Nodes></Sequence>";
    const MovieKey *k;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.entities[0].tracks.expression_count, 1u);
    k = movie_track_key(&loaded.entities[0].tracks.expressions[0], 0u);
    ASSERT_STR_EQ(k->u.expression.name, "smile");
    ASSERT_FLOAT_EQ(k->u.expression.amplitude, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(k->u.expression.blend_in, 0.1f, 0.0);
    ASSERT_FLOAT_EQ(k->u.expression.hold, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.expression.blend_out, 0.3f, 0.0);
    k = movie_track_key(&loaded.entities[0].tracks.expressions[0], 1u);
    ASSERT_FLOAT_EQ(k->u.expression.amplitude, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.expression.blend_in, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(k->u.expression.hold, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.expression.blend_out, 0.5f, 0.0);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
}

TEST(face_sequence_track_loads) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"1\" Name=\"e\">"
        "<Track ParamId=\"20\" Type=\"15\"><Key time=\"0.5\" node=\"talk\"/>"
        "<Key time=\"2\" node=\"nod\"/></Track></Node></Nodes></Sequence>";
    static const char wrong_type[] =
        "<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"20\" Type=\"16\"/></Node></Nodes>"
        "</Sequence>";
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.entities[0].tracks.has_face);
    ASSERT_EQ(movie_track_key_count(&loaded.entities[0].tracks.face), 2u);
    ASSERT_STR_EQ(movie_track_key(&loaded.entities[0].tracks.face, 1u)->u.select.selection, "nod");
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 2.0f, 0.0);
    doc = parse(wrong_type);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
}

/* Character tracks (ParamId 10, Type 10; several per node) read every
 * ICharacterKey attribute. SerializeKey resets the defaults to length,
 * blend and start 0, speed 1 and all flags false; the track reads its own
 * time range for looping keys. ParamId 11/12 are legacy-only parameters. */
TEST(character_tracks_load) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"1\" Name=\"e\">"
        "<Track ParamId=\"10\" Type=\"10\" StartTime=\"-1\" EndTime=\"8\">"
        "<Key time=\"0.5\" anim=\"walk\" length=\"2\" blend=\"0.25\" speed=\"1.5\""
        " loop=\"1\" unload=\"1\" inplace=\"1\" start=\"0.5\"/></Track>"
        "<Track ParamId=\"10\" Type=\"10\"><Key time=\"3\" anim=\"run\"/></Track>"
        "</Node></Nodes></Sequence>";
    static const char wrong_type[] =
        "<Sequence><Nodes><Node Type=\"1\"><Track ParamId=\"10\" Type=\"11\"/></Node></Nodes>"
        "</Sequence>";
    static const char on_camera[] =
        "<Sequence><Nodes><Node Type=\"3\"><Track ParamId=\"10\" Type=\"10\"/></Node></Nodes>"
        "</Sequence>";
    const MovieKey *k;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.entities[0].tracks.character_count, 2u);
    k = movie_track_key(&loaded.entities[0].tracks.characters[0], 0u);
    ASSERT_STR_EQ(k->u.character.animation, "walk");
    ASSERT_FLOAT_EQ(k->u.character.duration, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.character.blend_time, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(k->u.character.speed, 1.5f, 0.0);
    ASSERT_FLOAT_EQ(k->u.character.start_time, 0.5f, 0.0);
    ASSERT_TRUE(k->u.character.loop);
    ASSERT_TRUE(k->u.character.unload);
    ASSERT_TRUE(k->u.character.in_place);
    ASSERT_FLOAT_EQ(loaded.entities[0].tracks.characters[0].range_start, -1.0f, 0.0);
    ASSERT_FLOAT_EQ(loaded.entities[0].tracks.characters[0].range_end, 8.0f, 0.0);
    k = movie_track_key(&loaded.entities[0].tracks.characters[1], 0u);
    ASSERT_FLOAT_EQ(k->u.character.duration, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.character.blend_time, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.character.speed, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(k->u.character.start_time, 0.0f, 0.0);
    ASSERT_FALSE(k->u.character.loop);
    ASSERT_FALSE(k->u.character.unload);
    ASSERT_FALSE(k->u.character.in_place);
    ASSERT_FLOAT_EQ(loaded.entities[0].tracks.characters[1].range_end, 0.0f, 0.0);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 3.0f, 0.0);
    doc = parse(wrong_type);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
    doc = parse(on_camera);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
}

TEST(music_track_loads) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"2\" Name=\"d\"><Track ParamId=\"18\" Type=\"14\">"
        "<Key time=\"0\" mood=\"calm\"/><Key time=\"1\" type=\"1\" volramp_time=\"2\"/>"
        "</Track></Node></Nodes></Sequence>";
    static const char wrong_type[] =
        "<Sequence><Nodes><Node Type=\"2\"><Track ParamId=\"18\" Type=\"11\"/></Node></Nodes>"
        "</Sequence>";
    const MovieKey *k;
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.scenes[0].has_music);
    ASSERT_EQ(movie_track_key_count(&loaded.scenes[0].music), 2u);
    k = movie_track_key(&loaded.scenes[0].music, 0u);
    ASSERT_EQ(k->u.music.type, 0);
    ASSERT_STR_EQ(k->u.music.mood, "calm");
    ASSERT_FLOAT_EQ(k->u.music.time, 0.0f, 0.0);
    k = movie_track_key(&loaded.scenes[0].music, 1u);
    ASSERT_EQ(k->u.music.type, 1);
    ASSERT_FLOAT_EQ(k->u.music.time, 2.0f, 0.0);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
    doc = parse(wrong_type);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
}

TEST(time_warp_track_loads) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"2\" Name=\"d\"><Track ParamId=\"36\" Type=\"4\">"
        "<Key time=\"1\" value=\"0,2.5\" ds=\"0,0\" dd=\"0,0\"/></Track></Node></Nodes></Sequence>";
    static const char wrong_type[] =
        "<Sequence><Nodes><Node Type=\"2\"><Track ParamId=\"36\" Type=\"5\"/></Node></Nodes>"
        "</Sequence>";
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.scenes[0].has_time_warp);
    ASSERT_FLOAT_EQ(movie_float_track_key(&loaded.scenes[0].time_warp, 0u)->value.y, 2.5f, 0.0);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
    doc = parse(wrong_type);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
}

TEST(capture_track_loads_with_defaults) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"2\" Name=\"d\"><Track ParamId=\"34\" Type=\"22\">"
        "<Key time=\"0\" format=\"jpg\" duration=\"0.5\" timeStep=\"0.02\" folder=\"shots\" once=\"1\"/>"
        "<Key time=\"1\" format=\"unknown\" duration=\"0.25\"/>"
        "<Key time=\"2\" format=\"bmp\" duration=\"0.25\"/>"
        "<Key time=\"3\" format=\"hdr\" duration=\"0.25\" once=\"1\"/></Track></Node></Nodes></Sequence>";
    static const char wrong_type[] =
        "<Sequence><Nodes><Node Type=\"2\"><Track ParamId=\"34\" Type=\"4\"/></Node></Nodes>"
        "</Sequence>";
    MovieXmlHooks hooks;
    const MovieKey *k;
    MovieKey active;
    memset(&hooks, 0, sizeof(hooks));
    hooks.capture_folder = "default";
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, &hooks, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_TRUE(loaded.scenes[0].has_capture);
    k = movie_track_key(&loaded.scenes[0].capture, 0u);
    ASSERT_EQ(k->u.capture.format, MOVIE_CAPTURE_JPG);
    ASSERT_STR_EQ(k->u.capture.folder, "shots");
    ASSERT_FLOAT_EQ(k->u.capture.time_step, 0.02f, 1e-6);
    ASSERT_FLOAT_EQ(k->u.capture.duration, 0.5f, 0.0);
    ASSERT_TRUE(k->u.capture.once);
    k = movie_track_key(&loaded.scenes[0].capture, 1u);
    ASSERT_EQ(k->u.capture.format, MOVIE_CAPTURE_TGA);
    /* SerializeKey writes the folder attribute even when absent, so the
     * constructor's capture_folder default is overwritten with empty. */
    ASSERT_STR_EQ(k->u.capture.folder, "");
    ASSERT_FLOAT_EQ(k->u.capture.time_step, 0.033f, 1e-6);
    ASSERT_FLOAT_EQ(k->u.capture.duration, 0.25f, 0.0);
    ASSERT_FALSE(k->u.capture.once);
    k = movie_track_key(&loaded.scenes[0].capture, 2u);
    ASSERT_EQ(k->u.capture.format, MOVIE_CAPTURE_BMP);
    k = movie_track_key(&loaded.scenes[0].capture, 3u);
    ASSERT_EQ(k->u.capture.format, MOVIE_CAPTURE_HDR);
    ASSERT_TRUE(k->u.capture.once);
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 3.0f, 0.0);
    movie_track_set_flags(&loaded.scenes[0].capture, MOVIE_TRACK_LOOP);
    ASSERT_EQ(movie_track_active_key(&loaded.scenes[0].capture, 2.5f, &active), 2);
    ASSERT_EQ(movie_track_active_key(&loaded.scenes[0].capture, 3.1f, &active), 0);
    doc = parse(wrong_type);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
}

TEST(scene_sound_tracks_load) {
    static const char text[] =
        "<Sequence><Nodes><Node Type=\"2\" Name=\"d\">"
        "<Track ParamId=\"7\" Type=\"11\"><Key time=\"0.5\" filename=\"a.wav\" volume=\"0.5\"/>"
        "</Track><Track ParamId=\"7\" Type=\"11\"><Key time=\"1\" filename=\"b.wav\"/></Track>"
        "</Node></Nodes></Sequence>";
    static const char wrong_type[] =
        "<Sequence><Nodes><Node Type=\"2\"><Track ParamId=\"7\" Type=\"4\"/></Node></Nodes>"
        "</Sequence>";
    BreakXmlDocument *doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_OK);
    break_xml_destroy(doc);
    ASSERT_EQ(loaded.scenes[0].sound_count, 2u);
    ASSERT_STR_EQ(movie_track_key(&loaded.scenes[0].sounds[0], 0u)->u.sound.filename, "a.wav");
    ASSERT_STR_EQ(movie_track_key(&loaded.scenes[0].sounds[1], 0u)->u.sound.filename, "b.wav");
    movie_sequence_compute_time_range(&loaded.sequence);
    ASSERT_FLOAT_EQ(loaded.sequence.range_end, 1.0f, 0.0);
    doc = parse(wrong_type);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(movie_xml_load_sequence(doc, break_xml_root(doc), 1u, NULL, &loaded),
              MOVIE_XML_UNSUPPORTED);
    break_xml_destroy(doc);
}

TEST_MAIN_BEGIN()
    RUN_TEST(a_reference_layout_sequence_loads_and_plays);
    RUN_TEST(unported_and_malformed_input_is_reported);
    RUN_TEST(saved_custom_tangents_are_kept);
    RUN_TEST(entity_node_reads_its_starting_transform);
    RUN_TEST(non_finite_node_attributes_are_refused);
    RUN_TEST(camera_shake_track_and_attributes_load);
    RUN_TEST(camera_dof_and_focus_tracks_load);
    RUN_TEST(director_sequence_track_loads);
    RUN_TEST(sequence_data_loads_a_library);
    RUN_TEST(sequence_library_single_root_and_errors);
    RUN_TEST(sequence_library_ids_and_capacity);
    RUN_TEST(cvar_node_loads_and_drives_its_variable);
    RUN_TEST(event_node_and_sequence_events_load);
    RUN_TEST(script_var_node_loads_and_sets_its_global);
    RUN_TEST(group_nodes_and_parent_links_load);
    RUN_TEST(parent_links_skip_zero_and_take_the_first_id);
    RUN_TEST(material_node_loads_and_animates);
    RUN_TEST(entity_noise_track_loads);
    RUN_TEST(look_at_track_loads);
    RUN_TEST(sound_tracks_load);
    RUN_TEST(expression_tracks_load);
    RUN_TEST(face_sequence_track_loads);
    RUN_TEST(character_tracks_load);
    RUN_TEST(music_track_loads);
    RUN_TEST(time_warp_track_loads);
    RUN_TEST(capture_track_loads_with_defaults);
    RUN_TEST(scene_sound_tracks_load);
TEST_MAIN_END()
