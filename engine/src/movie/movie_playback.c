#include "movie_playback.h"

#include <math.h>
#include <string.h>

/* The reference Update fixes the context fps at 60. */
#define MOVIE_PLAYBACK_FPS 60.0f

void movie_playback_init(MoviePlayback *playback, const MoviePlaybackHooks *hooks) {
    if (!playback) return;
    memset(playback, 0, sizeof(*playback));
    if (hooks) playback->hooks = *hooks;
    playback->last_frame_animate_on_stop = true;
    playback->stop_behavior = MOVIE_ONSTOP_GOTO_END_TIME;
}

static i32 find_playing(const MoviePlayback *playback, u32 sequence) {
    for (u32 i = 0u; i < playback->playing_count; ++i) {
        if (playback->playing[i].sequence.id == sequence) return (i32)i;
    }
    return -1;
}

bool movie_playback_is_playing(const MoviePlayback *playback, u32 sequence) {
    return playback && find_playing(playback, sequence) >= 0;
}

static void notify(MoviePlayback *playback, u32 sequence, MovieEvent event) {
    if (playback->hooks.event) playback->hooks.event(playback->hooks.user, sequence, event);
}

static void animate(MoviePlayback *playback, u32 sequence, const MovieAnimContext *context) {
    if (playback->hooks.animate) playback->hooks.animate(playback->hooks.user, sequence, context);
}

bool movie_playback_play(MoviePlayback *playback, const MovieSequenceDesc *sequence, bool tracked,
                       f32 start_time, f32 end_time) {
    MoviePlayingSequence *ps;
    if (!playback || !sequence || movie_playback_is_playing(playback, sequence->id)) return false;
    if (playback->playing_count >= MOVIE_PLAYBACK_MAX_PLAYING || !isfinite(sequence->range_start) ||
        !isfinite(sequence->range_end) || isinf(start_time) || isinf(end_time)) {
        return false;
    }
    if (playback->hooks.procedural_get &&
        playback->hooks.procedural_get(playback->hooks.user, &playback->procedural_animation)) {
        if (playback->hooks.procedural_set) playback->hooks.procedural_set(playback->hooks.user, 0);
    }
    if ((sequence->flags & (MOVIE_SEQUENCE_CUT_SCENE | MOVIE_SEQUENCE_NO_HUD)) &&
        playback->no_cutscenes) {
        return false;
    }
    if ((sequence->flags & MOVIE_SEQUENCE_CUT_SCENE) &&
        (!playback->editor || !playback->cutscenes_paused_in_editor) &&
        playback->hooks.cutscene_begin) {
        playback->hooks.cutscene_begin(playback->hooks.user, sequence->id, tracked);
    }
    if (playback->hooks.activate) playback->hooks.activate(playback->hooks.user, sequence->id);
    ps = &playback->playing[playback->playing_count++];
    memset(ps, 0, sizeof(*ps));
    ps->sequence = *sequence;
    ps->start_time = isnan(start_time) ? sequence->range_start : start_time;
    ps->current_time = ps->start_time;
    ps->end_time = isnan(end_time) ? sequence->range_end : end_time;
    ps->tracked = tracked;
    ps->single_frame = false;
    notify(playback, sequence->id, MOVIE_EVENT_START);
    return true;
}

/* InternalStopSequence */
static bool internal_stop(MoviePlayback *playback, u32 sequence, bool is_abort) {
    const i32 index = find_playing(playback, sequence);
    MovieSequenceDesc desc;
    if (index >= 0) {
        desc = playback->playing[index].sequence;
        memmove(&playback->playing[index], &playback->playing[index + 1],
                (playback->playing_count - (u32)index - 1u) * sizeof(playback->playing[0]));
        playback->playing_count--;
        if (playback->last_frame_animate_on_stop) {
            if (playback->stop_behavior != MOVIE_ONSTOP_LEAVE_TIME) {
                MovieAnimContext context;
                memset(&context, 0, sizeof(context));
                context.single_frame = true;
                context.time = playback->stop_behavior == MOVIE_ONSTOP_GOTO_END_TIME
                                   ? desc.range_end
                                   : desc.range_start;
                animate(playback, desc.id, &context);
            }
            if (playback->hooks.deactivate) playback->hooks.deactivate(playback->hooks.user, desc.id);
        }
        if ((desc.flags & MOVIE_SEQUENCE_CUT_SCENE) &&
            (!playback->editor || !playback->cutscenes_paused_in_editor) &&
            playback->hooks.cutscene_end) {
            playback->hooks.cutscene_end(playback->hooks.user, desc.id);
        }
        notify(playback, desc.id, is_abort ? MOVIE_EVENT_ABORTED : MOVIE_EVENT_STOP);
    }
    if (playback->hooks.procedural_set) playback->hooks.procedural_set(playback->hooks.user, 1);
    return index >= 0;
}

bool movie_playback_stop(MoviePlayback *playback, u32 sequence) {
    return playback && internal_stop(playback, sequence, false);
}

bool movie_playback_abort(MoviePlayback *playback, u32 sequence, bool leave_time) {
    const i32 index = playback ? find_playing(playback, sequence) : -1;
    bool aborted;
    if (index < 0) return false;
    if (playback->playing[index].sequence.flags & MOVIE_SEQUENCE_NO_ABORT) return false;
    playback->last_frame_animate_on_stop = !leave_time;
    aborted = internal_stop(playback, sequence, true);
    playback->last_frame_animate_on_stop = true;
    return aborted;
}

void movie_playback_stop_all(MoviePlayback *playback) {
    if (!playback) return;
    while (playback->playing_count > 0u) {
        (void)movie_playback_stop(playback, playback->playing[0].sequence.id);
    }
}

void movie_playback_update_at(MoviePlayback *playback, f32 dt, f64 frame_start_time,
                              bool editor) {
    u32 stop[MOVIE_PLAYBACK_MAX_PLAYING];
    u32 stop_count = 0u;
    if (!playback || playback->paused || !isfinite(dt)) return;
    playback->editor = editor;
    if (dt == 0.0f && playback->has_last_update_time &&
        frame_start_time == playback->last_update_time && !editor) {
        return;
    }
    playback->last_update_time = frame_start_time;
    playback->has_last_update_time = true;
    for (u32 i = 0u; i < playback->playing_count; ++i) {
        MoviePlayingSequence *ps = &playback->playing[i];
        MovieAnimContext context;
        memset(&context, 0, sizeof(context));
        if ((ps->sequence.flags & MOVIE_SEQUENCE_CUT_SCENE) && playback->no_cutscenes) {
            /* The reference queues this one and leaves the loop. */
            stop[stop_count++] = ps->sequence.id;
            break;
        }
        context.time = ps->current_time;
        context.dt = dt;
        context.fps = MOVIE_PLAYBACK_FPS;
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
        {
            /* Animate may play or stop sequences (a director's Sequence
             * track): the reference list keeps its iterator on the element,
             * so the pass continues after this sequence wherever it now is,
             * or at the element that took its place when it was removed. */
            const u32 id = ps->sequence.id;
            const u32 count_before = playback->playing_count;
            i32 now;
            animate(playback, id, &context);
            now = find_playing(playback, id);
            if (now >= 0) {
                i = (u32)now;
            } else if (playback->playing_count < count_before) {
                i--;
            }
        }
    }
    for (u32 i = 0u; i < stop_count; ++i) (void)movie_playback_stop(playback, stop[i]);
}

void movie_playback_still_update(MoviePlayback *playback, bool editor) {
    if (!playback || !editor) return;
    for (u32 i = 0u; i < playback->playing_count; ++i) {
        if (playback->hooks.still_update) {
            playback->hooks.still_update(playback->hooks.user, playback->playing[i].sequence.id);
        }
    }
}

void movie_playback_set_editor(MoviePlayback *playback, bool editor) {
    if (playback) playback->editor = editor;
}

void movie_playback_pause_cutscenes(MoviePlayback *playback) {
    if (!playback) return;
    playback->cutscenes_paused_in_editor = true;
    for (u32 i = 0u; i < playback->playing_count; ++i) {
        if ((playback->playing[i].sequence.flags & MOVIE_SEQUENCE_CUT_SCENE) &&
            playback->hooks.cutscene_end) {
            playback->hooks.cutscene_end(playback->hooks.user, playback->playing[i].sequence.id);
        }
    }
}

void movie_playback_resume_cutscenes(MoviePlayback *playback) {
    if (!playback || playback->no_cutscenes) return;
    playback->cutscenes_paused_in_editor = false;
    for (u32 i = 0u; i < playback->playing_count; ++i) {
        if ((playback->playing[i].sequence.flags & MOVIE_SEQUENCE_CUT_SCENE) &&
            playback->hooks.cutscene_begin) {
            playback->hooks.cutscene_begin(playback->hooks.user, playback->playing[i].sequence.id,
                                           true);
        }
    }
}

void movie_playback_update(MoviePlayback *playback, f32 dt) {
    /* The legacy entry has no frame start time: NaN never compares equal,
     * so it preserves the original animate-every-call behavior. */
    movie_playback_update_at(playback, dt, NAN, false);
}

void movie_playback_pause(MoviePlayback *playback) {
    if (playback) playback->paused = true;
}

void movie_playback_resume(MoviePlayback *playback) {
    if (playback) playback->paused = false;
}

f32 movie_playback_time(const MoviePlayback *playback, u32 sequence) {
    const i32 index = playback ? find_playing(playback, sequence) : -1;
    return index < 0 ? -1.0f : playback->playing[index].current_time;
}

bool movie_playback_set_time(MoviePlayback *playback, u32 sequence, f32 time) {
    const i32 index = playback ? find_playing(playback, sequence) : -1;
    if (index < 0 || !isfinite(time)) return false;
    if (!(playback->playing[index].sequence.flags & MOVIE_SEQUENCE_NO_SEEK)) {
        playback->playing[index].current_time = time;
        playback->playing[index].single_frame = true;
    }
    return false;
}

void movie_playback_set_stop_behavior(MoviePlayback *playback, MovieStopBehavior behavior) {
    if (playback) playback->stop_behavior = behavior;
}
