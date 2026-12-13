#include <core/profiler.h>
#include <core/trace_schema.h>
#include <platform/time.h>
#include <stdatomic.h>
#include <stdio.h>

Profiler g_profiler = {0};

/* R419: sentinel pushed on open_stack for a region dropped because the frame
 * hit PROFILER_MAX_REGIONS — keeps the matching pop balanced. */
#define PROFILER_REGION_DROPPED 0xFFFFFFFFu

/* R434: per-thread open stack (replaces the shared g_profiler.open_stack —
 * a single shared stack corrupts LIFO nesting as soon as worker threads
 * record zones concurrently) and per-thread count of dropped pushes that no
 * longer fit on the stack itself. Dropped pushes are always the most recent
 * opens of their thread, so pops consume this count before touching the
 * stack. profiler_begin_frame resets the calling thread's stack directly;
 * every other thread's stack is tagged with the frame serial it was built in
 * (tls_open_serial) and is discarded by that thread's next push/pop once the
 * serial moved on, so zones a worker leaves open across a frame boundary can
 * neither grow the stack without bound nor finalize a region of the next
 * frame. tls_open_slot records the frame slot each entry's region lives in. */
static _Thread_local u32 tls_open_stack[PROFILER_MAX_REGIONS];
static _Thread_local u32 tls_open_slot[PROFILER_MAX_REGIONS];
static _Thread_local u32 tls_open_count;
static _Thread_local u32 tls_dropped_overflow;
static _Thread_local u32 tls_open_serial;

/* Frame serial, bumped at every profiler_begin_frame/profiler_end_frame
 * boundary. Only compared for equality, so wrap-around is harmless. */
static atomic_uint g_frame_serial;

/* Drop the calling thread's open stack if it belongs to an older frame.
 * Returns the current serial. */
static u32 profiler_sync_open_stack(void) {
    u32 serial = atomic_load_explicit(&g_frame_serial, memory_order_acquire);
    if (tls_open_serial != serial) {
        tls_open_count = 0;
        tls_dropped_overflow = 0;
        tls_open_serial = serial;
    }
    return serial;
}

/* R434: guards the per-frame region slot allocation in profiler_push so
 * concurrent recorders can't grab the same index. Region writes themselves
 * target only the grabbed slot, so they need no lock. */
static atomic_flag g_region_lock = ATOMIC_FLAG_INIT;

/* R434: thread registry. g_next_tid hands out profiler tids starting at
 * PROFILER_TID_MAIN; PROFILER_TID_GPU is skipped so the GPU track keeps its
 * historic tid 2. Names are copied (callers may pass stack strings) into
 * fixed slots; g_thread_used[] is released only after the name is stored. */
#define PROFILER_THREAD_NAME_LEN 32
static atomic_uint g_next_tid = PROFILER_TID_MAIN;
static char        g_thread_names[PROFILER_MAX_THREADS][PROFILER_THREAD_NAME_LEN];
static atomic_bool g_thread_used[PROFILER_MAX_THREADS];
static _Thread_local u32 tls_tid; /* 0 = not yet registered on this thread */

static u32 profiler_alloc_tid(void) {
    for (;;) {
        u32 t = atomic_fetch_add_explicit(&g_next_tid, 1u, memory_order_relaxed);
        if (t == PROFILER_TID_GPU) continue; /* R434: tid 2 reserved for the GPU track */
        return t;
    }
}

u32 profiler_register_thread(const char *name) {
    if (tls_tid != 0u) return tls_tid; /* idempotent per thread */
    u32 t = profiler_alloc_tid();
    /* R434: past the cap, fold onto the main track rather than failing. Folded
     * threads must skip the name store — several folded threads (plus the main
     * thread itself) would otherwise race on g_thread_names[PROFILER_TID_MAIN]. */
    bool folded = (t >= PROFILER_MAX_THREADS);
    if (folded) t = PROFILER_TID_MAIN;
    if (!folded && !atomic_load_explicit(&g_thread_used[t], memory_order_acquire)) {
        char fallback[PROFILER_THREAD_NAME_LEN];
        if (!name) {
            if (t == PROFILER_TID_MAIN) {
                name = "main";
            } else {
                snprintf(fallback, sizeof(fallback), "thread-%u", t);
                name = fallback;
            }
        }
        usize i = 0;
        for (; name[i] != '\0' && i + 1 < PROFILER_THREAD_NAME_LEN; i++)
            g_thread_names[t][i] = name[i];
        g_thread_names[t][i] = '\0';
        atomic_store_explicit(&g_thread_used[t], true, memory_order_release);
    }
    tls_tid = t;
    return t;
}

u32 profiler_current_tid(void) {
    if (tls_tid == 0u) profiler_register_thread(NULL);
    return tls_tid;
}

void profiler_set_enabled(bool enabled) {
    g_profiler.enabled = enabled;
}

/* g_profiler.frame_index is a plain u32 in the public Profiler struct (tests
 * read it directly, so the header field stays), but profiler_end_frame (main
 * thread) writes it while profiler_push/pop (any recording thread) read it.
 * Access it through an atomic lvalue — _Atomic u32 and u32 share layout on
 * every supported toolchain — so that cross-thread handoff is not a data race. */
static _Atomic u32 *profiler_frame_index_atomic(void) {
    return (_Atomic u32 *)&g_profiler.frame_index;
}

void profiler_begin_frame(void) {
    if (!g_profiler.enabled) return;
    ProfilerFrame *f = &g_profiler.frames[
        atomic_load_explicit(profiler_frame_index_atomic(), memory_order_acquire)];
    /* Retire every thread's open stack before the slot's regions are reused. */
    u32 serial = atomic_fetch_add_explicit(&g_frame_serial, 1u, memory_order_acq_rel) + 1u;
    f->region_count = 0;
    g_profiler.open_count = 0; /* R304: reset the open-region stack per frame */
    tls_open_count = 0;        /* R434: per-thread open stack (calling thread) */
    tls_dropped_overflow = 0;  /* R434 */
    tls_open_serial = serial;
    f->frame_start_us = time_microseconds();
}

void profiler_end_frame(void) {
    if (!g_profiler.enabled) return;
    u32 idx = atomic_load_explicit(profiler_frame_index_atomic(), memory_order_acquire);
    ProfilerFrame *f = &g_profiler.frames[idx];
    f->frame_end_us = time_microseconds();
    atomic_store_explicit(profiler_frame_index_atomic(),
                          (idx + 1u) % PROFILER_MAX_FRAMES, memory_order_release);
    /* Zones still open now belong to the finished frame; their pops must not
     * finalize regions of the next one. */
    atomic_fetch_add_explicit(&g_frame_serial, 1u, memory_order_acq_rel);
    if (g_profiler.frame_count < PROFILER_MAX_FRAMES) g_profiler.frame_count++;
}

void profiler_push(const char *name) {
    if (!g_profiler.enabled) return;
    profiler_sync_open_stack();
    u32 slot = atomic_load_explicit(profiler_frame_index_atomic(), memory_order_acquire);
    ProfilerFrame *f = &g_profiler.frames[slot];
    u32 tid = profiler_current_tid(); /* R434: tag the zone with the real thread */
    /* R419: when the frame is full, push a sentinel so the matching pop stays
     * balanced — otherwise the pop would finalize an outer region with this
     * (unrecorded) region's timing and corrupt nesting. */
    while (atomic_flag_test_and_set_explicit(&g_region_lock, memory_order_acquire)) {}
    if (f->region_count >= PROFILER_MAX_REGIONS) {
        atomic_flag_clear_explicit(&g_region_lock, memory_order_release);
        if (tls_open_count < PROFILER_MAX_REGIONS) {
            tls_open_slot[tls_open_count] = slot;
            tls_open_stack[tls_open_count++] = PROFILER_REGION_DROPPED;
        } else
            tls_dropped_overflow++;
        return;
    }
    u32 idx = f->region_count++;
    atomic_flag_clear_explicit(&g_region_lock, memory_order_release);
    ProfilerRegion *r = &f->regions[idx];
    r->name = name;
    r->start_us = time_microseconds();
    r->elapsed_us = 0;
    r->tid = tid; /* R434 */
    /* R304: remember this region as open so the matching pop finalizes it.
     * R434: the open stack is per-thread now, so concurrent recorders keep
     * their own LIFO nesting. The serial check above keeps entries from
     * older frames off the stack; the bound check is defensive (excess
     * counts like a dropped push so the matching pop stays balanced). */
    if (tls_open_count < PROFILER_MAX_REGIONS) {
        tls_open_slot[tls_open_count] = slot;
        tls_open_stack[tls_open_count++] = idx;
    } else {
        tls_dropped_overflow++;
    }
}

void profiler_pop(void) {
    if (!g_profiler.enabled) return;
    /* Entries pushed before the last frame boundary are discarded here, so a
     * zone spanning the boundary is never finalized in the next frame. */
    profiler_sync_open_stack();
    /* R304 (CORRECTNESS): finalize the innermost OPEN region (LIFO), not the
     * last appended one. The old `regions[region_count-1]` was wrong under
     * nesting: region_count is never decremented (regions are kept for export),
     * so after an inner push/pop the outer pop re-finalized the same inner
     * region and the outer region's elapsed_us stayed 0. main.c nests
     * render > {particles+csm, scene, postfx}, so "render" always reported 0us.
     * An extra/unbalanced pop is a safe no-op via the empty-stack guard. */
    /* R419: excess dropped pushes sit above every stacked entry, consume them
     * first so the stack below stays correctly nested. */
    if (tls_dropped_overflow > 0) { tls_dropped_overflow--; return; }
    if (tls_open_count == 0) return;
    u32 idx = tls_open_stack[--tls_open_count];
    /* R419: skip sentinels left by pushes that exceeded PROFILER_MAX_REGIONS. */
    if (idx == PROFILER_REGION_DROPPED) return;
    ProfilerRegion *r = &g_profiler.frames[tls_open_slot[tls_open_count]].regions[idx];
    r->elapsed_us = time_microseconds() - r->start_us;
}

const ProfilerFrame *profiler_last_frame(void) {
    if (g_profiler.frame_count == 0) return NULL;
    u32 idx = (atomic_load_explicit(profiler_frame_index_atomic(), memory_order_acquire)
               + PROFILER_MAX_FRAMES - 1) % PROFILER_MAX_FRAMES;
    return &g_profiler.frames[idx];
}

static void profiler_json_escape_name(const char *name, char *out, usize out_sz) {
    if (!out || out_sz == 0) return;
    if (!name) name = "?";
    usize j = 0;
    for (usize i = 0; name[i] != '\0' && j + 2 < out_sz; i++) {
        char c = name[i];
        if (c == '"' || c == '\\') {
            if (j + 2 >= out_sz) break;
            out[j++] = '\\';
        }
        out[j++] = c;
    }
    out[j] = '\0';
}

/* GPU samples are caller-supplied: NaN, negative or out-of-range values would
 * make the f64 -> u64 conversion undefined. NaN/negative clamp to 0, +inf and
 * huge values to PROFILER_GPU_MAX_DUR_US (2^53 us, exactly representable). */
#define PROFILER_GPU_MAX_DUR_US 9007199254740992.0
static u64 profiler_gpu_ms_to_us(f64 elapsed_ms) {
    f64 us = elapsed_ms * 1000.0;
    if (!(us > 0.0)) return 0u;
    if (us >= PROFILER_GPU_MAX_DUR_US) return (u64)PROFILER_GPU_MAX_DUR_US;
    return (u64)us;
}

/* R434: look up the registered name for a profiler tid ("?" if unknown). */
static const char *profiler_thread_name(u32 tid) {
    if (tid < PROFILER_MAX_THREADS &&
        atomic_load_explicit(&g_thread_used[tid], memory_order_acquire))
        return g_thread_names[tid];
    return "?";
}

bool profiler_export_chrome_trace(const char *path,
                                  const ProfilerFrame *frame,
                                  const ProfilerGpuRegion *gpu_regions,
                                  u32 gpu_count,
                                  const ProfilerMetaInstant *meta,
                                  u32 meta_count) {
    if (!path || !frame) return false;
    FILE *f = fopen(path, "w");
    if (!f) return false;

    fprintf(f, "{\"traceEvents\":[\n");
    bool first = true;
    u64 t0 = frame->frame_start_us;

    for (u32 i = 0; i < frame->region_count; i++) {
        const ProfilerRegion *r = &frame->regions[i];
        char ename[128], etname[PROFILER_THREAD_NAME_LEN * 2];
        profiler_json_escape_name(r->name, ename, sizeof(ename));
        u64 ts = (r->start_us >= t0) ? (r->start_us - t0) : 0u;
        /* R434: emit on the recording thread's real track. tid 0 can't occur
         * (profiler_push always tags), but fold defensively onto main. */
        u32 tid = (r->tid != 0u) ? r->tid : PROFILER_TID_MAIN;
        profiler_json_escape_name(profiler_thread_name(tid), etname, sizeof(etname));
        if (!first) fprintf(f, ",\n");
        first = false;
        fprintf(f,
            "{\"name\":\"%s\",\"cat\":\"" BREAK_TRACE_CAT_CPU "\",\"ph\":\"X\",\"ts\":%llu,\"dur\":%llu,"
            "\"pid\":1,\"tid\":%u,\"args\":{\"thread\":\"%s\"}}",
            ename,
            (unsigned long long)ts,
            (unsigned long long)r->elapsed_us,
            tid, etname);
    }

    if (gpu_regions) {
        for (u32 i = 0; i < gpu_count; i++) {
            char ename[128];
            profiler_json_escape_name(gpu_regions[i].name, ename, sizeof(ename));
            u64 dur_us = profiler_gpu_ms_to_us(gpu_regions[i].elapsed_ms);
            if (!first) fprintf(f, ",\n");
            first = false;
            /* R434: GPU samples keep the historic tid 2 track, reserved by the
             * CPU tid allocator so the two never collide. */
            fprintf(f,
                "{\"name\":\"%s\",\"cat\":\"" BREAK_TRACE_CAT_GPU "\",\"ph\":\"X\",\"ts\":0,\"dur\":%llu,"
                "\"pid\":1,\"tid\":%u,\"args\":{\"thread\":\"gpu\"}}",
                ename, (unsigned long long)dur_us, PROFILER_TID_GPU);
        }
    }

    /* Frame boundary marker for chrome://tracing navigation. */
    if (!first) fprintf(f, ",\n");
    u64 frame_dur = (frame->frame_end_us >= frame->frame_start_us)
        ? (frame->frame_end_us - frame->frame_start_us) : 0u;
    fprintf(f,
        "{\"name\":\"frame\",\"cat\":\"" BREAK_TRACE_CAT_META "\",\"ph\":\"X\",\"ts\":0,\"dur\":%llu,"
        "\"pid\":1,\"tid\":%u}",
        (unsigned long long)frame_dur, PROFILER_TID_MAIN);

    if (meta) {
        for (u32 i = 0; i < meta_count; i++) {
            if (!meta[i].key || !meta[i].value) continue;
            char ekey[128], eval[128];
            profiler_json_escape_name(meta[i].key, ekey, sizeof(ekey));
            profiler_json_escape_name(meta[i].value, eval, sizeof(eval));
            fprintf(f, ",\n");
            fprintf(f,
                "{\"name\":\"%s\",\"cat\":\"" BREAK_TRACE_CAT_META "\",\"ph\":\"i\",\"ts\":0,"
                "\"pid\":1,\"tid\":%u,\"args\":{\"value\":\"%s\"}}",
                ekey, PROFILER_TID_MAIN, eval);
        }
    }

    /* R434: thread_name metadata so chrome://tracing labels each track. */
    for (u32 t = 0; t < PROFILER_MAX_THREADS; t++) {
        if (!atomic_load_explicit(&g_thread_used[t], memory_order_acquire)) continue;
        char etname[PROFILER_THREAD_NAME_LEN * 2];
        profiler_json_escape_name(g_thread_names[t], etname, sizeof(etname));
        fprintf(f, ",\n");
        fprintf(f,
            "{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":1,\"tid\":%u,"
            "\"args\":{\"name\":\"%s\"}}",
            t, etname);
    }
    if (gpu_count > 0) {
        fprintf(f, ",\n");
        fprintf(f,
            "{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":1,\"tid\":%u,"
            "\"args\":{\"name\":\"gpu\"}}",
            PROFILER_TID_GPU);
    }

    fprintf(f, "\n]," BREAK_TRACE_OTHER_DATA "}\n");
    bool write_ok = !ferror(f);
    if (fclose(f) != 0) write_ok = false;
    return write_ok;
}

bool profiler_export_chrome_trace_ring(const char *path,
                                       const ProfilerGpuRegion *gpu_regions,
                                       u32 gpu_count,
                                       const ProfilerMetaInstant *meta,
                                       u32 meta_count) {
    if (!path) return false;
    if (g_profiler.frame_count == 0) return false;
    u32 recorded = g_profiler.frame_count;
    if (recorded > PROFILER_MAX_FRAMES) recorded = PROFILER_MAX_FRAMES;
    u32 head = g_profiler.frame_index; /* next write slot */
    u32 oldest = (head + PROFILER_MAX_FRAMES - recorded) % PROFILER_MAX_FRAMES;

    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "{\"traceEvents\":[\n");
    bool first = true;
    u64 t0 = g_profiler.frames[oldest].frame_start_us;

    for (u32 n = 0; n < recorded; n++) {
        const ProfilerFrame *frame = &g_profiler.frames[(oldest + n) % PROFILER_MAX_FRAMES];
        for (u32 i = 0; i < frame->region_count; i++) {
            const ProfilerRegion *r = &frame->regions[i];
            char ename[128], etname[PROFILER_THREAD_NAME_LEN * 2];
            profiler_json_escape_name(r->name, ename, sizeof(ename));
            u64 ts = (r->start_us >= t0) ? (r->start_us - t0) : 0u;
            u32 tid = (r->tid != 0u) ? r->tid : PROFILER_TID_MAIN;
            profiler_json_escape_name(profiler_thread_name(tid), etname, sizeof(etname));
            if (!first) fprintf(f, ",\n");
            first = false;
            fprintf(f,
                "{\"name\":\"%s\",\"cat\":\"" BREAK_TRACE_CAT_CPU "\",\"ph\":\"X\",\"ts\":%llu,\"dur\":%llu,"
                "\"pid\":1,\"tid\":%u,\"args\":{\"thread\":\"%s\"}}",
                ename,
                (unsigned long long)ts,
                (unsigned long long)r->elapsed_us,
                tid, etname);
        }
        /* Per-frame duration marker on a dedicated track so frame-time
         * distributions are one grep away in the trace. */
        u64 frame_dur = (frame->frame_end_us >= frame->frame_start_us)
            ? (frame->frame_end_us - frame->frame_start_us) : 0u;
        u64 frame_ts = (frame->frame_start_us >= t0)
            ? (frame->frame_start_us - t0) : 0u;
        if (!first) fprintf(f, ",\n");
        first = false;
        fprintf(f,
            "{\"name\":\"frame\",\"cat\":\"" BREAK_TRACE_CAT_FRAME "\",\"ph\":\"X\",\"ts\":%llu,\"dur\":%llu,"
            "\"pid\":1,\"tid\":%u}",
            (unsigned long long)frame_ts,
            (unsigned long long)frame_dur,
            PROFILER_TID_GPU + 1u);
    }

    if (gpu_regions) {
        for (u32 i = 0; i < gpu_count; i++) {
            char ename[128];
            profiler_json_escape_name(gpu_regions[i].name, ename, sizeof(ename));
            u64 dur_us = profiler_gpu_ms_to_us(gpu_regions[i].elapsed_ms);
            if (!first) fprintf(f, ",\n");
            first = false;
            fprintf(f,
                "{\"name\":\"%s\",\"cat\":\"" BREAK_TRACE_CAT_GPU "\",\"ph\":\"X\",\"ts\":0,\"dur\":%llu,"
                "\"pid\":1,\"tid\":%u,\"args\":{\"thread\":\"gpu\"}}",
                ename, (unsigned long long)dur_us, PROFILER_TID_GPU);
        }
    }
    if (meta) {
        for (u32 i = 0; i < meta_count; i++) {
            if (!meta[i].key || !meta[i].value) continue;
            char ekey[128], eval[128];
            profiler_json_escape_name(meta[i].key, ekey, sizeof(ekey));
            profiler_json_escape_name(meta[i].value, eval, sizeof(eval));
            if (!first) fprintf(f, ",\n");
            first = false;
            fprintf(f,
                "{\"name\":\"%s\",\"cat\":\"" BREAK_TRACE_CAT_META "\",\"ph\":\"i\",\"ts\":0,"
                "\"pid\":1,\"tid\":%u,\"args\":{\"value\":\"%s\"}}",
                ekey, PROFILER_TID_MAIN, eval);
        }
    }
    for (u32 t = 0; t < PROFILER_MAX_THREADS; t++) {
        if (!atomic_load_explicit(&g_thread_used[t], memory_order_acquire)) continue;
        char etname[PROFILER_THREAD_NAME_LEN * 2];
        profiler_json_escape_name(profiler_thread_name(t), etname, sizeof(etname));
        if (!first) fprintf(f, ",\n");
        first = false;
        fprintf(f,
            "{\"ph\":\"M\",\"name\":\"thread_name\",\"pid\":1,\"tid\":%u,"
            "\"args\":{\"name\":\"%s\"}}",
            t, etname);
    }
    fprintf(f, "\n]," BREAK_TRACE_OTHER_DATA "}\n");
    bool write_ok = !ferror(f);
    if (fclose(f) != 0) write_ok = false;
    return write_ok;
}

static void profiler_json_escape_value(const char *value, char *out, usize out_sz) {
    usize j = 0;
    if (!out || out_sz == 0) return;
    if (!value) value = "";
    for (usize i = 0; value[i] != '\0' && j + 2 < out_sz; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c == '"' || c == '\\') {
            out[j++] = '\\';
            out[j++] = (char)c;
        } else if (c == '\n' || c == '\r' || c == '\t') {
            out[j++] = '\\';
            out[j++] = (c == '\n') ? 'n' : (c == '\r') ? 'r' : 't';
        } else if (c < 0x20u) {
            if (j + 6 >= out_sz) break;
            snprintf(out + j, out_sz - j, "\\u%04x", c);
            j += 6;
        } else {
            out[j++] = (char)c;
        }
    }
    out[j] = '\0';
}

bool profiler_export_provenance_sidecar(const char *path,
                                        const ProfilerProvenance *provenance) {
    if (!path || !provenance) return false;
    FILE *f = fopen(path, "w");
    if (!f) return false;
    const char *values[] = {
        provenance->platform, provenance->window_system, provenance->backend,
        provenance->native_baseline, provenance->gpu, provenance->build,
        provenance->validation, provenance->resolution
    };
    char escaped[8][256];
    for (usize i = 0; i < 8; i++)
        profiler_json_escape_value(values[i], escaped[i], sizeof escaped[i]);
    fprintf(f,
        "{\"platform\":\"%s\",\"window_system\":\"%s\","
        "\"backend\":\"%s\",\"native_baseline\":\"%s\","
        "\"gpu\":\"%s\",\"build\":\"%s\","
        "\"validation\":\"%s\",\"resolution\":\"%s\","
        "\"frame_count\":%u}\n",
        escaped[0], escaped[1], escaped[2], escaped[3], escaped[4],
        escaped[5], escaped[6], escaped[7], provenance->frame_count);
    bool write_ok = !ferror(f);
    if (fclose(f) != 0) write_ok = false;
    return write_ok;
}
