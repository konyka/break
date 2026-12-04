#include "fake_screen_pal.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FAKE_BUFFER_MAX 4
#define FAKE_EVENT_QUEUE_CAPACITY 4096
#define FAKE_STRIDE_ALIGN 64
#define FAKE_ID_STRING_MAX 256
#define FAKE_MAX_TIMEOUT_NS (UINT64_C(60) * 1000000000u)

typedef enum fake_buffer_state_t {
    FAKE_BUFFER_FREE = 0,
    FAKE_BUFFER_ACQUIRED,
    FAKE_BUFFER_FRONT
} fake_buffer_state_t;

typedef struct fake_event_data_t {
    int type;
    screen_window_t window;
    int position[2];
    int source_position[2];
    int displacement[2];
    int buttons;
    int wheel;
    int sym;
    int cap;
    int flags;
    int modifiers;
    int user_data[4];
    int subtype;
    int name;
} fake_event_data_t;

struct _screen_event {
    fake_event_data_t data;
    screen_context_t receiver;
};

struct _screen_buffer {
    screen_window_t window;
    uint8_t *pixels;
    int stride;
    int size[2];
    fake_buffer_state_t state;
};

struct _screen_context {
    int flags;
    fake_event_data_t queue[FAKE_EVENT_QUEUE_CAPACITY];
    size_t head;
    size_t count;
    pthread_cond_t cond;
    struct _screen_context *next;
};

struct _screen_window {
    screen_context_t context;
    int size[2];
    int buffer_size[2];
    int format;
    int usage;
    int visible;
    int position[2];
    int swap_interval;
    char id_string[FAKE_ID_STRING_MAX];
    struct _screen_buffer *buffers[FAKE_BUFFER_MAX];
    int buffer_count;
    uint8_t *displayed;
    int displayed_size[2];
    bool alias;
    struct _screen_window *next;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static screen_context_t g_contexts;
static screen_window_t g_windows;
static int g_live_events;
static int g_live_buffer_sets;
static fake_screen_hook_fn g_hook;
static void *g_hook_context;
static atomic_ullong g_calls[FAKE_SCREEN_OP_COUNT];
static atomic_ullong g_successes[FAKE_SCREEN_OP_COUNT];

static int fake_fail(int error)
{
    errno = error;
    return -1;
}

static int fake_enter(fake_screen_op_t op, int property, int flags, int count,
                      const int *rects, const void *handle)
{
    fake_screen_hook_fn hook;
    void *context;
    atomic_fetch_add_explicit(&g_calls[op], 1u, memory_order_relaxed);
    pthread_mutex_lock(&g_lock);
    hook = g_hook;
    context = g_hook_context;
    pthread_mutex_unlock(&g_lock);
    if (hook != NULL) {
        fake_screen_call_t call;
        call.op = op;
        call.property = property;
        call.flags = flags;
        call.count = count;
        call.rects = rects;
        call.handle = handle;
        return hook(context, &call);
    }
    return 0;
}

static int fake_done(fake_screen_op_t op, int result)
{
    if (result == 0) atomic_fetch_add_explicit(&g_successes[op], 1u, memory_order_relaxed);
    return result;
}

void fake_screen_set_hook(fake_screen_hook_fn hook, void *context)
{
    pthread_mutex_lock(&g_lock);
    g_hook = hook;
    g_hook_context = context;
    pthread_mutex_unlock(&g_lock);
}

void fake_screen_reset_counters(void)
{
    int i;
    for (i = 0; i < FAKE_SCREEN_OP_COUNT; ++i) {
        atomic_store_explicit(&g_calls[i], 0u, memory_order_relaxed);
        atomic_store_explicit(&g_successes[i], 0u, memory_order_relaxed);
    }
}

uint64_t fake_screen_calls(fake_screen_op_t op)
{
    return atomic_load_explicit(&g_calls[op], memory_order_relaxed);
}

uint64_t fake_screen_successes(fake_screen_op_t op)
{
    return atomic_load_explicit(&g_successes[op], memory_order_relaxed);
}

int fake_screen_live_contexts(void)
{
    screen_context_t it;
    int count = 0;
    pthread_mutex_lock(&g_lock);
    for (it = g_contexts; it != NULL; it = it->next) count++;
    pthread_mutex_unlock(&g_lock);
    return count;
}

int fake_screen_live_windows(void)
{
    screen_window_t it;
    int count = 0;
    pthread_mutex_lock(&g_lock);
    for (it = g_windows; it != NULL; it = it->next) count++;
    pthread_mutex_unlock(&g_lock);
    return count;
}

int fake_screen_live_events(void)
{
    int count;
    pthread_mutex_lock(&g_lock);
    count = g_live_events;
    pthread_mutex_unlock(&g_lock);
    return count;
}

int fake_screen_live_buffer_sets(void)
{
    int count;
    pthread_mutex_lock(&g_lock);
    count = g_live_buffer_sets;
    pthread_mutex_unlock(&g_lock);
    return count;
}

static bool context_live_locked(screen_context_t ctx)
{
    screen_context_t it;
    for (it = g_contexts; it != NULL; it = it->next) {
        if (it == ctx) return true;
    }
    return false;
}

static bool window_live_locked(screen_window_t win)
{
    screen_window_t it;
    for (it = g_windows; it != NULL; it = it->next) {
        if (it == win) return true;
    }
    return false;
}

int fake_screen_pending_events(screen_context_t ctx)
{
    int count = -1;
    pthread_mutex_lock(&g_lock);
    if (context_live_locked(ctx)) count = (int)ctx->count;
    pthread_mutex_unlock(&g_lock);
    return count;
}

bool fake_screen_displayed_pixel(screen_window_t win, int x, int y, uint8_t out[4])
{
    bool ok = false;
    pthread_mutex_lock(&g_lock);
    if (window_live_locked(win) && win->displayed != NULL && x >= 0 && y >= 0 &&
        x < win->displayed_size[0] && y < win->displayed_size[1]) {
        memcpy(out, win->displayed + ((size_t)y * (size_t)win->displayed_size[0] +
                                      (size_t)x) * 4u, 4u);
        ok = true;
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

bool fake_screen_displayed_rgba(screen_window_t win, int x, int y, uint8_t *r,
                                uint8_t *g, uint8_t *b, uint8_t *a)
{
    bool ok = false;
    uint32_t word = 0u;
    int format = 0;
    pthread_mutex_lock(&g_lock);
    if (window_live_locked(win) && win->displayed != NULL && x >= 0 && y >= 0 &&
        x < win->displayed_size[0] && y < win->displayed_size[1]) {
        memcpy(&word, win->displayed + ((size_t)y * (size_t)win->displayed_size[0] +
                                        (size_t)x) * 4u, 4u);
        format = win->format;
        ok = true;
    }
    pthread_mutex_unlock(&g_lock);
    if (!ok) return false;
    if (r != NULL) *r = (uint8_t)(word >> 16);
    if (g != NULL) *g = (uint8_t)(word >> 8);
    if (b != NULL) *b = (uint8_t)word;
    if (a != NULL) *a = format == SCREEN_FORMAT_RGBX8888 ? 0xFFu : (uint8_t)(word >> 24);
    return true;
}

int screen_create_context(screen_context_t *pctx, int flags)
{
    screen_context_t ctx;
    int error = fake_enter(FAKE_SCREEN_OP_CREATE_CONTEXT, 0, flags, 0, NULL, NULL);
    if (pctx == NULL) return fake_fail(EINVAL);
    *pctx = NULL;
    if (error != 0) return fake_fail(error);
    ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) return fake_fail(ENOMEM);
    ctx->flags = flags;
    pthread_cond_init(&ctx->cond, NULL);
    pthread_mutex_lock(&g_lock);
    ctx->next = g_contexts;
    g_contexts = ctx;
    pthread_mutex_unlock(&g_lock);
    *pctx = ctx;
    return fake_done(FAKE_SCREEN_OP_CREATE_CONTEXT, 0);
}

int screen_destroy_context(screen_context_t ctx)
{
    screen_context_t *it;
    int error = fake_enter(FAKE_SCREEN_OP_DESTROY_CONTEXT, 0, 0, 0, NULL, ctx);
    if (error != 0) return fake_fail(error);
    pthread_mutex_lock(&g_lock);
    for (it = &g_contexts; *it != NULL; it = &(*it)->next) {
        if (*it == ctx) {
            *it = ctx->next;
            pthread_mutex_unlock(&g_lock);
            pthread_cond_destroy(&ctx->cond);
            free(ctx);
            return fake_done(FAKE_SCREEN_OP_DESTROY_CONTEXT, 0);
        }
    }
    pthread_mutex_unlock(&g_lock);
    return fake_fail(EINVAL);
}

int screen_flush_context(screen_context_t ctx, int flags)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_FLUSH_CONTEXT, 0, flags, 0, NULL, ctx);
    if (error != 0) return fake_fail(error);
    pthread_mutex_lock(&g_lock);
    if (!context_live_locked(ctx)) result = -1;
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_FLUSH_CONTEXT, 0) : fake_fail(EINVAL);
}

int screen_create_window(screen_window_t *pwin, screen_context_t ctx)
{
    screen_window_t win;
    int error = fake_enter(FAKE_SCREEN_OP_CREATE_WINDOW, 0, 0, 0, NULL, ctx);
    if (pwin == NULL) return fake_fail(EINVAL);
    *pwin = NULL;
    if (error != 0) return fake_fail(error);
    win = calloc(1, sizeof(*win));
    if (win == NULL) return fake_fail(ENOMEM);
    pthread_mutex_lock(&g_lock);
    if (!context_live_locked(ctx)) {
        pthread_mutex_unlock(&g_lock);
        free(win);
        return fake_fail(EINVAL);
    }
    win->context = ctx;
    win->swap_interval = 1;
    win->next = g_windows;
    g_windows = win;
    pthread_mutex_unlock(&g_lock);
    *pwin = win;
    return fake_done(FAKE_SCREEN_OP_CREATE_WINDOW, 0);
}

static void buffers_free_locked(screen_window_t win)
{
    int i;
    if (win->buffer_count > 0) g_live_buffer_sets--;
    for (i = 0; i < win->buffer_count; ++i) {
        free(win->buffers[i]->pixels);
        free(win->buffers[i]);
        win->buffers[i] = NULL;
    }
    win->buffer_count = 0;
    free(win->displayed);
    win->displayed = NULL;
    win->displayed_size[0] = 0;
    win->displayed_size[1] = 0;
}

int screen_destroy_window(screen_window_t win)
{
    screen_window_t *it;
    int error = fake_enter(FAKE_SCREEN_OP_DESTROY_WINDOW, 0, 0, 0, NULL, win);
    if (error != 0) return fake_fail(error);
    pthread_mutex_lock(&g_lock);
    for (it = &g_windows; *it != NULL; it = &(*it)->next) {
        if (*it == win) {
            *it = win->next;
            buffers_free_locked(win);
            pthread_mutex_unlock(&g_lock);
            free(win);
            return fake_done(FAKE_SCREEN_OP_DESTROY_WINDOW, 0);
        }
    }
    pthread_mutex_unlock(&g_lock);
    return fake_fail(EINVAL);
}

int screen_set_window_property_iv(screen_window_t win, int pname, const int *param)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_SET_WINDOW_IV, pname, 0, 0, NULL, win);
    if (error != 0) return fake_fail(error);
    if (param == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        result = EINVAL;
    } else {
        switch (pname) {
            case SCREEN_PROPERTY_SIZE:
                if (param[0] <= 0 || param[1] <= 0) {
                    result = EINVAL;
                } else {
                    win->size[0] = param[0];
                    win->size[1] = param[1];
                }
                break;
            case SCREEN_PROPERTY_BUFFER_SIZE:
                if (param[0] <= 0 || param[1] <= 0 || win->buffer_count > 0) {
                    result = EINVAL;
                } else {
                    win->buffer_size[0] = param[0];
                    win->buffer_size[1] = param[1];
                }
                break;
            case SCREEN_PROPERTY_FORMAT:
                win->format = param[0];
                break;
            case SCREEN_PROPERTY_USAGE:
                win->usage = param[0];
                break;
            case SCREEN_PROPERTY_VISIBLE:
                win->visible = param[0];
                break;
            case SCREEN_PROPERTY_POSITION:
                win->position[0] = param[0];
                win->position[1] = param[1];
                break;
            case SCREEN_PROPERTY_SWAP_INTERVAL:
                win->swap_interval = param[0];
                break;
            default:
                result = EINVAL;
                break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_SET_WINDOW_IV, 0) : fake_fail(result);
}

int screen_get_window_property_iv(screen_window_t win, int pname, int *param)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_GET_WINDOW_IV, pname, 0, 0, NULL, win);
    if (error != 0) return fake_fail(error);
    if (param == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        result = EINVAL;
    } else {
        switch (pname) {
            case SCREEN_PROPERTY_SIZE:
                param[0] = win->size[0];
                param[1] = win->size[1];
                break;
            case SCREEN_PROPERTY_BUFFER_SIZE:
                param[0] = win->buffer_size[0];
                param[1] = win->buffer_size[1];
                break;
            case SCREEN_PROPERTY_FORMAT:
                param[0] = win->format;
                break;
            case SCREEN_PROPERTY_USAGE:
                param[0] = win->usage;
                break;
            case SCREEN_PROPERTY_VISIBLE:
                param[0] = win->visible;
                break;
            case SCREEN_PROPERTY_POSITION:
                param[0] = win->position[0];
                param[1] = win->position[1];
                break;
            case SCREEN_PROPERTY_SWAP_INTERVAL:
                param[0] = win->swap_interval;
                break;
            case SCREEN_PROPERTY_RENDER_BUFFER_COUNT:
                param[0] = win->buffer_count;
                break;
            default:
                result = EINVAL;
                break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_GET_WINDOW_IV, 0) : fake_fail(result);
}

int screen_set_window_property_cv(screen_window_t win, int pname, int len, const char *param)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_SET_WINDOW_CV, pname, 0, len, NULL, win);
    if (error != 0) return fake_fail(error);
    if (param == NULL || len <= 0 || pname != SCREEN_PROPERTY_ID_STRING) {
        return fake_fail(EINVAL);
    }
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        result = EINVAL;
    } else {
        size_t n = strnlen(param, (size_t)len);
        if (n >= sizeof(win->id_string)) n = sizeof(win->id_string) - 1u;
        memcpy(win->id_string, param, n);
        win->id_string[n] = '\0';
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_SET_WINDOW_CV, 0) : fake_fail(result);
}

int screen_get_window_property_cv(screen_window_t win, int pname, int len, char *param)
{
    int result = 0;
    if (param == NULL || len <= 0 || pname != SCREEN_PROPERTY_ID_STRING) {
        return fake_fail(EINVAL);
    }
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        result = EINVAL;
    } else {
        size_t n = strlen(win->id_string);
        if (n >= (size_t)len) n = (size_t)len - 1u;
        memcpy(param, win->id_string, n);
        param[n] = '\0';
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? 0 : fake_fail(result);
}

int screen_get_window_property_pv(screen_window_t win, int pname, void **param)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_GET_WINDOW_PV, pname, 0, 0, NULL, win);
    if (error != 0) return fake_fail(error);
    if (param == NULL || pname != SCREEN_PROPERTY_RENDER_BUFFERS) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        result = EINVAL;
    } else {
        int i;
        for (i = 0; i < win->buffer_count; ++i) param[i] = win->buffers[i];
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_GET_WINDOW_PV, 0) : fake_fail(result);
}

int screen_create_window_buffers(screen_window_t win, int count)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_CREATE_BUFFERS, 0, 0, count, NULL, win);
    if (error != 0) return fake_fail(error);
    if (count <= 0 || count > FAKE_BUFFER_MAX) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win) || win->buffer_count > 0 ||
        (win->format != SCREEN_FORMAT_RGBA8888 &&
         win->format != SCREEN_FORMAT_RGBX8888)) {
        result = EINVAL;
    } else {
        int width = win->buffer_size[0] > 0 ? win->buffer_size[0] : win->size[0];
        int height = win->buffer_size[1] > 0 ? win->buffer_size[1] : win->size[1];
        size_t stride;
        int i;
        if (width <= 0 || height <= 0) {
            result = EINVAL;
        } else {
            stride = ((size_t)width * 4u + FAKE_STRIDE_ALIGN) &
                     ~(size_t)(FAKE_STRIDE_ALIGN - 1);
            for (i = 0; i < count && result == 0; ++i) {
                screen_buffer_t buf = calloc(1, sizeof(*buf));
                if (buf != NULL) buf->pixels = malloc(stride * (size_t)height);
                if (buf == NULL || buf->pixels == NULL) {
                    free(buf);
                    result = ENOMEM;
                    break;
                }
                memset(buf->pixels, 0xA5 + i, stride * (size_t)height);
                buf->window = win;
                buf->stride = (int)stride;
                buf->size[0] = width;
                buf->size[1] = height;
                win->buffers[win->buffer_count++] = buf;
            }
            if (result == 0) {
                win->displayed = calloc((size_t)width * (size_t)height, 4u);
                if (win->displayed == NULL) result = ENOMEM;
                win->displayed_size[0] = width;
                win->displayed_size[1] = height;
                win->buffer_size[0] = width;
                win->buffer_size[1] = height;
            }
            if (win->buffer_count > 0) g_live_buffer_sets++;
            if (result != 0) buffers_free_locked(win);
        }
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_CREATE_BUFFERS, 0) : fake_fail(result);
}

int screen_destroy_window_buffers(screen_window_t win)
{
    int result = 0;
    bool destroyed = false;
    int error = fake_enter(FAKE_SCREEN_OP_DESTROY_BUFFERS, 0, 0, 0, NULL, win);
    if (error != 0) return fake_fail(error);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        result = EINVAL;
    } else if (win->buffer_count > 0) {
        buffers_free_locked(win);
        destroyed = true;
    }
    pthread_mutex_unlock(&g_lock);
    if (result != 0) return fake_fail(result);
    return destroyed ? fake_done(FAKE_SCREEN_OP_DESTROY_BUFFERS, 0) : 0;
}

static screen_buffer_t buffer_find_locked(screen_buffer_t buf)
{
    screen_window_t win;
    int i;
    for (win = g_windows; win != NULL; win = win->next) {
        for (i = 0; i < win->buffer_count; ++i) {
            if (win->buffers[i] == buf) return buf;
        }
    }
    return NULL;
}

int screen_dequeue_window_render_buffer(screen_buffer_t *pbuf, screen_window_t win, int flags)
{
    int result = EWOULDBLOCK;
    int error = fake_enter(FAKE_SCREEN_OP_DEQUEUE, 0, flags, 0, NULL, win);
    if (pbuf == NULL) return fake_fail(EINVAL);
    if (error != 0) return fake_fail(error);
    if ((flags & SCREEN_DONT_BLOCK) == 0) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win) || win->buffer_count == 0) {
        result = EINVAL;
    } else {
        int i;
        for (i = 0; i < win->buffer_count; ++i) {
            if (win->buffers[i]->state == FAKE_BUFFER_FREE) {
                win->buffers[i]->state = FAKE_BUFFER_ACQUIRED;
                *pbuf = win->buffers[i];
                result = 0;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_DEQUEUE, 0) : fake_fail(result);
}

int screen_enqueue_render_buffer(screen_buffer_t buf)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_ENQUEUE, 0, 0, 0, NULL, buf);
    if (error != 0) return fake_fail(error);
    pthread_mutex_lock(&g_lock);
    if (buffer_find_locked(buf) == NULL || buf->state != FAKE_BUFFER_ACQUIRED) {
        result = EINVAL;
    } else {
        buf->state = FAKE_BUFFER_FREE;
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_ENQUEUE, 0) : fake_fail(result);
}

static void present_rect_locked(screen_window_t win, screen_buffer_t buf,
                                int x, int y, int w, int h)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w;
    int y1 = y + h;
    int row;
    if (x1 > win->displayed_size[0]) x1 = win->displayed_size[0];
    if (y1 > win->displayed_size[1]) y1 = win->displayed_size[1];
    for (row = y0; row < y1 && x0 < x1; ++row) {
        memcpy(win->displayed + ((size_t)row * (size_t)win->displayed_size[0] +
                                 (size_t)x0) * 4u,
               buf->pixels + (size_t)row * (size_t)buf->stride + (size_t)x0 * 4u,
               (size_t)(x1 - x0) * 4u);
    }
}

int screen_post_window(screen_window_t win, screen_buffer_t buf, int count,
                       const int *dirty_rects, int flags)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_POST, 0, flags, count, dirty_rects, win);
    if (error != 0) return fake_fail(error);
    if (count < 0 || (count > 0 && dirty_rects == NULL)) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win) || buffer_find_locked(buf) == NULL ||
        buf->window != win || buf->state != FAKE_BUFFER_ACQUIRED) {
        result = EINVAL;
    } else {
        int i;
        for (i = 0; i < count; ++i) {
            if (dirty_rects[i * 4 + 2] <= 0 || dirty_rects[i * 4 + 3] <= 0) {
                result = EINVAL;
                break;
            }
        }
        if (result == 0) {
            if (count == 0) {
                present_rect_locked(win, buf, 0, 0, buf->size[0], buf->size[1]);
            }
            for (i = 0; i < count; ++i) {
                present_rect_locked(win, buf, dirty_rects[i * 4], dirty_rects[i * 4 + 1],
                                    dirty_rects[i * 4 + 2], dirty_rects[i * 4 + 3]);
            }
            for (i = 0; i < win->buffer_count; ++i) {
                if (win->buffers[i]->state == FAKE_BUFFER_FRONT) {
                    win->buffers[i]->state = FAKE_BUFFER_FREE;
                }
            }
            buf->state = FAKE_BUFFER_FRONT;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_POST, 0) : fake_fail(result);
}

int screen_get_buffer_property_iv(screen_buffer_t buf, int pname, int *param)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_GET_BUFFER_IV, pname, 0, 0, NULL, buf);
    if (error != 0) return fake_fail(error);
    if (param == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (buffer_find_locked(buf) == NULL) {
        result = EINVAL;
    } else if (pname == SCREEN_PROPERTY_STRIDE) {
        param[0] = buf->stride;
    } else if (pname == SCREEN_PROPERTY_BUFFER_SIZE) {
        param[0] = buf->size[0];
        param[1] = buf->size[1];
    } else {
        result = EINVAL;
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_GET_BUFFER_IV, 0) : fake_fail(result);
}

int screen_get_buffer_property_pv(screen_buffer_t buf, int pname, void **param)
{
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_GET_BUFFER_PV, pname, 0, 0, NULL, buf);
    if (error != 0) return fake_fail(error);
    if (param == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (buffer_find_locked(buf) == NULL || pname != SCREEN_PROPERTY_POINTER) {
        result = EINVAL;
    } else {
        param[0] = buf->pixels;
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_GET_BUFFER_PV, 0) : fake_fail(result);
}

int screen_create_event(screen_event_t *pev)
{
    screen_event_t ev;
    int error = fake_enter(FAKE_SCREEN_OP_CREATE_EVENT, 0, 0, 0, NULL, NULL);
    if (pev == NULL) return fake_fail(EINVAL);
    *pev = NULL;
    if (error != 0) return fake_fail(error);
    ev = calloc(1, sizeof(*ev));
    if (ev == NULL) return fake_fail(ENOMEM);
    pthread_mutex_lock(&g_lock);
    g_live_events++;
    pthread_mutex_unlock(&g_lock);
    *pev = ev;
    return fake_done(FAKE_SCREEN_OP_CREATE_EVENT, 0);
}

int screen_destroy_event(screen_event_t ev)
{
    int error = fake_enter(FAKE_SCREEN_OP_DESTROY_EVENT, 0, 0, 0, NULL, ev);
    if (error != 0) return fake_fail(error);
    if (ev == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    g_live_events--;
    pthread_mutex_unlock(&g_lock);
    free(ev);
    return fake_done(FAKE_SCREEN_OP_DESTROY_EVENT, 0);
}

static int *event_iv_slot(fake_event_data_t *data, int pname, int *count)
{
    *count = 1;
    switch (pname) {
        case SCREEN_PROPERTY_TYPE: return &data->type;
        case SCREEN_PROPERTY_BUTTONS: return &data->buttons;
        case SCREEN_PROPERTY_MOUSE_WHEEL: return &data->wheel;
        case SCREEN_PROPERTY_SYM: return &data->sym;
        case SCREEN_PROPERTY_KEY_CAP: return &data->cap;
        case SCREEN_PROPERTY_FLAGS: return &data->flags;
        case SCREEN_PROPERTY_MODIFIERS: return &data->modifiers;
        case SCREEN_PROPERTY_SUBTYPE: return &data->subtype;
        case SCREEN_PROPERTY_NAME: return &data->name;
        case SCREEN_PROPERTY_POSITION: *count = 2; return data->position;
        case SCREEN_PROPERTY_SOURCE_POSITION: *count = 2; return data->source_position;
        case SCREEN_PROPERTY_DISPLACEMENT: *count = 2; return data->displacement;
        case SCREEN_PROPERTY_USER_DATA: *count = 4; return data->user_data;
        default: return NULL;
    }
}

int screen_set_event_property_iv(screen_event_t ev, int pname, const int *param)
{
    int count;
    int *slot;
    int error = fake_enter(FAKE_SCREEN_OP_SET_EVENT_IV, pname, 0, 0, NULL, ev);
    if (error != 0) return fake_fail(error);
    if (ev == NULL || param == NULL) return fake_fail(EINVAL);
    slot = event_iv_slot(&ev->data, pname, &count);
    if (slot == NULL) return fake_fail(EINVAL);
    memcpy(slot, param, (size_t)count * sizeof(int));
    return fake_done(FAKE_SCREEN_OP_SET_EVENT_IV, 0);
}

int screen_get_event_property_iv(screen_event_t ev, int pname, int *param)
{
    int count;
    int *slot;
    if (ev == NULL || param == NULL) return fake_fail(EINVAL);
    slot = event_iv_slot(&ev->data, pname, &count);
    if (slot == NULL) return fake_fail(EINVAL);
    memcpy(param, slot, (size_t)count * sizeof(int));
    return 0;
}

int screen_set_event_property_pv(screen_event_t ev, int pname, void **param)
{
    if (ev == NULL || param == NULL || pname != SCREEN_PROPERTY_WINDOW) {
        return fake_fail(EINVAL);
    }
    ev->data.window = (screen_window_t)param[0];
    return 0;
}

/* Like libscreen, a received event's window that the receiving context did
 * not create comes back as a fresh local handle on every query; the caller
 * must release it with screen_destroy_window(), and releasing it does not
 * destroy the window itself. Windows the receiver created come back as the
 * original handle, and windows that no longer exist as NULL. */
int screen_get_event_property_pv(screen_event_t ev, int pname, void **param)
{
    screen_window_t win;
    if (ev == NULL || param == NULL || pname != SCREEN_PROPERTY_WINDOW) {
        return fake_fail(EINVAL);
    }
    win = ev->data.window;
    if (win == NULL || ev->receiver == NULL) {
        param[0] = win;
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    if (!window_live_locked(win)) {
        win = NULL;
    } else if (win->alias || win->context != ev->receiver) {
        screen_window_t handle = calloc(1, sizeof(*handle));
        if (handle == NULL) {
            pthread_mutex_unlock(&g_lock);
            return fake_fail(ENOMEM);
        }
        handle->context = ev->receiver;
        handle->alias = true;
        handle->next = g_windows;
        g_windows = handle;
        win = handle;
    }
    pthread_mutex_unlock(&g_lock);
    param[0] = win;
    return 0;
}

int screen_send_event(screen_context_t ctx, screen_event_t ev, pid_t pid)
{
    screen_context_t target = NULL;
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_SEND_EVENT, 0, 0, 0, NULL, ctx);
    (void)pid;
    if (error != 0) return fake_fail(error);
    if (ev == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!context_live_locked(ctx)) {
        result = EINVAL;
    } else if (ev->data.window != NULL && window_live_locked(ev->data.window)) {
        target = ev->data.window->context;
    } else if ((ctx->flags & SCREEN_WINDOW_MANAGER_CONTEXT) == 0) {
        target = ctx;
    } else {
        result = EINVAL;
    }
    if (result == 0 && target->count == FAKE_EVENT_QUEUE_CAPACITY) result = EAGAIN;
    if (result == 0) {
        target->queue[(target->head + target->count) % FAKE_EVENT_QUEUE_CAPACITY] = ev->data;
        target->count++;
        pthread_cond_broadcast(&target->cond);
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_SEND_EVENT, 0) : fake_fail(result);
}

int fake_screen_inject_event(screen_context_t ctx, screen_event_t ev)
{
    int result = 0;
    if (ev == NULL) return fake_fail(EINVAL);
    pthread_mutex_lock(&g_lock);
    if (!context_live_locked(ctx)) {
        result = EINVAL;
    } else if (ctx->count == FAKE_EVENT_QUEUE_CAPACITY) {
        result = EAGAIN;
    } else {
        ctx->queue[(ctx->head + ctx->count) % FAKE_EVENT_QUEUE_CAPACITY] = ev->data;
        ctx->count++;
        pthread_cond_broadcast(&ctx->cond);
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? 0 : fake_fail(result);
}

static void deadline_after_ns(struct timespec *deadline, uint64_t timeout_ns)
{
    uint64_t nsec;
    clock_gettime(CLOCK_REALTIME, deadline);
    nsec = (uint64_t)deadline->tv_nsec + timeout_ns % 1000000000u;
    deadline->tv_sec += (time_t)(timeout_ns / 1000000000u + nsec / 1000000000u);
    deadline->tv_nsec = (long)(nsec % 1000000000u);
}

int screen_get_event(screen_context_t ctx, screen_event_t ev, uint64_t timeout)
{
    struct timespec deadline;
    int result = 0;
    int error = fake_enter(FAKE_SCREEN_OP_GET_EVENT, 0, 0, 0, NULL, ctx);
    if (error != 0) return fake_fail(error);
    if (ev == NULL) return fake_fail(EINVAL);
    if (timeout > FAKE_MAX_TIMEOUT_NS) timeout = FAKE_MAX_TIMEOUT_NS;
    deadline_after_ns(&deadline, timeout);
    pthread_mutex_lock(&g_lock);
    if (!context_live_locked(ctx)) {
        result = EINVAL;
    } else {
        while (ctx->count == 0 && timeout > 0) {
            if (pthread_cond_timedwait(&ctx->cond, &g_lock, &deadline) == ETIMEDOUT) break;
        }
        if (ctx->count > 0) {
            ev->data = ctx->queue[ctx->head];
            ctx->head = (ctx->head + 1u) % FAKE_EVENT_QUEUE_CAPACITY;
            ctx->count--;
        } else {
            memset(&ev->data, 0, sizeof(ev->data));
            ev->data.type = SCREEN_EVENT_NONE;
        }
        ev->receiver = ctx;
    }
    pthread_mutex_unlock(&g_lock);
    return result == 0 ? fake_done(FAKE_SCREEN_OP_GET_EVENT, 0) : fake_fail(result);
}
