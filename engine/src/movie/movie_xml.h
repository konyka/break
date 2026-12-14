#pragma once

/* Loads a Track View sequence from the reference XML (the loading paths of
 * CAnimSequence::Serialize, CAnimNode::Serialize/SerializeAnims and each
 * track's Serialize/SerializeKey). Covers the node kinds and tracks ported
 * so far; anything else is reported, not guessed. */

#include "movie_sequence.h"

#include <system/break_xml.h>

#define MOVIE_XML_MAX_NODES MOVIE_SEQUENCE_MAX_NODES
#define MOVIE_XML_NAME_SIZE 128u

typedef enum MovieXmlStatus {
    MOVIE_XML_OK = 0,
    MOVIE_XML_INVALID,     /* malformed XML or a required attribute missing */
    MOVIE_XML_UNSUPPORTED, /* a node kind, track or legacy format not ported */
    MOVIE_XML_OVERLOAD,    /* more nodes or keys than the fixed capacity */
} MovieXmlStatus;

/* The loaded sequence and its nodes, all in one block. Node i of the
 * sequence lives in entities[i], cameras[i] or scenes[i] per kinds[i]. */
typedef struct MovieXmlSequence {
    char name[MOVIE_XML_NAME_SIZE];
    MovieSequence sequence;
    MovieNodeKind kinds[MOVIE_XML_MAX_NODES];
    u32 node_ids[MOVIE_XML_MAX_NODES];
    char node_names[MOVIE_XML_MAX_NODES][MOVIE_XML_NAME_SIZE];
    MovieEntityNode entities[MOVIE_XML_MAX_NODES];
    MovieCameraNode cameras[MOVIE_XML_MAX_NODES];
    MovieSceneNode scenes[MOVIE_XML_MAX_NODES];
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
    MovieCameraParams *camera_params;
    /* The entity id for a node name (entity and camera nodes). */
    u32 (*entity_id)(void *user, const char *name);
    void *user;
} MovieXmlHooks;

/* <Sequence Name Flags StartTime EndTime> with <Nodes><Node Id Type Name>
 * children and their <Track ParamId Type Flags> tracks. The sequence is
 * deactivated after loading, like the reference. out must stay where it is
 * while the sequence is used (the nodes point into it). */
MovieXmlStatus movie_xml_load_sequence(const BreakXmlDocument *document, u32 element, u32 id,
                                       const MovieXmlHooks *hooks, MovieXmlSequence *out);
