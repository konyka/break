#pragma once

/* Loads a Track View sequence from the reference XML (the loading paths of
 * CAnimSequence::Serialize, CAnimNode::Serialize/SerializeAnims and each
 * track's Serialize/SerializeKey). Covers the node kinds and tracks ported
 * so far; anything else is reported, not guessed. */

#include "movie_sequence.h"

#include <system/break_xml.h>

#define MOVIE_XML_MAX_NODES MOVIE_SEQUENCE_MAX_NODES
#define MOVIE_XML_NAME_SIZE 128u
#define MOVIE_XML_MAX_EVENTS 64u

typedef enum MovieXmlStatus {
    MOVIE_XML_OK = 0,
    MOVIE_XML_INVALID,     /* malformed XML or a required attribute missing */
    MOVIE_XML_UNSUPPORTED, /* a node kind, track or legacy format not ported */
    MOVIE_XML_OVERLOAD,    /* more nodes or keys than the fixed capacity */
} MovieXmlStatus;

/* The loaded sequence and its nodes, all in one block. Node i of the
 * sequence lives in entities[i], cameras[i], scenes[i], cvars[i],
 * script_vars[i], materials[i], events[i] or groups[i] per kinds[i]. */
typedef struct MovieXmlSequence {
    char name[MOVIE_XML_NAME_SIZE];
    MovieSequence sequence;
    MovieNodeKind kinds[MOVIE_XML_MAX_NODES];
    u32 node_ids[MOVIE_XML_MAX_NODES];
    char node_names[MOVIE_XML_MAX_NODES][MOVIE_XML_NAME_SIZE];
    MovieEntityNode entities[MOVIE_XML_MAX_NODES];
    MovieCameraNode cameras[MOVIE_XML_MAX_NODES];
    MovieSceneNode scenes[MOVIE_XML_MAX_NODES];
    MovieCVarNode cvars[MOVIE_XML_MAX_NODES];
    MovieScriptVarNode script_vars[MOVIE_XML_MAX_NODES];
    MovieMaterialNode materials[MOVIE_XML_MAX_NODES];
    MovieEventNode events[MOVIE_XML_MAX_NODES];
    MovieGroupNode groups[MOVIE_XML_MAX_NODES];
    /* GetParent: the node index of each node's ParentNode, -1 for none
     * (resolved by Id after all nodes load, CAnimNode::PostLoad). */
    i32 parents[MOVIE_XML_MAX_NODES];
    /* The sequence's track event names (<Events><Event Name/>), in order. */
    char event_names[MOVIE_XML_MAX_EVENTS][MOVIE_EVENT_NAME_SIZE];
    u32 event_name_count;
    MovieCameraNode *camera_list[MOVIE_XML_MAX_NODES];
    MovieCameraNodeSet camera_set;
    /* Where the first problem was, for the report. */
    char error[160];
} MovieXmlSequence;

/* The hooks the loaded nodes use. scene.camera_fov is replaced by the
 * loaded camera nodes' lookup. */
typedef struct MovieXmlHooks {
    /* Entity nodes and camera nodes write through their own hooks, since
     * they move different entities. */
    MovieEntityNodeHooks entity;
    MovieEntityNodeHooks camera_entity;
    MovieSceneNodeHooks scene;
    /* Console variable nodes: their name is read when they load. */
    MovieCVarNodeHooks cvar;
    /* Script variable nodes. */
    MovieScriptVarNodeHooks script_var;
    /* Material nodes. */
    MovieMaterialNodeHooks material;
    MovieCameraParams *camera_params;
    /* The entity id for a node name (entity and camera nodes). */
    u32 (*entity_id)(void *user, const char *name);
    void *user;
    /* capture_folder CVar read as each ICaptureKey is constructed. */
    const char *capture_folder;
} MovieXmlHooks;

/* <Sequence Name Flags StartTime EndTime> with <Nodes><Node Id Type Name>
 * children and their <Track ParamId Type Flags> tracks. The sequence is
 * deactivated after loading, like the reference. out must stay where it is
 * while the sequence is used (the nodes point into it). */
MovieXmlStatus movie_xml_load_sequence(const BreakXmlDocument *document, u32 element, u32 id,
                                       const MovieXmlHooks *hooks, MovieXmlSequence *out);

/* CMovieSystem's sequence list as loaded by Serialize: each child of the
 * root's <SequenceData> is a sequence (a bare <Sequence> root is one, like
 * LoadSequence on a file). A later sequence with the same name (compared
 * case-insensitively, the reference stricmp) replaces the earlier one.
 * Sequence ids are 1, 2, ... in load order, so a replaced id is not reused.
 * Each sequence is its own allocation and does not move. */
#define MOVIE_XML_LIBRARY_MAX 32u

typedef struct MovieXmlLibrary MovieXmlLibrary;

/* The first failing sequence stops the load (the reference returns there)
 * and nothing is kept; error gets "sequence N: " and the loader's error. */
MovieXmlStatus movie_xml_library_load(const BreakXmlDocument *document, u32 root,
                                      const MovieXmlHooks *hooks, MovieXmlLibrary **out,
                                      char *error, usize error_size);
void movie_xml_library_destroy(MovieXmlLibrary *library);
u32 movie_xml_library_count(const MovieXmlLibrary *library);
/* In list order (a replacement goes to the end, like push_back after
 * RemoveSequence). */
MovieXmlSequence *movie_xml_library_at(MovieXmlLibrary *library, u32 index);
/* FindSequence: case-insensitive name. */
MovieXmlSequence *movie_xml_library_find(MovieXmlLibrary *library, const char *name);
MovieXmlSequence *movie_xml_library_by_id(MovieXmlLibrary *library, u32 id);
