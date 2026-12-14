#include <script/script_lua.h>
#include <ecs/ecs.h>
#include <physics/physics.h>
#include <platform/input.h>
#include <core/log.h>

#include <lua/lua.h>
#include <lua/lauxlib.h>
#include <lua/lualib.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Registry key under which the owning LuaScript* is stashed so the C bindings
 * can reach the host systems. */
#define BREAK_LS_REGKEY "BreakLuaScript"

static LuaScript *ls_from_state(lua_State *L) {
    lua_getfield(L, LUA_REGISTRYINDEX, BREAK_LS_REGKEY);
    LuaScript *ls = (LuaScript *)lua_touserdata(L, -1);
    lua_pop(L, 1);
    return ls;
}

typedef struct {
    u32 slot;
    u32 serial;
    lua_Integer public_id;
} LuaBodyIdPlan;

static bool lua_body_map_ready(const LuaScript *ls, const PhysicsWorld *pw) {
    return ls && pw && ls->body_map_epoch != 0u && ls->body_map_epoch != UINT32_MAX &&
           ls->body_map_capacity == pw->capacity && ls->body_map_capacity != 0u &&
           ls->body_serial && ls->body_generation && ls->body_epoch && ls->body_retired;
}

static bool lua_body_id_plan(LuaScript *ls, PhysicsWorld *pw, LuaBodyIdPlan *plan) {
    if (!plan || !lua_body_map_ready(ls, pw)) return false;
    u32 slot = 0;
    for (; slot < pw->count; slot++) {
        RigidBody *candidate = &pw->bodies[slot];
        if (physics_body_is_parked(candidate) && !candidate->retired) break;
    }
    if (slot == pw->count && pw->count >= pw->capacity) return false;
    if (slot >= pw->capacity || pw->bodies[slot].retired || ls->body_retired[slot]) return false;

    u64 serial = ls->body_serial[slot];
    if (serial == UINT32_MAX) {
        if (ls->body_epoch[slot] != 0u) {
            ls->body_retired[slot] = 1u;
            return false;
        }
        serial = 0u;
    } else {
        serial++;
    }
    u64 id = serial * (u64)ls->body_map_capacity + (u64)slot + 1u;
    if (id <= ls->body_public_cursor) {
        serial = (ls->body_public_cursor - (u64)slot - 1u) /
                 (u64)ls->body_map_capacity + 1u;
        if (serial > UINT32_MAX) {
            ls->body_retired[slot] = 1u;
            return false;
        }
        id = serial * (u64)ls->body_map_capacity + (u64)slot + 1u;
    }
    if (id > 0x1FFFFFFFFFFFFFu) {
        ls->body_retired[slot] = 1u;
        return false;
    }
    plan->slot = slot;
    plan->serial = (u32)serial;
    plan->public_id = (lua_Integer)id;
    return true;
}

static lua_Integer lua_body_id(LuaScript *ls, PhysicsBodyHandle body, const LuaBodyIdPlan *plan) {
    ls->body_serial[plan->slot] = plan->serial;
    ls->body_generation[plan->slot] = body.generation;
    ls->body_epoch[plan->slot] = ls->body_map_epoch;
    ls->body_public_cursor = (u64)plan->public_id;
    return plan->public_id;
}

static bool checked_body_handle(lua_State *L, PhysicsWorld *pw, int arg, PhysicsBodyHandle *out) {
    LuaScript *ls = ls_from_state(L);
    if (!lua_body_map_ready(ls, pw)) return false;
    lua_Integer packed = luaL_checkinteger(L, arg);
    if (packed <= 0) return false;
    u64 id = (u64)packed - 1u;
    u32 slot = (u32)(id % ls->body_map_capacity);
    u64 serial_wide = id / ls->body_map_capacity;
    if (serial_wide > UINT32_MAX) return false;
    u32 serial = (u32)serial_wide;
    if (slot >= pw->count || ls->body_retired[slot]) return false;
    if (ls->body_map_epoch == 1u && ls->body_serial[slot] == UINT32_MAX &&
        ls->body_epoch[slot] == 0u && serial == 0u) {
        ls->body_serial[slot] = 0u;
        ls->body_generation[slot] = pw->bodies[slot].generation;
        ls->body_epoch[slot] = ls->body_map_epoch;
    }
    if (ls->body_serial[slot] != serial || ls->body_epoch[slot] != ls->body_map_epoch) return false;
    out->index = slot;
    out->generation = ls->body_generation[slot];
    return physics_body_resolve(pw, *out) != NULL;
}

static RigidBody *checked_body(lua_State *L, PhysicsWorld *pw, int arg) {
    PhysicsBodyHandle body;
    if (!checked_body_handle(L, pw, arg, &body)) return NULL;
    return physics_body_resolve(pw, body);
}

/* NaN/Inf guard for vector components handed to physics: a single nonfinite
 * value poisons the broadphase for ALL bodies (collisions silently missed).
 * Matches the .script parser, which rejects nonfinite values (script.c).
 * On rejection the bindings no-op, same as an invalid body id. */
static bool checked_vec3_finite(f32 x, f32 y, f32 z) {
    return isfinite(x) && isfinite(y) && isfinite(z);
}

/* -------------------------------------------------------------------------
 *  engine.* bindings
 * ------------------------------------------------------------------------- */

static int l_log(lua_State *L) {
    const char *msg = luaL_checkstring(L, 1);
    LOG_INFO("[lua] %s", msg);
    return 0;
}

static int l_entity_count(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    World *w = ls ? (World *)ls->world : NULL;
    lua_pushinteger(L, w ? (lua_Integer)w->entity_count : 0);
    return 1;
}

static int l_body_count(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    PhysicsWorld *pw = ls ? (PhysicsWorld *)ls->physics : NULL;
    lua_pushinteger(L, pw ? (lua_Integer)pw->count : 0);
    return 1;
}

static int l_get_pos(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    RigidBody *b = checked_body(L, ls ? (PhysicsWorld *)ls->physics : NULL, 1);
    if (!b) return 0;
    lua_pushnumber(L, b->position.e[0]);
    lua_pushnumber(L, b->position.e[1]);
    lua_pushnumber(L, b->position.e[2]);
    return 3;
}

static int l_set_pos(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    PhysicsWorld *pw = ls ? (PhysicsWorld *)ls->physics : NULL;
    RigidBody *b = checked_body(L, pw, 1);
    if (!b) return 0;
    f32 x = (f32)luaL_checknumber(L, 2);
    f32 y = (f32)luaL_checknumber(L, 3);
    f32 z = (f32)luaL_checknumber(L, 4);
    if (!checked_vec3_finite(x, y, z)) return 0;
    b->position.e[0] = x;
    b->position.e[1] = y;
    b->position.e[2] = z;
    /* R423: teleporting must wake the body and force a BVH refit — a resting
     * body otherwise keeps its stale AABB at the old location and collisions
     * at the new one are missed. Mirrors the engine's own teleports (R374/
     * R375 in main.c). */
    b->rest_frames = 0;
    pw->bvh_dirty = true;
    return 0;
}

static int l_get_vel(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    RigidBody *b = checked_body(L, ls ? (PhysicsWorld *)ls->physics : NULL, 1);
    if (!b) return 0;
    lua_pushnumber(L, b->velocity.e[0]);
    lua_pushnumber(L, b->velocity.e[1]);
    lua_pushnumber(L, b->velocity.e[2]);
    return 3;
}

static int l_set_vel(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    RigidBody *b = checked_body(L, ls ? (PhysicsWorld *)ls->physics : NULL, 1);
    if (!b) return 0;
    f32 x = (f32)luaL_checknumber(L, 2);
    f32 y = (f32)luaL_checknumber(L, 3);
    f32 z = (f32)luaL_checknumber(L, 4);
    if (!checked_vec3_finite(x, y, z)) return 0;
    b->velocity.e[0] = x;
    b->velocity.e[1] = y;
    b->velocity.e[2] = z;
    return 0;
}

static int l_apply_impulse(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    PhysicsWorld *pw = ls ? (PhysicsWorld *)ls->physics : NULL;
    PhysicsBodyHandle idx;
    if (!checked_body_handle(L, pw, 1, &idx)) return 0;
    Vec3 imp = vec3((f32)luaL_checknumber(L, 2),
                    (f32)luaL_checknumber(L, 3),
                    (f32)luaL_checknumber(L, 4));
    if (!checked_vec3_finite(imp.e[0], imp.e[1], imp.e[2])) return 0;
    physics_body_apply_impulse(pw, idx, imp);
    return 0;
}

static int l_spawn(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    PhysicsWorld *pw = ls ? (PhysicsWorld *)ls->physics : NULL;
    if (!pw) { lua_pushinteger(L, 0); return 1; }
    Vec3 pos = vec3((f32)luaL_checknumber(L, 1),
                    (f32)luaL_checknumber(L, 2),
                    (f32)luaL_checknumber(L, 3));
    f32 mass = (f32)luaL_optnumber(L, 4, 1.0);
    /* A nonfinite position or mass would poison the whole physics world —
     * refuse the spawn and return the invalid id (0). */
    if (!checked_vec3_finite(pos.e[0], pos.e[1], pos.e[2]) || !isfinite(mass)) {
        lua_pushinteger(L, 0);
        return 1;
    }
    LuaBodyIdPlan plan;
    if (!lua_body_id_plan(ls, pw, &plan)) {
        lua_pushinteger(L, 0);
        return 1;
    }
    PhysicsBodyHandle id = physics_body_create(pw, pos, vec3(0.5f, 0.5f, 0.5f), mass, false, 0);
    lua_Integer public_id = physics_body_handle_is_valid(id) ? lua_body_id(ls, id, &plan) : 0;
    lua_pushinteger(L, public_id);
    return 1;
}

static int l_body_set_ccd(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    PhysicsWorld *pw = ls ? (PhysicsWorld *)ls->physics : NULL;
    PhysicsBodyHandle idx;
    if (!checked_body_handle(L, pw, 1, &idx)) return 0;
    bool on = lua_toboolean(L, 2);
    physics_body_set_ccd(pw, idx, on);
    return 0;
}

static int l_key_down(lua_State *L) {
    LuaScript *ls = ls_from_state(L);
    InputState *in = ls ? (InputState *)ls->input : NULL;
    lua_Integer key = luaL_checkinteger(L, 1);
    bool down = false;
    if (in && key >= 0 && key < 512) down = input_key_down(in, (int)key);
    lua_pushboolean(L, down);
    return 1;
}

static const luaL_Reg k_engine_api[] = {
    { "log",          l_log },
    { "entity_count", l_entity_count },
    { "body_count",   l_body_count },
    { "get_pos",      l_get_pos },
    { "set_pos",      l_set_pos },
    { "get_vel",      l_get_vel },
    { "set_vel",      l_set_vel },
    { "apply_impulse",l_apply_impulse },
    { "spawn",        l_spawn },
    { "body_set_ccd", l_body_set_ccd },
    { "key_down",     l_key_down },
    { NULL, NULL },
};

/* -------------------------------------------------------------------------
 *  Lifecycle
 * ------------------------------------------------------------------------- */

bool lua_script_init(LuaScript *ls) {
    if (!ls) return false;
    memset(ls, 0, sizeof(*ls));
    ls->L = luaL_newstate();
    if (!ls->L) return false;
    luaL_openlibs(ls->L);

    /* Stash the owning struct so bindings can reach the host systems. */
    lua_pushlightuserdata(ls->L, ls);
    lua_setfield(ls->L, LUA_REGISTRYINDEX, BREAK_LS_REGKEY);

    /* engine.* table. */
    luaL_newlib(ls->L, k_engine_api);
    lua_setglobal(ls->L, "engine");
    return true;
}

void lua_script_shutdown(LuaScript *ls) {
    if (!ls) return;
    if (ls->L) lua_close(ls->L);
    free(ls->body_serial);
    free(ls->body_generation);
    free(ls->body_epoch);
    free(ls->body_retired);
    memset(ls, 0, sizeof(*ls));
}

void lua_script_bind_host(LuaScript *ls, void *world, void *physics, void *input) {
    if (!ls) return;
    PhysicsWorld *pw = (PhysicsWorld *)physics;
    if (ls->physics == physics && pw && ls->body_map_capacity == pw->capacity &&
        ls->body_serial && ls->body_generation && ls->body_epoch && ls->body_retired) {
        ls->world = world;
        ls->input = input;
        return;
    }
    if (ls->body_map_epoch != UINT32_MAX) ls->body_map_epoch++;
    free(ls->body_serial);
    free(ls->body_generation);
    free(ls->body_epoch);
    free(ls->body_retired);
    ls->body_serial = NULL;
    ls->body_generation = NULL;
    ls->body_epoch = NULL;
    ls->body_retired = NULL;
    ls->body_map_capacity = 0;
    ls->world = world;
    ls->physics = physics;
    ls->input = input;
    if (ls->body_map_epoch == UINT32_MAX || !pw || pw->capacity == 0u) return;
#if SIZE_MAX < UINT64_MAX
    if ((u64)pw->capacity > (u64)SIZE_MAX / (4u * sizeof(u32))) return;
#endif
    u32 *serial = (u32 *)malloc(pw->capacity * sizeof(u32));
    u32 *generation = (u32 *)malloc(pw->capacity * sizeof(u32));
    u32 *epoch = (u32 *)calloc(pw->capacity, sizeof(u32));
    u8 *retired = (u8 *)calloc(pw->capacity, sizeof(u8));
    if (!serial || !generation || !epoch || !retired) {
        free(serial);
        free(generation);
        free(epoch);
        free(retired);
        return;
    }
    for (u32 i = 0; i < pw->capacity; i++) serial[i] = UINT32_MAX;
    ls->body_serial = serial;
    ls->body_generation = generation;
    ls->body_epoch = epoch;
    ls->body_retired = retired;
    ls->body_map_capacity = pw->capacity;
}

/* -------------------------------------------------------------------------
 *  Protected host access to the global table
 *
 *  Scripts may install a metatable on _G (e.g. a "strict globals" guard
 *  whose __index/__newindex raise). Host-side global access therefore uses
 *  raw reads/writes only, and every host sequence that can still raise
 *  (string interning and table growth can fail with LUA_ERRMEM; hook calls
 *  run script code) executes inside a C function entered through lua_pcall.
 *  No Lua error raised on a host path can reach the panic handler and abort
 *  the process. Pushing a light C function and a lightuserdata does not
 *  allocate.
 * ------------------------------------------------------------------------- */

/* Runs fn(ud) under lua_pcall. On failure the error object is left on top of
 * the stack for the caller to log and pop. */
static bool ls_pcall(lua_State *L, lua_CFunction fn, void *ud) {
    lua_pushcfunction(L, fn);
    lua_pushlightuserdata(L, ud);
    return lua_pcall(L, 1, 0, 0) == LUA_OK;
}

/* Error text for logging. A number error object is formatted into `buf`
 * instead of being converted in place (lua_tostring on a number allocates,
 * and this runs outside any pcall). */
static const char *ls_error_text(lua_State *L, char *buf, size_t cap) {
    if (lua_type(L, -1) == LUA_TSTRING) return lua_tostring(L, -1);
    if (lua_type(L, -1) == LUA_TNUMBER) {
        snprintf(buf, cap, "%.14g", (double)lua_tonumber(L, -1));
        return buf;
    }
    return "(non-string error object)";
}

/* Logs "Lua <prefix> (<what>): <error>" (or "Lua <prefix>: <error>" when
 * `what` is NULL) for the error object on top of the stack, then pops it. */
static void ls_log_pop_error(lua_State *L, const char *prefix, const char *what) {
    char num[64];
    const char *text = ls_error_text(L, num, sizeof(num));
    if (what) {
        LOG_ERROR("Lua %s (%s): %s", prefix, what, text);
    } else {
        LOG_ERROR("Lua %s: %s", prefix, text);
    }
    lua_pop(L, 1);
}

/* Pushes the raw value of global `name`; returns its type. Protected
 * callers only (lua_pushstring may allocate). */
static int ls_rawget_global(lua_State *L, const char *name) {
    lua_pushglobaltable(L);
    lua_pushstring(L, name);
    int type = lua_rawget(L, -2);
    lua_remove(L, -2);
    return type;
}

typedef struct {
    bool has_start;
    bool has_update;
    bool has_spawn;
} LuaHookFlags;

static int ls_op_refresh_hooks(lua_State *L) {
    LuaHookFlags *f = (LuaHookFlags *)lua_touserdata(L, 1);
    f->has_start  = ls_rawget_global(L, "on_start")  == LUA_TFUNCTION; lua_pop(L, 1);
    f->has_update = ls_rawget_global(L, "on_update") == LUA_TFUNCTION; lua_pop(L, 1);
    f->has_spawn  = ls_rawget_global(L, "on_spawn")  == LUA_TFUNCTION; lua_pop(L, 1);
    return 0;
}

/* On failure (OOM) the previous hook flags are kept: a stale true flag is
 * harmless because every call re-checks the global. */
static void refresh_hooks(LuaScript *ls) {
    LuaHookFlags f = { false, false, false };
    if (!ls_pcall(ls->L, ls_op_refresh_hooks, &f)) {
        ls_log_pop_error(ls->L, "hook lookup error", NULL);
        return;
    }
    ls->has_start = f.has_start;
    ls->has_update = f.has_update;
    ls->has_spawn = f.has_spawn;
}

static bool run_loaded_chunk(LuaScript *ls, const char *what);

/* Snapshot the global table (raw) in a registry-held Lua table; the ref is
 * written through the lightuserdata argument. This is only used around
 * script loading/reloading, so the temporary Lua allocation stays off the
 * per-frame hook path. */
static int ls_op_snapshot_globals(lua_State *L) {
    int *out_ref = (int *)lua_touserdata(L, 1);
    lua_pushglobaltable(L);
    int globals = lua_absindex(L, -1);
    lua_newtable(L);
    int snapshot = lua_absindex(L, -1);

    lua_pushnil(L);
    while (lua_next(L, globals) != 0) {
        lua_pushvalue(L, -2); /* key */
        lua_pushvalue(L, -2); /* value */
        lua_rawset(L, snapshot);
        lua_pop(L, 1); /* value; retain key for lua_next */
    }
    lua_remove(L, globals); /* retain snapshot for the registry ref */
    *out_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

/* Restores the raw global table to the snapshot whose registry ref is
 * passed through the lightuserdata argument. The metatable of _G is not
 * part of the snapshot. */
static int ls_op_restore_globals(lua_State *L) {
    const int *snapshot_ref = (const int *)lua_touserdata(L, 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, *snapshot_ref);
    int snapshot = lua_absindex(L, -1);
    lua_pushglobaltable(L);
    int globals = lua_absindex(L, -1);
    lua_newtable(L);
    int removals = lua_absindex(L, -1);
    u32 removal_count = 0u;

    /* Collect candidate-created keys before mutating the global table. */
    lua_pushnil(L);
    while (lua_next(L, globals) != 0) {
        lua_pushvalue(L, -2);
        bool existed = lua_rawget(L, snapshot) != LUA_TNIL;
        lua_pop(L, 1);
        if (!existed) {
            lua_pushvalue(L, -2);
            lua_rawseti(L, removals, (lua_Integer)++removal_count);
        }
        lua_pop(L, 1); /* value; retain key for lua_next */
    }

    for (u32 i = 1u; i <= removal_count; i++) {
        lua_rawgeti(L, removals, (lua_Integer)i);
        lua_pushnil(L);
        lua_rawset(L, globals);
    }

    lua_pushnil(L);
    while (lua_next(L, snapshot) != 0) {
        lua_pushvalue(L, -2); /* key */
        lua_pushvalue(L, -2); /* value */
        lua_rawset(L, globals);
        lua_pop(L, 1); /* value; retain key for lua_next */
    }

    lua_pop(L, 3); /* removals, globals, snapshot */
    return 0;
}

/* Runs the loaded chunk on top of the stack (pops it). A failed chunk has
 * its raw global writes rolled back; a snapshot failure (OOM) fails the
 * load before the chunk runs. */
static bool run_loaded_chunk_transactional(LuaScript *ls, const char *what) {
    int snapshot_ref = LUA_NOREF;
    if (!ls_pcall(ls->L, ls_op_snapshot_globals, &snapshot_ref)) {
        ls_log_pop_error(ls->L, "snapshot error", what);
        lua_pop(ls->L, 1); /* chunk */
        return false;
    }
    bool ok = run_loaded_chunk(ls, what);
    if (!ok && !ls_pcall(ls->L, ls_op_restore_globals, &snapshot_ref)) {
        ls_log_pop_error(ls->L, "restore error", what);
    }
    luaL_unref(ls->L, LUA_REGISTRYINDEX, snapshot_ref);
    return ok;
}

/* Run the chunk currently on top of the stack (a loaded function). Pops it.
 * Logs and returns false on runtime error. */
static bool run_loaded_chunk(LuaScript *ls, const char *what) {
    if (lua_pcall(ls->L, 0, 0, 0) != LUA_OK) {
        ls_log_pop_error(ls->L, "run error", what);
        return false;
    }
    refresh_hooks(ls);
    ls->loaded = true;
    return true;
}

bool lua_script_load_string(LuaScript *ls, const char *code, const char *chunk_name) {
    if (!ls || !ls->L || !code) return false;
    if (luaL_loadbuffer(ls->L, code, strlen(code),
                        chunk_name ? chunk_name : "=chunk") != LUA_OK) {
        LOG_ERROR("Lua compile error: %s", lua_tostring(ls->L, -1));
        lua_pop(ls->L, 1);
        return false;
    }
    return run_loaded_chunk_transactional(ls, chunk_name ? chunk_name : "chunk");
}

static u32 file_mtime(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (u32)st.st_mtime;
}

static bool lua_script_file_size_ok(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long sz = ftell(f);
    fclose(f);
    if (sz < 0 || (u64)sz > (u64)LUA_SCRIPT_MAX_FILE_BYTES) {
        LOG_WARN("Lua script: %s too large (%ld bytes)", path, sz);
        return false;
    }
    return true;
}

bool lua_script_load(LuaScript *ls, const char *path) {
    if (!ls || !ls->L || !path) return false;
    /* Hot reload uses this fixed-size path field, so never retain a truncated
     * identity after successfully executing a different full path. */
    if (strlen(path) >= sizeof(ls->path)) return false;
    if (!lua_script_file_size_ok(path)) return false;
    if (luaL_loadfile(ls->L, path) != LUA_OK) {
        LOG_ERROR("Lua load error: %s", lua_tostring(ls->L, -1));
        lua_pop(ls->L, 1);
        return false;
    }
    bool ok = run_loaded_chunk_transactional(ls, path);
    if (ok) {
        snprintf(ls->path, sizeof(ls->path), "%s", path);
        ls->last_mtime = file_mtime(path);
        LOG_INFO("Lua script loaded: %s (start=%d update=%d spawn=%d)",
                 path, ls->has_start, ls->has_update, ls->has_spawn);
    }
    return ok;
}

void lua_script_reload_if_changed(LuaScript *ls) {
    if (!ls || !ls->L || ls->path[0] == '\0') return;
    u32 mt = file_mtime(ls->path);
    if (mt != 0 && mt != ls->last_mtime) {
        if (!lua_script_file_size_ok(ls->path)) return;
        if (luaL_loadfile(ls->L, ls->path) != LUA_OK) {
            LOG_ERROR("Lua reload error: %s", lua_tostring(ls->L, -1));
            lua_pop(ls->L, 1);
            return;
        }
        if (run_loaded_chunk_transactional(ls, ls->path)) {
            ls->last_mtime = mt;
            LOG_INFO("Lua script reloaded: %s", ls->path);
        }
    }
}

/* -------------------------------------------------------------------------
 *  Hook invocation
 * ------------------------------------------------------------------------- */

typedef struct {
    const char *fn_name;
    bool        with_dt;
    lua_Number  dt;
    bool        found;  /* out: the global was a function */
} LuaHookCall;

/* Looks the hook up raw and calls it; a hook error propagates to the
 * enclosing ls_pcall exactly as a direct lua_pcall of the hook would. */
static int ls_op_call_hook(lua_State *L) {
    LuaHookCall *c = (LuaHookCall *)lua_touserdata(L, 1);
    if (ls_rawget_global(L, c->fn_name) != LUA_TFUNCTION) {
        lua_pop(L, 1);
        return 0;
    }
    c->found = true;
    if (c->with_dt) lua_pushnumber(L, c->dt);
    lua_call(L, c->with_dt ? 1 : 0, 0);
    return 0;
}

bool lua_script_call_void(LuaScript *ls, const char *fn_name) {
    if (!ls || !ls->L || !fn_name) return false;
    LuaHookCall c;
    memset(&c, 0, sizeof(c));
    c.fn_name = fn_name;
    if (!ls_pcall(ls->L, ls_op_call_hook, &c)) {
        ls_log_pop_error(ls->L, "call error", fn_name);
        return false;
    }
    return c.found;
}

void lua_script_call_start(LuaScript *ls) {
    if (ls && ls->has_start) lua_script_call_void(ls, "on_start");
}

void lua_script_call_spawn(LuaScript *ls) {
    if (ls && ls->has_spawn) lua_script_call_void(ls, "on_spawn");
}

void lua_script_call_update(LuaScript *ls, f32 dt) {
    if (!ls || !ls->L || !ls->has_update) return;
    LuaHookCall c;
    memset(&c, 0, sizeof(c));
    c.fn_name = "on_update";
    c.with_dt = true;
    c.dt = (lua_Number)dt;
    if (!ls_pcall(ls->L, ls_op_call_hook, &c)) {
        ls_log_pop_error(ls->L, "on_update error", NULL);
    }
}

/* -------------------------------------------------------------------------
 *  Global number exchange (raw: _G metamethods are not consulted)
 * ------------------------------------------------------------------------- */

typedef struct {
    const char *name;
    f64         value;  /* in for set; in (fallback) / out for get */
} LuaNumberAccess;

static int ls_op_set_number(lua_State *L) {
    const LuaNumberAccess *a = (const LuaNumberAccess *)lua_touserdata(L, 1);
    lua_pushglobaltable(L);
    lua_pushstring(L, a->name);
    lua_pushnumber(L, (lua_Number)a->value);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    return 0;
}

static int ls_op_get_number(lua_State *L) {
    LuaNumberAccess *a = (LuaNumberAccess *)lua_touserdata(L, 1);
    ls_rawget_global(L, a->name);
    if (lua_isnumber(L, -1)) a->value = (f64)lua_tonumber(L, -1);
    lua_pop(L, 1);
    return 0;
}

void lua_script_set_number(LuaScript *ls, const char *name, f64 value) {
    if (!ls || !ls->L || !name) return;
    LuaNumberAccess a;
    a.name = name;
    a.value = value;
    if (!ls_pcall(ls->L, ls_op_set_number, &a)) {
        ls_log_pop_error(ls->L, "set_number error", name);
    }
}

f64 lua_script_get_number(LuaScript *ls, const char *name, f64 fallback) {
    if (!ls || !ls->L || !name) return fallback;
    LuaNumberAccess a;
    a.name = name;
    a.value = fallback;
    if (!ls_pcall(ls->L, ls_op_get_number, &a)) {
        lua_pop(ls->L, 1);
        return fallback;
    }
    return a.value;
}
