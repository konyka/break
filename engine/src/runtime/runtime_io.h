#pragma once

#include <core/types.h>
#include <runtime/runtime_types.h>
#include <runtime/runtime_bus.h>
#include <runtime/runtime_message.h>

/* Runtime Core formal IO/VFS facade (design:
 * docs/design/runtime_asset_streaming.md §4.2/§4.3/§6,
 * docs/design/runtime_thread_model.md §5.3/§6-§7).
 *
 * Part of the formal OPTIONAL `runtime_core` static library: not linked into
 * `engine`, `engine_demo`, or `dxx_break`; consumers opt in.
 *
 * This is the formal completion bridge beside the legacy async loader. The
 * compatibility loader has its own lifecycle and completion-queue wait
 * behaviour; this facade does not call it. The facade reads through a
 * borrowed VFS on its own formal worker threads
 * (runtime_thread.h) and delivers exactly one OWNED completion per request
 * as a BreakRuntimeOwnedMessage. There are NO callbacks anywhere in this
 * API, so no logic thread callback can ever fire on an IO worker.
 *
 * Lifecycle: the facade is a module-level singleton (the brief's request
 * APIs carry no context pointer).
 *  - init() validates the config (count AND byte checks before allocation),
 *    spawns `worker_count` formal threads. init() while RUNNING or STOPPING
 *    -> REJECTED. A new init after a successful shutdown is legal only when
 *    no request of the previous lifecycle is still live (else REJECTED) —
 *    this keeps the previous facade (which late polls/releases still touch)
 *    un-freed until its last request is released.
 *  - shutdown(timeout_ms): closes admission (submit -> CLOSED), interrupts
 *    every blocked completion wait (-> CLOSED), finalizes still-queued
 *    requests as CANCELLED completions, then stops workers with the bounded
 *    runtime_thread stop contract. On any worker timeout it returns
 *    BREAK_RUNTIME_TIMEOUT and RETAINS live ownership (state STOPPING;
 *    nothing freed; a later shutdown resumes). Full stop -> STOPPED.
 *  - Request objects stay valid across shutdown: a completion published
 *    before, during, or after shutdown remains pollable until consumed;
 *    break_runtime_io_request_release() always works.
 *
 * Request contract:
 *  - submit() copies the path into bounded storage, stamps the opaque
 *    request with a u64 id and the current facade generation, and NEVER
 *    waits for capacity: live-request count at capacity OR the pending
 *    ring physically full -> OVERLOAD. The two gates differ because
 *    releasing a still-QUEUED request (release-before-completion is
 *    supported; its completion is then abandoned with the request) frees
 *    a live-request slot immediately but its ring slot only at
 *    claim/drain.
 *  - A valid empty file completes successfully with byte_size == 0 and
 *    bytes == NULL; it is not a VFS read failure.
 *  - `deadline_ns` is an absolute timespec_get(TIME_UTC) nanosecond deadline
 *    (Unix epoch, wall clock) on every platform, Windows included; 0
 *    disables it. A request whose deadline has expired before its read
 *    starts finalizes as TIMED_OUT without touching the VFS.
 *  - cancel() transitions QUEUED/READING -> CANCELLED (bumping the request
 *    generation) and publishes the CANCELLED completion itself. A worker
 *    that later finishes a read for such a request detects the stale
 *    generation, releases its own bytes, and does NOT publish (counted as
 *    stale_drops): exactly one completion per request, always.
 *  - poll_completion() is non-blocking; wait_completion() blocks up to
 *    `timeout_ms` (deadline-interruptible -> TIMEOUT, completion NOT
 *    consumed, retry allowed) and is shutdown-interruptible (-> CLOSED as
 *    soon as shutdown begins, even if a completion might arrive later).
 *    A successful poll/wait transfers the completion message ownership to
 *    the caller (release with break_runtime_message_release()); a consumed
 *    completion is never delivered twice.
 *  - request_release() releases the caller's reference; an unconsumed
 *    completion is released with the request. NULL is a no-op. Double
 *    release (or a foreign pointer) is a contract violation: test builds
 *    (BREAK_RUNTIME_TESTING) abort with a diagnostic, mirroring the owned
 *    message registry.
 *
 * Error taxonomy:
 *   INVALID  — NULL argument, empty/over-long path, nonzero flags (no flags
 *              are defined yet; fail-closed for forward compatibility), or
 *              malformed config.
 *   REJECTED — submit before init; init while RUNNING/STOPPING; init while
 *              a previous lifecycle still has live requests; cancel of an
 *              already-completed request.
 *   CLOSED   — submit after shutdown began; wait_completion interrupted by
 *              shutdown.
 *   OVERLOAD — live-request capacity reached at submit; a read result above
 *              BREAK_RUNTIME_IO_MAX_READ_BYTES, i.e. above
 *              BREAK_RUNTIME_IO_MAX_FILE_BYTES or too large to fit the
 *              completion header and the bytes in one message (FAILED
 *              completion).
 *   TIMEOUT  — wait_completion budget expired; shutdown budget expired.
 *   OOM      — allocation failure.
 *   FAILED   — worker spawn failure at init; VFS read failure (FAILED
 *              completion).
 */

typedef struct VFS VFS; /* borrowed mount source; vfs.h stays out of this header */

typedef struct BreakRuntimeIoRequest BreakRuntimeIoRequest; /* opaque, caller-owned */

#define BREAK_RUNTIME_IO_DEFAULT_WORKERS 2u
#define BREAK_RUNTIME_IO_MAX_WORKERS 8u
#define BREAK_RUNTIME_IO_DEFAULT_REQUEST_CAPACITY 256u
#define BREAK_RUNTIME_IO_MAX_REQUEST_CAPACITY 1024u
/* Bounded path copy; identical to VFS_MAX_PATH. */
#define BREAK_RUNTIME_IO_MAX_PATH 260u

/* Per-request read budget. The VFS layer keeps its own 128 MiB fail-closed
 * cap; the formal facade's blob budget is deliberately smaller (design:
 * docs/design/runtime_asset_streaming.md §4.2 — blob budgets are separate
 * from the 16 MiB message assembly cap; this is the IO blob budget). */
#ifndef BREAK_RUNTIME_IO_MAX_FILE_BYTES
#define BREAK_RUNTIME_IO_MAX_FILE_BYTES (16u * 1024u * 1024u)
#endif

/* Bytes of the fixed completion wire header in front of the file bytes in
 * every completion message payload. */
#define BREAK_RUNTIME_IO_COMPLETION_HEADER_BYTES 32u

/* Largest file a request can return: the blob budget, further limited so
 * that header + file bytes fit one owned message
 * (BREAK_RUNTIME_MAX_MESSAGE_PAYLOAD). With the 16 MiB defaults of both
 * budgets this is 16 MiB - 32 bytes. A larger file finalizes as a FAILED
 * completion with error OVERLOAD. */
#define BREAK_RUNTIME_IO_MAX_READ_BYTES                                       \
    ((u64)BREAK_RUNTIME_IO_MAX_FILE_BYTES <                                   \
             (u64)BREAK_RUNTIME_MAX_MESSAGE_PAYLOAD -                         \
                 (u64)BREAK_RUNTIME_IO_COMPLETION_HEADER_BYTES                \
         ? (u64)BREAK_RUNTIME_IO_MAX_FILE_BYTES                               \
         : (u64)BREAK_RUNTIME_MAX_MESSAGE_PAYLOAD -                           \
               (u64)BREAK_RUNTIME_IO_COMPLETION_HEADER_BYTES)

/* Message kind of every IO completion (BreakRuntimeMessageView.kind). */
#define BREAK_RUNTIME_IO_COMPLETION_KIND 0x4F49u /* 'I' | 'O'<<8 */
#define BREAK_RUNTIME_IO_COMPLETION_VERSION 1u

/* Completion notices on the runtime bus (design:
 * docs/design/runtime_message_model.md "IO 完成通知接入总线"). Every
 * published completion also sends one notice of this kind: request id,
 * state, error and byte count in little-endian order, never the file bytes
 * (the completion itself still goes to the request). attach registers the
 * kind as a control kind when it is not registered yet; it must otherwise
 * match exactly. A notice is published before waiters are woken, so once a
 * wait returns the completion its notice is on the bus (or counted as
 * dropped); it is published while the facade mutex is held, which is safe
 * because the bus never calls back into the facade. Publishing never waits:
 * a full subscriber queue drops the notice (stats.notices_dropped). */
#define BREAK_RUNTIME_IO_NOTICE_KIND 0x4F4Eu /* 'N' | 'O'<<8 */
#define BREAK_RUNTIME_IO_NOTICE_VERSION 1u
#define BREAK_RUNTIME_IO_NOTICE_SIZE 24u

typedef struct BreakRuntimeIoNotice {
    u64 request_id;
    u32 state; /* BreakRuntimeIoCompletionState */
    u32 error; /* BreakRuntimeError */
    u64 byte_size;
} BreakRuntimeIoNotice;

typedef struct BreakRuntimeIoConfig {
    VFS *vfs;             /* borrowed; must outlive the facade lifecycle */
    u32 worker_count;     /* 0 = BREAK_RUNTIME_IO_DEFAULT_WORKERS */
    u32 request_capacity; /* 0 = BREAK_RUNTIME_IO_DEFAULT_REQUEST_CAPACITY */
} BreakRuntimeIoConfig;

typedef enum BreakRuntimeIoCompletionState {
    BREAK_RUNTIME_IO_COMPLETED = 0, /* bytes valid */
    BREAK_RUNTIME_IO_FAILED,        /* VFS read / OOM / oversize (see error) */
    BREAK_RUNTIME_IO_CANCELLED,     /* cancel() or shutdown queue drain */
    BREAK_RUNTIME_IO_TIMED_OUT      /* deadline expired before the read */
} BreakRuntimeIoCompletionState;

/* Parsed view of a completion message. `bytes` is BORROWED: it points into
 * the completion message payload and is valid until the message is
 * released. Everything else is copied out. */
typedef struct BreakRuntimeIoCompletion {
    u64 request_id;
    u64 generation;     /* request generation at publish time */
    u32 state;          /* BreakRuntimeIoCompletionState */
    u32 error;          /* BreakRuntimeError; OK for COMPLETED/CANCELLED */
    const void *bytes;  /* borrowed; NULL when byte_size == 0 */
    u64 byte_size;
} BreakRuntimeIoCompletion;

typedef struct BreakRuntimeIoStats {
    u64 submitted;        /* successful submits */
    u64 completed;        /* COMPLETED completions published */
    u64 failed;           /* FAILED completions published */
    u64 cancelled;        /* CANCELLED completions published */
    u64 timed_out;        /* TIMED_OUT completions published */
    u64 overload_rejects; /* submits rejected OVERLOAD */
    u64 closed_rejects;   /* submits rejected CLOSED */
    u64 stale_drops;      /* worker results dropped for stale generation */
    u64 bytes_published;  /* payload bytes handed to consumers via publish */
    u64 notices_published; /* bus notices delivered to a subscriber; like the */
    u64 notices_dropped;   /* bus attachment these count process-wide */
    u32 active;           /* live requests right now */
    u32 high_water;       /* maximum live requests observed */
} BreakRuntimeIoStats;

BreakRuntimeError break_runtime_io_init(const BreakRuntimeIoConfig *config);
BreakRuntimeError break_runtime_io_shutdown(u32 timeout_ms);

/* On success *out_request is a newly owned opaque handle (caller must
 * release); on any failure it is set to NULL. Never waits for capacity. */
BreakRuntimeError break_runtime_io_submit(
    BreakRuntimeIoRequest **out_request,
    const char *path,
    u32 flags,
    u64 deadline_ns);

/* QUEUED/READING -> CANCELLED; publishes the CANCELLED completion.
 * Idempotent on an already-cancelled request (OK). REJECTED when a
 * non-cancellation completion already exists. OOM leaves the request
 * completely untouched — no state change, no generation bump (the
 * completion is built before any mutation), so retry is allowed. */
BreakRuntimeError break_runtime_io_cancel(BreakRuntimeIoRequest *request);

/* Non-blocking completion take. OK with *out_completion set (ownership
 * transfers; exactly once) or OK with *out_completion == NULL when no
 * completion has been published yet. INVALID on NULL arguments. */
BreakRuntimeError break_runtime_io_poll_completion(
    BreakRuntimeIoRequest *request,
    BreakRuntimeOwnedMessage **out_completion);

/* Blocking completion take: waits while no completion is published.
 * OK transfers ownership exactly once; TIMEOUT leaves the completion
 * unconsumed (retry allowed); CLOSED when shutdown begins first. */
BreakRuntimeError break_runtime_io_wait_completion(
    BreakRuntimeIoRequest *request,
    u32 timeout_ms,
    BreakRuntimeOwnedMessage **out_completion);

/* Releases the caller's request reference. NULL is a no-op. Double release
 * (or a foreign pointer) is a contract violation: test builds abort. */
void break_runtime_io_request_release(BreakRuntimeIoRequest *request);

/* Parses and validates a completion message (kind/version/size). The view
 * borrows the byte pointer from the message. INVALID on malformed input. */
BreakRuntimeError break_runtime_io_completion_view(
    const BreakRuntimeOwnedMessage *completion_message,
    BreakRuntimeIoCompletion *out_completion);

/* Sends a notice for every later completion to `bus` (NULL detaches).
 * Legal before or after init. Returns only after every notice that was
 * already being sent to the previous bus has finished, so the previous bus
 * may be destroyed once this returns; a worker never waits on it. Must not
 * be called with a bus mutex held.
 * REJECTED when the bus already has the notice kind with other parameters. */
BreakRuntimeError break_runtime_io_attach_bus(BreakRuntimeBus *bus);

/* Parses a notice message (kind, version, exact size). INVALID otherwise. */
BreakRuntimeError break_runtime_io_notice_view(
    const BreakRuntimeOwnedMessage *notice_message,
    BreakRuntimeIoNotice *out_notice);

/* Facade observability snapshot. INVALID on NULL argument or before any
 * init; remains queryable after shutdown. */
BreakRuntimeError break_runtime_io_stats(BreakRuntimeIoStats *out_stats);

struct BreakRuntimeMetrics; /* runtime_metrics.h */

/* Mirrors the process-wide IO facade's observability counters into `metrics` as
 * GAUGES named "<prefix>.submitted", ".completed", ".failed", ".cancelled",
 * ".timed_out", ".overload_rejects", ".closed_rejects", ".stale_drops",
 * ".bytes_published", ".notices_published", ".notices_dropped", ".active",
 * ".high_water". Gauges (not counters) so re-exporting the same cumulative
 * counters is idempotent. `prefix` must be non-empty and short enough that the
 * longest name "<prefix>.notices_published" fits the metric-name budget; an
 * over-long prefix surfaces the INVALID that break_runtime_metrics_set returns.
 * Any set error stops the export. INVALID on a NULL `metrics`/prefix or empty
 * prefix, and the INVALID that break_runtime_io_stats returns before init.
 * The metrics registry must be owned by the calling thread. */
BreakRuntimeError break_runtime_io_export_metrics(
    struct BreakRuntimeMetrics *metrics,
    const char *prefix);
