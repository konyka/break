#pragma once

#include <script/break_lua.h>

#define BREAK_LUA_TABLE_MAX_NODES 256u
#define BREAK_LUA_TABLE_MAX_DEPTH 16u
#define BREAK_LUA_TABLE_MAX_STRING 127u
#define BREAK_LUA_TABLE_NONE UINT32_MAX

typedef struct BreakLuaTable BreakLuaTable;

typedef enum BreakLuaTableValueType {
    BREAK_LUA_TABLE_NIL = 0,
    BREAK_LUA_TABLE_BOOL,
    BREAK_LUA_TABLE_NUMBER,
    BREAK_LUA_TABLE_STRING,
    BREAK_LUA_TABLE_TABLE,
    BREAK_LUA_TABLE_HOST_HANDLE,
    /* A Lua function as a function-reference handle (the same slots as
     * break_lua_runtime_ref_function): call it with
     * break_lua_runtime_call_ref, release it with
     * break_lua_runtime_unref_function. */
    BREAK_LUA_TABLE_FUNCTION,
    /* Opaque, non-owning lightuserdata identity; never dereferenced here.
     * Lua can compare it and stringify its address. The host must not supply
     * address-sensitive values and owns the pointee's entire lifetime. */
    BREAK_LUA_TABLE_LIGHTUSERDATA,
    /* Arbitrary full userdata pinned in the Lua registry. The caller owns the
     * reference and releases it with break_lua_runtime_unref_userdata. */
    BREAK_LUA_TABLE_USERDATA
} BreakLuaTableValueType;

typedef struct BreakLuaTableValue {
    BreakLuaTableValueType type;
    union {
        bool b;
        /* NUMBER is a canonical f32 value widened into this f64 member on
         * builder input and Lua-result extraction. */
        f64 n;
        struct {
            const char *data;
            u32 len;
        } s;
        BreakLuaHostHandle handle;
        u32 function_ref;
        void *light_userdata;
        u32 userdata_ref;
    } as;
} BreakLuaTableValue;

typedef struct BreakLuaTableNodeInfo {
    bool key_is_integer;
    i64 integer_key;
    const char *key;
    u32 key_len;
    u32 first_child;
    u32 next_sibling;
    u32 depth;
    BreakLuaTableValue value;
} BreakLuaTableNodeInfo;

BreakLuaTable *break_lua_table_create(u32 node_capacity, u32 max_depth,
                                      u32 max_string_bytes);
void break_lua_table_destroy(BreakLuaTable *table);
void break_lua_table_clear(BreakLuaTable *table);
u32 break_lua_table_root(const BreakLuaTable *table);
u32 break_lua_table_count(const BreakLuaTable *table);

BreakLuaError break_lua_table_add(BreakLuaTable *table, u32 parent,
                                  const char *key, usize key_len,
                                  const BreakLuaTableValue *value,
                                  u32 *out_node);
BreakLuaError break_lua_table_add_index(BreakLuaTable *table, u32 parent,
                                        i64 key,
                                        const BreakLuaTableValue *value,
                                        u32 *out_node);
BreakLuaError break_lua_table_node(const BreakLuaTable *table, u32 node,
                                   BreakLuaTableNodeInfo *out);

/* Calls a module function with `argument` as its single table argument and
 * reads the returned table into `result`. A FUNCTION node in `argument` must
 * name a pinned handle (INVALID otherwise, before Lua runs) and reaches Lua
 * as that function. Every function value in the returned table is pinned
 * into a new handle that the caller owns and must release; handles held by
 * the previous `result` are not released by the call. Arbitrary full userdata
 * is likewise pinned into an independent userdata-reference slot and released
 * with break_lua_runtime_unref_userdata. A USERDATA argument must name a used
 * slot (INVALID otherwise, before Lua runs) and reaches Lua as the original
 * object. On any failure the previous `result` is kept and every reference
 * the call pinned is released (OVERLOAD when the relevant slots run out).
 * A thread ends only the current table's iteration and commits its valid
 * prefix; later siblings in that table are skipped, while a parent table
 * continues normally. This is successful early termination, not an error.
 * Finite non-integer numeric keys in C int range are truncated toward zero
 * and widened to i64. NaN, infinity and out-of-range numeric keys fail
 * atomically; existing Lua integer-subtype keys retain their i64 values.
 */
BreakLuaError break_lua_runtime_call_table(BreakLuaRuntime *runtime,
                                            const char *module_name,
                                            const char *function_name,
                                            const BreakLuaTable *argument,
                                            BreakLuaTable *result);
