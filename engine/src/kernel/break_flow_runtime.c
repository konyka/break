#include <kernel/break_flow_internal.h>
#include <core/platform_thread.h>

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct BreakFlowEvent {
    u32 target_node;
    u32 target_port;
    u32 event_node;
    u64 due_tick;
    u64 sequence;
    Entity entity;
    bool entity_targeted;
    f32 value;
    MovieVec3 vector;
    bool vector_valid;
    bool update;
    bool resume;
} BreakFlowEvent;

struct BreakFlowRuntime {
    BreakFlowGraph *graph;
    BreakKernel *kernel;
    PlatformThreadId owner;
    u32 max_events;
    u32 max_actions;
    u32 node_budget;
    MovieViewSystem *view_system;
    MovieViewShakeNodeHost shake_host;
    MovieCameraFlowHost camera_host;
    MovieCameraFlowHost camera_state_backup;
    Entity local_player;
    MovieViewSystem view_backup;
    bool has_view_shake;
    bool has_camera_nodes;
    f32 *scalar_inputs;
    f32 *scalar_backup;
    MovieVec3 *vector_inputs;
    MovieVec3 *vector_backup;
    u8 *regular_updates;
    u8 *regular_backup;
    BreakFlowEvent *events;
    BreakFlowEvent *backup;
    u32 event_count;
    BreakKernelEntityAction *actions;
    u32 action_count;
    u8 *eval_state;
    u64 next_sequence;
    u64 now_tick;
    u64 graph_revision;
};

enum {
    REGULAR_UPDATE_ENABLED = 1u,
    REGULAR_UPDATE_SCHEDULED = 2u
};

static bool is_owner(const BreakFlowRuntime *runtime) {
    return runtime && platform_thread_id_equal(runtime->owner,
                                               platform_thread_current_id());
}

static bool graph_has_view_shake(const BreakFlowGraph *graph) {
    for (u32 i = 1u; i <= graph->max_nodes; ++i) {
        if (graph->nodes[i].used &&
            (graph->nodes[i].desc.type == BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE ||
             graph->nodes[i].desc.type == BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX)) {
            return true;
        }
    }
    return false;
}

static bool camera_node_type(BreakFlowNodeType type) {
    return type == BREAK_FLOW_NODE_CAMERA || type == BREAK_FLOW_NODE_CAMERA_YPR;
}

static bool camera_values_finite(const MovieCameraFlowCamera *camera) {
    return isfinite(camera->position.x) && isfinite(camera->position.y) &&
           isfinite(camera->position.z) && isfinite(camera->direction.x) &&
           isfinite(camera->direction.y) && isfinite(camera->direction.z) &&
           isfinite(camera->ypr.x) && isfinite(camera->ypr.y) && isfinite(camera->ypr.z);
}

static bool graph_has_camera(const BreakFlowGraph *graph) {
    for (u32 i = 1u; i <= graph->max_nodes; ++i) {
        if (graph->nodes[i].used && camera_node_type(graph->nodes[i].desc.type)) return true;
    }
    return false;
}

static void initialize_inputs(BreakFlowRuntime *runtime) {
    memset(runtime->scalar_inputs, 0, (size_t)(runtime->graph->max_nodes + 1u) * 4u *
           sizeof(*runtime->scalar_inputs));
    memset(runtime->vector_inputs, 0, (size_t)(runtime->graph->max_nodes + 1u) * 2u *
           sizeof(*runtime->vector_inputs));
    memset(runtime->regular_updates, 0, (size_t)runtime->graph->max_nodes + 1u);
    for (u32 i = 1u; i <= runtime->graph->max_nodes; ++i) {
        if (!runtime->graph->nodes[i].used) continue;
        const BreakFlowNodeDesc *d = &runtime->graph->nodes[i].desc;
        f32 *scalar = runtime->scalar_inputs + (size_t)i * 4u;
        MovieVec3 *vector = runtime->vector_inputs + (size_t)i * 2u;
        if (d->type >= BREAK_FLOW_NODE_MATH_ADD && d->type <= BREAK_FLOW_NODE_COMPARE_GREATER) {
            scalar[0] = d->a;
            scalar[1] = d->b;
        } else if (d->type == BREAK_FLOW_NODE_CAMERA) {
            runtime->regular_updates[i] = d->h != 0.0f ? 1u : 0u;
            vector[0] = (MovieVec3){d->a, d->b, d->c};
            vector[1] = (MovieVec3){d->d, d->e, d->f};
            scalar[2] = d->g;
            scalar[3] = d->h;
        } else if (d->type == BREAK_FLOW_NODE_CAMERA_YPR) {
            runtime->regular_updates[i] = 1u;
            scalar[0] = d->a;
            scalar[1] = d->b;
            scalar[2] = d->c;
        }
    }
}

static void backup_camera_state(BreakFlowRuntime *runtime) {
    runtime->camera_state_backup = runtime->camera_host;
    memcpy(runtime->scalar_backup, runtime->scalar_inputs,
           (size_t)(runtime->graph->max_nodes + 1u) * 4u * sizeof(*runtime->scalar_inputs));
    memcpy(runtime->vector_backup, runtime->vector_inputs,
           (size_t)(runtime->graph->max_nodes + 1u) * 2u * sizeof(*runtime->vector_inputs));
    memcpy(runtime->regular_backup, runtime->regular_updates,
           (size_t)runtime->graph->max_nodes + 1u);
}

static void restore_camera_state(BreakFlowRuntime *runtime) {
    runtime->camera_host = runtime->camera_state_backup;
    memcpy(runtime->scalar_inputs, runtime->scalar_backup,
           (size_t)(runtime->graph->max_nodes + 1u) * 4u * sizeof(*runtime->scalar_inputs));
    memcpy(runtime->vector_inputs, runtime->vector_backup,
           (size_t)(runtime->graph->max_nodes + 1u) * 2u * sizeof(*runtime->vector_inputs));
    memcpy(runtime->regular_updates, runtime->regular_backup,
           (size_t)runtime->graph->max_nodes + 1u);
}

static BreakFlowError consume(BreakFlowRuntime *runtime, u32 *used) {
    if (*used >= runtime->node_budget) return BREAK_FLOW_TIMEOUT;
    (*used)++;
    return BREAK_FLOW_OK;
}

static BreakFlowError enqueue(BreakFlowRuntime *runtime, u32 target, u32 target_port,
                              bool resume, u64 due_tick, const BreakFlowEvent *context) {
    if (runtime->event_count >= runtime->max_events ||
        runtime->next_sequence == 0u || runtime->next_sequence == UINT64_MAX) {
        return BREAK_FLOW_OVERLOAD;
    }
    BreakFlowEvent *event = &runtime->events[runtime->event_count++];
    event->target_node = target;
    event->target_port = target_port;
    event->event_node = context ? context->event_node : 0u;
    event->due_tick = due_tick;
    event->sequence = runtime->next_sequence++;
    event->entity = context ? context->entity : ENTITY_NULL;
    event->entity_targeted = context ? context->entity_targeted : false;
    event->value = context ? context->value : 0.0f;
    event->vector = context ? context->vector : (MovieVec3){0.0f, 0.0f, 0.0f};
    event->vector_valid = context ? context->vector_valid : false;
    event->update = context ? context->update : false;
    event->resume = resume;
    return BREAK_FLOW_OK;
}

static BreakFlowError eval_node(BreakFlowRuntime *runtime, u32 id,
                                const BreakFlowEvent *context, u32 *used,
                                f32 *out_value);

static BreakFlowError eval_input(BreakFlowRuntime *runtime, u32 target, u32 port,
                                 f32 fallback, const BreakFlowEvent *context,
                                 u32 *used, f32 *out_value) {
    for (u32 i = 1u; i <= runtime->graph->max_links; i++) {
        const BreakFlowLink *link = &runtime->graph->links[i];
        if (link->used && link->desc.kind == BREAK_FLOW_PORT_VALUE &&
            link->desc.target_node == target && link->desc.target_port == port) {
            return eval_node(runtime, link->desc.source_node, context, used, out_value);
        }
    }
    *out_value = fallback;
    return BREAK_FLOW_OK;
}

static BreakFlowError eval_node(BreakFlowRuntime *runtime, u32 id,
                                const BreakFlowEvent *context, u32 *used,
                                f32 *out_value) {
    if (id == 0u || id > runtime->graph->max_nodes ||
        !runtime->graph->nodes[id].used) {
        return BREAK_FLOW_STALE;
    }
    const BreakFlowNodeDesc *node = &runtime->graph->nodes[id].desc;
    if (node->type == BREAK_FLOW_NODE_EVENT) {
        if (!context || context->event_node != id) return BREAK_FLOW_FAILED;
        *out_value = context->value;
        return BREAK_FLOW_OK;
    }
    if (node->type < BREAK_FLOW_NODE_MATH_ADD ||
        node->type > BREAK_FLOW_NODE_COMPARE_GREATER) {
        return BREAK_FLOW_FAILED;
    }
    BreakFlowError err = consume(runtime, used);
    if (err != BREAK_FLOW_OK) return err;
    if (runtime->eval_state[id] != 0u) return BREAK_FLOW_FAILED;
    runtime->eval_state[id] = 1u;
    f32 a = 0.0f;
    f32 b = 0.0f;
    err = eval_input(runtime, id, BREAK_FLOW_MATH_INPUT_A, node->a,
                     context, used, &a);
    if (err == BREAK_FLOW_OK) {
        err = eval_input(runtime, id, BREAK_FLOW_MATH_INPUT_B, node->b,
                         context, used, &b);
    }
    f32 value = 0.0f;
    if (err == BREAK_FLOW_OK) {
        switch (node->type) {
            case BREAK_FLOW_NODE_MATH_ADD: value = a + b; break;
            case BREAK_FLOW_NODE_MATH_SUBTRACT: value = a - b; break;
            case BREAK_FLOW_NODE_MATH_MULTIPLY: value = a * b; break;
            case BREAK_FLOW_NODE_MATH_DIVIDE:
                if (b == 0.0f) err = BREAK_FLOW_FAILED;
                else value = a / b;
                break;
            case BREAK_FLOW_NODE_COMPARE_LESS: value = a < b ? 1.0f : 0.0f; break;
            case BREAK_FLOW_NODE_COMPARE_EQUAL: value = a == b ? 1.0f : 0.0f; break;
            case BREAK_FLOW_NODE_COMPARE_GREATER: value = a > b ? 1.0f : 0.0f; break;
            default: err = BREAK_FLOW_FAILED; break;
        }
    }
    runtime->eval_state[id] = 0u;
    if (err == BREAK_FLOW_OK && !isfinite(value)) err = BREAK_FLOW_FAILED;
    if (err == BREAK_FLOW_OK) *out_value = value;
    return err;
}

static BreakFlowError fire(BreakFlowRuntime *runtime, u32 source, u32 port,
                           const BreakFlowEvent *context) {
    for (u32 i = 1u; i <= runtime->graph->max_links; i++) {
        const BreakFlowLink *link = &runtime->graph->links[i];
        if (link->used && link->desc.kind == BREAK_FLOW_PORT_EXEC &&
            link->desc.source_node == source && link->desc.source_port == port) {
            return enqueue(runtime, link->desc.target_node, link->desc.target_port, false,
                           runtime->now_tick, context);
        }
    }
    return BREAK_FLOW_OK;
}

static bool value_activation_target(BreakFlowNodeType type) {
    return (type >= BREAK_FLOW_NODE_MATH_ADD && type <= BREAK_FLOW_NODE_COMPARE_GREATER) ||
           camera_node_type(type);
}

static BreakFlowError fire_scalar(BreakFlowRuntime *runtime, u32 source, u32 port,
                                  const BreakFlowEvent *context, f32 value) {
    if (!runtime->has_camera_nodes) return BREAK_FLOW_OK;
    for (u32 i = 1u; i <= runtime->graph->max_links; ++i) {
        const BreakFlowLink *link = &runtime->graph->links[i];
        if (link->used && link->desc.kind == BREAK_FLOW_PORT_VALUE &&
            link->desc.source_node == source && link->desc.source_port == port &&
            value_activation_target(runtime->graph->nodes[link->desc.target_node].desc.type)) {
            BreakFlowEvent output = *context;
            output.value = value;
            output.vector_valid = false;
            output.update = false;
            BreakFlowError err = enqueue(runtime, link->desc.target_node, link->desc.target_port,
                                         false, runtime->now_tick, &output);
            if (err != BREAK_FLOW_OK) return err;
        }
    }
    return BREAK_FLOW_OK;
}

static BreakFlowError fire_vector(BreakFlowRuntime *runtime, u32 source, u32 port,
                                  const BreakFlowEvent *context, MovieVec3 value) {
    if (!runtime->has_camera_nodes) return BREAK_FLOW_OK;
    for (u32 i = 1u; i <= runtime->graph->max_links; ++i) {
        const BreakFlowLink *link = &runtime->graph->links[i];
        if (link->used && link->desc.kind == BREAK_FLOW_PORT_VECTOR &&
            link->desc.source_node == source && link->desc.source_port == port &&
            runtime->graph->nodes[link->desc.target_node].desc.type == BREAK_FLOW_NODE_CAMERA) {
            BreakFlowEvent output = *context;
            output.vector = value;
            output.vector_valid = true;
            output.update = false;
            BreakFlowError err = enqueue(runtime, link->desc.target_node, link->desc.target_port,
                                         false, runtime->now_tick, &output);
            if (err != BREAK_FLOW_OK) return err;
        }
    }
    return BREAK_FLOW_OK;
}

static BreakFlowError stage_action(BreakFlowRuntime *runtime,
                                   const BreakKernelEntityAction *action) {
    if (runtime->action_count >= runtime->max_actions) return BREAK_FLOW_OVERLOAD;
    runtime->actions[runtime->action_count++] = *action;
    return BREAK_FLOW_OK;
}

static BreakFlowError execute_camera_update(BreakFlowRuntime *runtime, u32 id,
                                            const BreakFlowEvent *context) {
    const BreakFlowNodeDesc *node = &runtime->graph->nodes[id].desc;
    if (entity_valid(runtime->local_player)) {
        runtime->camera_host.entity_is_local_player =
            node->entity.index == runtime->local_player.index &&
            node->entity.generation == runtime->local_player.generation;
    }
    if (!camera_values_finite(&runtime->camera_host.camera)) return BREAK_FLOW_INVALID;
    MovieCameraFlowCamera out;
    const MovieCameraFlowNodeKind kind = node->type == BREAK_FLOW_NODE_CAMERA_YPR
        ? MOVIE_CAMERA_FLOW_YPR : MOVIE_CAMERA_FLOW_CAMERA;
    if (!movie_camera_flow_node_update(kind, &runtime->camera_host, &out)) {
        return BREAK_FLOW_OK;
    }
    if (!camera_values_finite(&out)) return BREAK_FLOW_INVALID;
    BreakFlowError err;
    if (kind == MOVIE_CAMERA_FLOW_CAMERA) {
        err = fire_vector(runtime, id, 0u, context, out.position);
        if (err != BREAK_FLOW_OK) return err;
        err = fire_vector(runtime, id, 1u, context, out.direction);
        if (err != BREAK_FLOW_OK) return err;
        return fire_scalar(runtime, id, 2u, context, out.ypr.z);
    }
    err = fire_scalar(runtime, id, 0u, context, out.ypr.x);
    if (err != BREAK_FLOW_OK) return err;
    err = fire_scalar(runtime, id, 1u, context, out.ypr.y);
    if (err != BREAK_FLOW_OK) return err;
    return fire_scalar(runtime, id, 2u, context, out.ypr.z);
}

static BreakFlowError schedule_camera_updates(BreakFlowRuntime *runtime) {
    if (!runtime->has_camera_nodes) return BREAK_FLOW_OK;
    for (u32 id = 1u; id <= runtime->graph->max_nodes; ++id) {
        if (!runtime->graph->nodes[id].used ||
            !(runtime->regular_updates[id] & REGULAR_UPDATE_ENABLED) ||
            (runtime->regular_updates[id] & REGULAR_UPDATE_SCHEDULED)) {
            continue;
        }
        for (u32 i = 0u; i < runtime->event_count; ++i) {
            if (runtime->events[i].update && runtime->events[i].target_node == id) {
                runtime->regular_updates[id] |= REGULAR_UPDATE_SCHEDULED;
                break;
            }
        }
        if ((runtime->regular_updates[id] & REGULAR_UPDATE_SCHEDULED) ||
            runtime->event_count >= runtime->max_events) {
            continue;
        }
        BreakFlowEvent update;
        memset(&update, 0, sizeof(update));
        update.update = true;
        BreakFlowError err = enqueue(runtime, id, 0u, false, runtime->now_tick, &update);
        if (err != BREAK_FLOW_OK) return err;
        runtime->regular_updates[id] |= REGULAR_UPDATE_SCHEDULED;
    }
    return BREAK_FLOW_OK;
}

static BreakFlowError execute_node(BreakFlowRuntime *runtime, u32 id, bool resume,
                                   const BreakFlowEvent *context, u32 *used) {
    if (id == 0u || id > runtime->graph->max_nodes ||
        !runtime->graph->nodes[id].used) {
        return BREAK_FLOW_STALE;
    }
    const BreakFlowNodeDesc *node = &runtime->graph->nodes[id].desc;
    BreakFlowError err = consume(runtime, used);
    if (err != BREAK_FLOW_OK) return err;
    if (context && context->update) {
        if (resume || !camera_node_type(node->type)) return BREAK_FLOW_FAILED;
        return execute_camera_update(runtime, id, context);
    }
    if (node->type == BREAK_FLOW_NODE_EVENT) {
        if (resume) return BREAK_FLOW_FAILED;
        err = fire(runtime, id, BREAK_FLOW_EVENT_EXEC_OUT, context);
        if (err != BREAK_FLOW_OK || !runtime->has_camera_nodes) return err;
        if (context->vector_valid) {
            return fire_vector(runtime, id, BREAK_FLOW_EVENT_VECTOR_OUT, context, context->vector);
        }
        return fire_scalar(runtime, id, BREAK_FLOW_EVENT_VALUE_OUT, context, context->value);
    }
    if (node->type == BREAK_FLOW_NODE_SEQUENCE) {
        if (resume) return BREAK_FLOW_FAILED;
        err = fire(runtime, id, BREAK_FLOW_SEQUENCE_OUT_0, context);
        if (err != BREAK_FLOW_OK) return err;
        return fire(runtime, id, BREAK_FLOW_SEQUENCE_OUT_1, context);
    }
    if (node->type == BREAK_FLOW_NODE_DELAY) {
        if (resume) return fire(runtime, id, BREAK_FLOW_DELAY_EXEC_OUT, context);
        if (runtime->now_tick > UINT64_MAX - node->delay_ticks) return BREAK_FLOW_OVERLOAD;
        return enqueue(runtime, id, context ? context->target_port : BREAK_FLOW_EXEC_IN,
                       true, runtime->now_tick + node->delay_ticks, context);
    }
    if (node->type == BREAK_FLOW_NODE_BRANCH) {
        if (resume) return BREAK_FLOW_FAILED;
        memset(runtime->eval_state, 0, (size_t)runtime->graph->max_nodes + 1u);
        f32 condition = 0.0f;
        err = eval_input(runtime, id, BREAK_FLOW_BRANCH_CONDITION, node->a,
                         context, used, &condition);
        if (err != BREAK_FLOW_OK) return err;
        return fire(runtime, id, condition != 0.0f ? BREAK_FLOW_BRANCH_TRUE_OUT :
                    BREAK_FLOW_BRANCH_FALSE_OUT, context);
    }
    if (node->type >= BREAK_FLOW_NODE_MATH_ADD &&
        node->type <= BREAK_FLOW_NODE_COMPARE_GREATER) {
        if (resume || context->vector_valid || context->target_port > 1u) {
            return BREAK_FLOW_FAILED;
        }
        f32 *inputs = runtime->scalar_inputs + (size_t)id * 4u;
        inputs[context->target_port] = context->value;
        const f32 a = inputs[0], b = inputs[1];
        f32 value = 0.0f;
        switch (node->type) {
            case BREAK_FLOW_NODE_MATH_ADD: value = a + b; break;
            case BREAK_FLOW_NODE_MATH_SUBTRACT: value = a - b; break;
            case BREAK_FLOW_NODE_MATH_MULTIPLY: value = a * b; break;
            case BREAK_FLOW_NODE_MATH_DIVIDE:
                if (b == 0.0f) return BREAK_FLOW_FAILED;
                value = a / b;
                break;
            case BREAK_FLOW_NODE_COMPARE_LESS: value = a < b ? 1.0f : 0.0f; break;
            case BREAK_FLOW_NODE_COMPARE_EQUAL: value = a == b ? 1.0f : 0.0f; break;
            case BREAK_FLOW_NODE_COMPARE_GREATER: value = a > b ? 1.0f : 0.0f; break;
            default: return BREAK_FLOW_FAILED;
        }
        if (!isfinite(value)) return BREAK_FLOW_FAILED;
        return fire_scalar(runtime, id, BREAK_FLOW_MATH_VALUE_OUT, context, value);
    }
    if (camera_node_type(node->type)) {
        if (resume) return BREAK_FLOW_FAILED;
        f32 *scalar = runtime->scalar_inputs + (size_t)id * 4u;
        MovieVec3 *vector = runtime->vector_inputs + (size_t)id * 2u;
        MovieCameraFlowInputs inputs;
        memset(&inputs, 0, sizeof(inputs));
        u32 active_mask = 0u;
        if (entity_valid(runtime->local_player)) {
            runtime->camera_host.entity_is_local_player =
                node->entity.index == runtime->local_player.index &&
                node->entity.generation == runtime->local_player.generation;
        }
        if (node->type == BREAK_FLOW_NODE_CAMERA_YPR) {
            if (context->vector_valid || context->target_port > 2u) return BREAK_FLOW_FAILED;
            scalar[context->target_port] = context->value;
            inputs.yaw = scalar[0];
            inputs.pitch = scalar[1];
            inputs.roll = scalar[2];
            active_mask = 1u << context->target_port;
        } else {
            inputs.position = vector[0];
            inputs.direction = vector[1];
            inputs.roll = scalar[2];
            inputs.active = scalar[3] != 0.0f;
            if (context->vector_valid) {
                if (context->target_port > 1u) return BREAK_FLOW_FAILED;
                vector[context->target_port] = context->vector;
                inputs.position = vector[0];
                inputs.direction = vector[1];
            } else {
                if (context->target_port < 2u || context->target_port > 3u) {
                    return BREAK_FLOW_FAILED;
                }
                scalar[context->target_port] = context->value;
                inputs.roll = scalar[2];
                inputs.active = scalar[3] != 0.0f;
            }
            active_mask = 1u << context->target_port;
        }
        movie_camera_flow_node_activate(node->type == BREAK_FLOW_NODE_CAMERA_YPR
            ? MOVIE_CAMERA_FLOW_YPR : MOVIE_CAMERA_FLOW_CAMERA,
            &runtime->camera_host, &inputs, active_mask);
        if (!camera_values_finite(&runtime->camera_host.camera)) return BREAK_FLOW_INVALID;
        if (node->type == BREAK_FLOW_NODE_CAMERA && !context->vector_valid &&
            context->target_port == 3u && runtime->camera_host.entity_is_local_player) {
            runtime->regular_updates[id] =
                (runtime->regular_updates[id] & REGULAR_UPDATE_SCHEDULED) |
                (runtime->camera_host.regularly_updated ? REGULAR_UPDATE_ENABLED : 0u);
        }
        return BREAK_FLOW_OK;
    }
    if (node->type == BREAK_FLOW_NODE_ENTITY_SET_POSITION) {
        if (resume) return BREAK_FLOW_FAILED;
        f32 values[3] = {node->a, node->b, node->c};
        const u32 ports[3] = {BREAK_FLOW_ACTION_INPUT_X, BREAK_FLOW_ACTION_INPUT_Y,
                              BREAK_FLOW_ACTION_INPUT_Z};
        memset(runtime->eval_state, 0, (size_t)runtime->graph->max_nodes + 1u);
        for (u32 i = 0u; i < 3u; i++) {
            err = eval_input(runtime, id, ports[i], values[i], context, used, &values[i]);
            if (err != BREAK_FLOW_OK) return err;
        }
        BreakKernelEntityAction action;
        memset(&action, 0, sizeof(action));
        action.type = BREAK_KERNEL_ENTITY_SET_POSITION;
        action.entity = node->entity;
        action.position = vec3(values[0], values[1], values[2]);
        err = stage_action(runtime, &action);
        if (err != BREAK_FLOW_OK) return err;
        return fire(runtime, id, BREAK_FLOW_ACTION_EXEC_OUT, context);
    }
    if (node->type == BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE ||
        node->type == BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX) {
        const bool ex = node->type == BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX;
        MovieViewShakeNodeInputs in;
        MovieViewShakeNodeHost host = runtime->shake_host;
        if (resume) return BREAK_FLOW_FAILED;
        if (entity_valid(runtime->local_player)) {
            host.entity_is_local_player = node->entity.index == runtime->local_player.index &&
                node->entity.generation == runtime->local_player.generation;
        }
        movie_view_shake_node_defaults(&in, ex);
        in.angle = (MovieVec3){node->a, node->b, node->c};
        in.shift = (MovieVec3){node->d, node->e, node->f};
        in.frequency = node->h;
        in.randomness = node->i;
        if (ex) {
            in.restriction = (MovieViewShakeRestriction)(node->view_shake_flags & 0x03u);
            in.view = (node->view_shake_flags & 0x04u) != 0u
                ? MOVIE_VIEW_SHAKE_CURRENT : MOVIE_VIEW_SHAKE_FIRST_PERSON;
            in.ground_only = (node->view_shake_flags & 0x08u) != 0u;
            in.sustain = node->g;
            in.distance = node->j;
            in.range_min = node->k;
            in.range_max = node->l;
            in.fade_in = node->m;
            in.fade_out = node->n;
            in.preset = node->view_shake_preset;
        } else {
            in.duration = node->g;
        }
        (void)movie_view_shake_node_activate(runtime->view_system, &host, &in, ex,
                                             !ex || context->target_port == BREAK_FLOW_EXEC_IN,
                                             ex && context->target_port ==
                                                 BREAK_FLOW_VIEW_SHAKE_FREQUENCY_IN,
                                             ex && context->target_port ==
                                                 BREAK_FLOW_VIEW_SHAKE_STOP_IN);
        return fire(runtime, id, BREAK_FLOW_ACTION_EXEC_OUT, context);
    }
    if (node->type == BREAK_FLOW_NODE_ENTITY_ADD_ITEM) {
        if (resume) return BREAK_FLOW_FAILED;
        memset(runtime->eval_state, 0, (size_t)runtime->graph->max_nodes + 1u);
        f32 count = 0.0f;
        err = eval_input(runtime, id, BREAK_FLOW_ACTION_INPUT_COUNT, node->a,
                         context, used, &count);
        if (err != BREAK_FLOW_OK) return err;
        if (!isfinite(count) || count <= 0.0f || count > 1000000.0f ||
            floorf(count) != count) {
            return BREAK_FLOW_INVALID;
        }
        BreakKernelEntityAction action;
        memset(&action, 0, sizeof(action));
        action.type = BREAK_KERNEL_ENTITY_INVENTORY_ADD;
        action.entity = context && context->entity_targeted ? context->entity : node->entity;
        action.item_id = node->item_id;
        action.count = (u32)count;
        err = stage_action(runtime, &action);
        if (err != BREAK_FLOW_OK) return err;
        return fire(runtime, id, BREAK_FLOW_ACTION_EXEC_OUT, context);
    }
    return BREAK_FLOW_FAILED;
}

static BreakFlowError map_kernel_error(BreakKernelError error) {
    switch (error) {
        case BREAK_KERNEL_OK: return BREAK_FLOW_OK;
        case BREAK_KERNEL_INVALID: return BREAK_FLOW_INVALID;
        case BREAK_KERNEL_OVERLOAD: return BREAK_FLOW_OVERLOAD;
        case BREAK_KERNEL_OOM: return BREAK_FLOW_OOM;
        case BREAK_KERNEL_TIMEOUT: return BREAK_FLOW_TIMEOUT;
        case BREAK_KERNEL_STALE: return BREAK_FLOW_STALE;
        case BREAK_KERNEL_REJECTED: return BREAK_FLOW_REJECTED;
        default: return BREAK_FLOW_FAILED;
    }
}

BreakFlowRuntime *break_flow_runtime_create(BreakFlowGraph *graph, BreakKernel *kernel,
                                            const BreakFlowRuntimeConfig *config) {
    if (!graph || !kernel || break_flow_graph_validate(graph) != BREAK_FLOW_OK) return NULL;
    BreakFlowRuntimeConfig effective = {256u, 256u, 256u, NULL, {0}};
    if (config) effective = *config;
    if (effective.max_events == 0u) effective.max_events = 256u;
    if (effective.max_actions == 0u) effective.max_actions = 256u;
    if (effective.node_budget == 0u) effective.node_budget = 256u;
    if (effective.max_events > BREAK_FLOW_HARD_MAX_EVENTS ||
        effective.max_actions > BREAK_FLOW_HARD_MAX_ACTIONS ||
        effective.max_actions > BREAK_KERNEL_MAX_ENTITY_ACTIONS ||
        effective.node_budget > BREAK_FLOW_HARD_MAX_BUDGET) {
        return NULL;
    }
    BreakFlowRuntime *runtime = (BreakFlowRuntime *)calloc(1u, sizeof(*runtime));
    if (!runtime) return NULL;
    runtime->graph = graph;
    runtime->kernel = kernel;
    runtime->owner = platform_thread_current_id();
    runtime->max_events = effective.max_events;
    runtime->max_actions = effective.max_actions;
    runtime->node_budget = effective.node_budget;
    runtime->view_system = effective.view_system;
    runtime->shake_host = effective.shake_host;
    runtime->next_sequence = 1u;
    runtime->graph_revision = break_flow_graph_revision(graph);
    runtime->has_view_shake = graph_has_view_shake(graph);
    runtime->has_camera_nodes = graph_has_camera(graph);
    runtime->events = (BreakFlowEvent *)calloc(effective.max_events, sizeof(*runtime->events));
    runtime->backup = (BreakFlowEvent *)calloc(effective.max_events, sizeof(*runtime->backup));
    runtime->actions = (BreakKernelEntityAction *)calloc(effective.max_actions,
                                                        sizeof(*runtime->actions));
    runtime->eval_state = (u8 *)calloc((size_t)graph->max_nodes + 1u, 1u);
    runtime->scalar_inputs = (f32 *)calloc((size_t)(graph->max_nodes + 1u) * 4u,
                                           sizeof(*runtime->scalar_inputs));
    runtime->scalar_backup = (f32 *)calloc((size_t)(graph->max_nodes + 1u) * 4u,
                                           sizeof(*runtime->scalar_backup));
    runtime->vector_inputs = (MovieVec3 *)calloc((size_t)(graph->max_nodes + 1u) * 2u,
                                                 sizeof(*runtime->vector_inputs));
    runtime->vector_backup = (MovieVec3 *)calloc((size_t)(graph->max_nodes + 1u) * 2u,
                                                 sizeof(*runtime->vector_backup));
    runtime->regular_updates = (u8 *)calloc((size_t)graph->max_nodes + 1u, 1u);
    runtime->regular_backup = (u8 *)calloc((size_t)graph->max_nodes + 1u, 1u);
    if (!runtime->events || !runtime->backup || !runtime->actions || !runtime->eval_state ||
        !runtime->scalar_inputs || !runtime->scalar_backup || !runtime->vector_inputs ||
        !runtime->vector_backup || !runtime->regular_updates || !runtime->regular_backup) {
        break_flow_runtime_destroy(runtime);
        return NULL;
    }
    initialize_inputs(runtime);
    return runtime;
}

void break_flow_runtime_destroy(BreakFlowRuntime *runtime) {
    if (!runtime || !is_owner(runtime)) return;
    free(runtime->events);
    free(runtime->backup);
    free(runtime->actions);
    free(runtime->eval_state);
    free(runtime->scalar_inputs);
    free(runtime->scalar_backup);
    free(runtime->vector_inputs);
    free(runtime->vector_backup);
    free(runtime->regular_updates);
    free(runtime->regular_backup);
    free(runtime);
}

BreakFlowError break_flow_runtime_check_owner(const BreakFlowRuntime *runtime) {
    if (!runtime) return BREAK_FLOW_INVALID;
    return is_owner(runtime) ? BREAK_FLOW_OK : BREAK_FLOW_REJECTED;
}

BreakFlowError break_flow_runtime_set_view_shake_host(
    BreakFlowRuntime *runtime, MovieViewSystem *view_system, Entity local_player,
    const MovieViewShakeNodeHost *host, u32 follow_view) {
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (!view_system || !host) return BREAK_FLOW_INVALID;
    runtime->view_system = view_system;
    runtime->local_player = local_player;
    runtime->shake_host = *host;
    runtime->shake_host.player_view = follow_view;
    return BREAK_FLOW_OK;
}

BreakFlowError break_flow_runtime_set_camera_host(
    BreakFlowRuntime *runtime, Entity local_player,
    const MovieCameraFlowCamera *initial_camera) {
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (!initial_camera) return BREAK_FLOW_INVALID;
    const MovieCameraFlowCamera initial = *initial_camera;
    if (!camera_values_finite(&initial)) return BREAK_FLOW_INVALID;
    memset(&runtime->camera_host, 0, sizeof(runtime->camera_host));
    runtime->camera_host.entity_is_local_player = true;
    runtime->camera_host.camera = initial;
    runtime->camera_host.applied = initial;
    runtime->local_player = local_player;
    return BREAK_FLOW_OK;
}

bool break_flow_runtime_has_camera(const BreakFlowRuntime *runtime) {
    return runtime && runtime->has_camera_nodes;
}

MovieCameraFlowHost *break_flow_runtime_camera_host(BreakFlowRuntime *runtime) {
    if (!runtime || break_flow_runtime_check_owner(runtime) != BREAK_FLOW_OK) return NULL;
    return &runtime->camera_host;
}

BreakFlowError break_flow_runtime_reset(BreakFlowRuntime *runtime) {
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    BreakFlowError valid = break_flow_graph_validate(runtime->graph);
    if (valid != BREAK_FLOW_OK) return valid;
    runtime->event_count = 0u;
    runtime->action_count = 0u;
    runtime->next_sequence = 1u;
    runtime->now_tick = 0u;
    runtime->graph_revision = break_flow_graph_revision(runtime->graph);
    runtime->has_view_shake = graph_has_view_shake(runtime->graph);
    runtime->has_camera_nodes = graph_has_camera(runtime->graph);
    initialize_inputs(runtime);
    return BREAK_FLOW_OK;
}

static BreakFlowError post_scalar(BreakFlowRuntime *runtime, u32 event_key,
                                  Entity entity, f32 value, bool targeted) {
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (event_key == 0u || !isfinite(value) ||
        (targeted && (!entity_valid(entity) || entity.index == 0u ||
                      entity.index >= ECS_MAX_ENTITIES))) {
        return BREAK_FLOW_INVALID;
    }
    if (runtime->graph_revision != break_flow_graph_revision(runtime->graph)) {
        return BREAK_FLOW_REJECTED;
    }
    for (u32 i = 1u; i <= runtime->graph->max_nodes; i++) {
        if (runtime->graph->nodes[i].used &&
            runtime->graph->nodes[i].desc.type == BREAK_FLOW_NODE_EVENT &&
            runtime->graph->nodes[i].desc.event_key == event_key) {
            BreakFlowEvent context;
            memset(&context, 0, sizeof(context));
            context.event_node = i;
            context.entity = entity;
            context.entity_targeted = targeted;
            context.value = value;
            return enqueue(runtime, i, BREAK_FLOW_EXEC_IN, false, runtime->now_tick, &context);
        }
    }
    return BREAK_FLOW_STALE;
}

BreakFlowError break_flow_runtime_post(BreakFlowRuntime *runtime, u32 event_key,
                                       Entity entity, f32 value) {
    return post_scalar(runtime, event_key, entity, value, false);
}

BreakFlowError break_flow_runtime_post_targeted(BreakFlowRuntime *runtime, u32 event_key,
                                                Entity entity, f32 value) {
    return post_scalar(runtime, event_key, entity, value, true);
}

BreakFlowError break_flow_runtime_discard_entity(BreakFlowRuntime *runtime, Entity entity,
                                                 u32 *out_discarded) {
    if (!out_discarded) return BREAK_FLOW_INVALID;
    *out_discarded = 0u;
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (!entity_valid(entity) || entity.index == 0u) return BREAK_FLOW_INVALID;
    u32 kept = 0u;
    for (u32 i = 0u; i < runtime->event_count; ++i) {
        const BreakFlowEvent event = runtime->events[i];
        if (event.entity.index == entity.index &&
            event.entity.generation == entity.generation) {
            (*out_discarded)++;
            continue;
        }
        runtime->events[kept++] = event;
    }
    runtime->event_count = kept;
    return BREAK_FLOW_OK;
}

BreakFlowError break_flow_runtime_post_vector(BreakFlowRuntime *runtime, u32 event_key,
                                              Entity entity, MovieVec3 value) {
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (event_key == 0u || !isfinite(value.x) || !isfinite(value.y) || !isfinite(value.z)) {
        return BREAK_FLOW_INVALID;
    }
    if (runtime->graph_revision != break_flow_graph_revision(runtime->graph)) {
        return BREAK_FLOW_REJECTED;
    }
    for (u32 i = 1u; i <= runtime->graph->max_nodes; i++) {
        if (runtime->graph->nodes[i].used &&
            runtime->graph->nodes[i].desc.type == BREAK_FLOW_NODE_EVENT &&
            runtime->graph->nodes[i].desc.event_key == event_key) {
            BreakFlowEvent context;
            memset(&context, 0, sizeof(context));
            context.event_node = i;
            context.entity = entity;
            context.vector = value;
            context.vector_valid = true;
            return enqueue(runtime, i, BREAK_FLOW_EXEC_IN, false, runtime->now_tick, &context);
        }
    }
    return BREAK_FLOW_STALE;
}

BreakFlowError break_flow_runtime_tick(BreakFlowRuntime *runtime) {
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (runtime->graph_revision != break_flow_graph_revision(runtime->graph)) {
        return BREAK_FLOW_REJECTED;
    }
    if (runtime->now_tick == UINT64_MAX) return BREAK_FLOW_OVERLOAD;
    if (runtime->view_system && runtime->has_view_shake) {
        runtime->view_backup = *runtime->view_system;
    }
    if (runtime->has_camera_nodes) {
        backup_camera_state(runtime);
        for (u32 id = 1u; id <= runtime->graph->max_nodes; ++id) {
            if (runtime->regular_updates[id] & REGULAR_UPDATE_ENABLED) {
                runtime->regular_updates[id] = REGULAR_UPDATE_ENABLED;
            } else {
                runtime->regular_updates[id] = REGULAR_UPDATE_SCHEDULED;
            }
        }
    }
    memcpy(runtime->backup, runtime->events,
           (size_t)runtime->event_count * sizeof(*runtime->events));
    u32 backup_count = runtime->event_count;
    u64 backup_now = runtime->now_tick;
    u64 backup_sequence = runtime->next_sequence;
    runtime->action_count = 0u;
    u32 used = 0u;
    BreakFlowError status = BREAK_FLOW_OK;
    for (;;) {
        status = schedule_camera_updates(runtime);
        if (status != BREAK_FLOW_OK) {
            memcpy(runtime->events, runtime->backup,
                   (size_t)backup_count * sizeof(*runtime->events));
            runtime->event_count = backup_count;
            runtime->next_sequence = backup_sequence;
            runtime->now_tick = backup_now;
            runtime->action_count = 0u;
            if (runtime->view_system && runtime->has_view_shake) {
                *runtime->view_system = runtime->view_backup;
            }
            if (runtime->has_camera_nodes) restore_camera_state(runtime);
            return status;
        }
        if (runtime->event_count == 0u) break;
        u32 best = UINT32_MAX;
        for (u32 i = 0u; i < runtime->event_count; i++) {
            const BreakFlowEvent *candidate = &runtime->events[i];
            if (candidate->due_tick > runtime->now_tick) continue;
            if (best == UINT32_MAX ||
                candidate->due_tick < runtime->events[best].due_tick ||
                (candidate->due_tick == runtime->events[best].due_tick &&
                 candidate->sequence < runtime->events[best].sequence)) {
                best = i;
            }
        }
        if (best == UINT32_MAX) break;
        u32 saved_count = runtime->event_count;
        u32 saved_actions = runtime->action_count;
        u32 used_before = used;
        BreakFlowEvent current = runtime->events[best];
        runtime->events[best] = runtime->events[saved_count - 1u];
        runtime->event_count--;
        BreakFlowError err = execute_node(runtime, current.target_node,
                                          current.resume, &current, &used);
        if (err == BREAK_FLOW_TIMEOUT && used_before == 0u) {
            /* A whole budget was not enough and evaluation is deterministic:
             * retrying can never finish, so drop the item instead of requeuing it. */
            runtime->event_count = saved_count - 1u;
            runtime->action_count = saved_actions;
            status = BREAK_FLOW_OVERLOAD;
            break;
        }
        if (err == BREAK_FLOW_TIMEOUT) {
            runtime->event_count = saved_count - 1u;
            if (best != saved_count - 1u) {
                runtime->events[saved_count - 1u] = runtime->events[best];
            }
            runtime->events[best] = current;
            runtime->event_count = saved_count;
            runtime->action_count = saved_actions;
            status = BREAK_FLOW_TIMEOUT;
            break;
        }
        if (err != BREAK_FLOW_OK) {
            memcpy(runtime->events, runtime->backup,
                   (size_t)backup_count * sizeof(*runtime->events));
            runtime->event_count = backup_count;
            runtime->next_sequence = backup_sequence;
            runtime->now_tick = backup_now;
            runtime->action_count = 0u;
            if (runtime->view_system && runtime->has_view_shake) {
                *runtime->view_system = runtime->view_backup;
            }
            if (runtime->has_camera_nodes) restore_camera_state(runtime);
            return err;
        }
    }
    if (runtime->action_count > 0u) {
        BreakFlowError committed = map_kernel_error(break_kernel_entity_actions_apply(
            runtime->kernel, runtime->actions, runtime->action_count));
        if (committed != BREAK_FLOW_OK) {
            memcpy(runtime->events, runtime->backup,
                   (size_t)backup_count * sizeof(*runtime->events));
            runtime->event_count = backup_count;
            runtime->next_sequence = backup_sequence;
            runtime->now_tick = backup_now;
            runtime->action_count = 0u;
            if (runtime->view_system && runtime->has_view_shake) {
                *runtime->view_system = runtime->view_backup;
            }
            if (runtime->has_camera_nodes) restore_camera_state(runtime);
            return committed;
        }
    }
    runtime->action_count = 0u;
    runtime->now_tick++;
    return status;
}

u32 break_flow_runtime_pending_count(const BreakFlowRuntime *runtime) {
    return runtime ? runtime->event_count : 0u;
}

u64 break_flow_runtime_now_tick(const BreakFlowRuntime *runtime) {
    return runtime ? runtime->now_tick : 0u;
}

u64 break_flow_runtime_next_sequence(const BreakFlowRuntime *runtime) {
    return runtime ? runtime->next_sequence : 0u;
}

#ifdef BREAK_FLOW_TESTING
static void break_flow_runtime_set_next_sequence_for_test(BreakFlowRuntime *runtime,
                                                          u64 next_sequence) {
    if (runtime) runtime->next_sequence = next_sequence;
}
#endif
