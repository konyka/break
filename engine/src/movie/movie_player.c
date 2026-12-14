#include "movie_player.h"

#include <math.h>
#include <string.h>

/* The reference Update fixes the context fps at 60. */
#define MOVIE_PLAYER_FPS 60.0f

void movie_player_init(MoviePlayer *player, const MoviePlayerHooks *hooks) {
    if (!player) return;
    memset(player, 0, sizeof(*player));
    if (hooks) player->hooks = *hooks;
    player->last_frame_animate_on_stop = true;
    player->stop_behavior = MOVIE_ONSTOP_GOTO_END_TIME;
}

static i32 find_playing(const MoviePlayer *player, u32 sequence) {
    for (u32 i = 0u; i < player->playing_count; ++i) {
        if (player->playing[i].sequence.id == sequence) return (i32)i;
    }
    return -1;
}

bool movie_player_is_playing(const MoviePlayer *player, u32 sequence) {
    return player && find_playing(player, sequence) >= 0;
}

static void notify(MoviePlayer *player, u32 sequence, MovieEvent event) {
    if (player->hooks.event) player->hooks.event(player->hooks.user, sequence, event);
}

static void animate(MoviePlayer *player, u32 sequence, const MovieAnimContext *context) {
    if (player->hooks.animate) player->hooks.animate(player->hooks.user, sequence, context);
}

bool movie_player_play(MoviePlayer *player, const MovieSequenceDesc *sequence, bool tracked,
                       f32 start_time, f32 end_time) {
    MoviePlayingSequence *ps;
    if (!player || !sequence || movie_player_is_playing(player, sequence->id)) return false;
    if ((sequence->flags & (MOVIE_SEQUENCE_CUT_SCENE | MOVIE_SEQUENCE_NO_HUD)) &&
        player->no_cutscenes) {
        return false;
    }
    if (player->playing_count >= MOVIE_PLAYER_MAX_PLAYING || !isfinite(sequence->range_start) ||
        !isfinite(sequence->range_end) || isinf(start_time) || isinf(end_time)) {
        return false;
    }
    if (player->hooks.activate) player->hooks.activate(player->hooks.user, sequence->id);
    ps = &player->playing[player->playing_count++];
    memset(ps, 0, sizeof(*ps));
    ps->sequence = *sequence;
    ps->start_time = isnan(start_time) ? sequence->range_start : start_time;
    ps->current_time = ps->start_time;
    ps->end_time = isnan(end_time) ? sequence->range_end : end_time;
    ps->tracked = tracked;
    ps->single_frame = false;
    notify(player, sequence->id, MOVIE_EVENT_START);
    return true;
}

/* InternalStopSequence */
static bool internal_stop(MoviePlayer *player, u32 sequence, bool is_abort) {
    const i32 index = find_playing(player, sequence);
    MovieSequenceDesc desc;
    if (index < 0) return false;
    desc = player->playing[index].sequence;
    memmove(&player->playing[index], &player->playing[index + 1],
            (player->playing_count - (u32)index - 1u) * sizeof(player->playing[0]));
    player->playing_count--;
    if (player->last_frame_animate_on_stop) {
        if (player->stop_behavior != MOVIE_ONSTOP_LEAVE_TIME) {
            MovieAnimContext context;
            memset(&context, 0, sizeof(context));
            context.single_frame = true;
            context.time = player->stop_behavior == MOVIE_ONSTOP_GOTO_END_TIME ? desc.range_end
                                                                               : desc.range_start;
            animate(player, desc.id, &context);
        }
        if (player->hooks.deactivate) player->hooks.deactivate(player->hooks.user, desc.id);
    }
    notify(player, desc.id, is_abort ? MOVIE_EVENT_ABORTED : MOVIE_EVENT_STOP);
    return true;
}

bool movie_player_stop(MoviePlayer *player, u32 sequence) {
    return player && internal_stop(player, sequence, false);
}

bool movie_player_abort(MoviePlayer *player, u32 sequence, bool leave_time) {
    const i32 index = player ? find_playing(player, sequence) : -1;
    bool aborted;
    if (index < 0) return false;
    if (player->playing[index].sequence.flags & MOVIE_SEQUENCE_NO_ABORT) return false;
    player->last_frame_animate_on_stop = !leave_time;
    aborted = internal_stop(player, sequence, true);
    player->last_frame_animate_on_stop = true;
    return aborted;
}

void movie_player_stop_all(MoviePlayer *player) {
    if (!player) return;
    while (player->playing_count > 0u) {
        (void)movie_player_stop(player, player->playing[0].sequence.id);
    }
}

void movie_player_update(MoviePlayer *player, f32 dt) {
    u32 stop[MOVIE_PLAYER_MAX_PLAYING];
    u32 stop_count = 0u;
    if (!player || player->paused || !isfinite(dt)) return;
    for (u32 i = 0u; i < player->playing_count; ++i) {
        MoviePlayingSequence *ps = &player->playing[i];
        MovieAnimContext context;
        if ((ps->sequence.flags & MOVIE_SEQUENCE_CUT_SCENE) && player->no_cutscenes) {
            /* The reference queues this one and leaves the loop. */
            stop[stop_count++] = ps->sequence.id;
            break;
        }
        context.time = ps->current_time;
        context.dt = dt;
        context.fps = MOVIE_PLAYER_FPS;
        ps->current_time += dt;
        if (ps->current_time > ps->end_time) {
            if (ps->sequence.flags & MOVIE_SEQUENCE_ORT_LOOP) {
                ps->current_time = ps->start_time;
            } else if (ps->sequence.flags & MOVIE_SEQUENCE_ORT_CONSTANT) {
                /* time continues past the range */
            } else {
                if (!ps->tracked) stop[stop_count++] = ps->sequence.id;
                continue;
            }
        }
        context.single_frame = ps->single_frame;
        ps->single_frame = false;
        animate(player, ps->sequence.id, &context);
    }
    for (u32 i = 0u; i < stop_count; ++i) (void)movie_player_stop(player, stop[i]);
}

void movie_player_pause(MoviePlayer *player) {
    if (player) player->paused = true;
}

void movie_player_resume(MoviePlayer *player) {
    if (player) player->paused = false;
}

f32 movie_player_time(const MoviePlayer *player, u32 sequence) {
    const i32 index = player ? find_playing(player, sequence) : -1;
    return index < 0 ? -1.0f : player->playing[index].current_time;
}

bool movie_player_set_time(MoviePlayer *player, u32 sequence, f32 time) {
    const i32 index = player ? find_playing(player, sequence) : -1;
    if (index < 0 || !isfinite(time)) return false;
    if (!(player->playing[index].sequence.flags & MOVIE_SEQUENCE_NO_SEEK)) {
        player->playing[index].current_time = time;
        player->playing[index].single_frame = true;
    }
    return false;
}

void movie_player_set_stop_behavior(MoviePlayer *player, MovieStopBehavior behavior) {
    if (player) player->stop_behavior = behavior;
}
