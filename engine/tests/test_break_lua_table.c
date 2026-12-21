#include "test_framework.h"
#include <script/break_lua_table.h>
#include <script/break_lua_test_hooks.h>
#include <script/break_lua_internal.h>

#include <lua/lua.h>

#include <string.h>
#include <errno.h>
#include <stdint.h>

static const char kEcho[] =
    "function echo(value)\n"
    "    return value\n"
    "end\n"
    "function inspect(value)\n"
    "    return {text = tostring(value.opaque), kind = type(value.opaque)}\n"
    "end\n"
    "function make_full_userdata()\n"
    "    return {v = full_userdata or u0}\n"
    "end\n"
    "function scalar_userdata() return u0 end\n"
    "function scalar_pair() return u0, u1 end\n"
    "function same(value)\n"
    "    return {same = value.a == value.b}\n"
    "end\n"
    "function thread_prefix()\n"
    "    return {[1] = 1, [2] = thread_userdata, [3] = 3, [4] = 4}\n"
    "end\n"
    "function thread_nested()\n"
    "    return {first = 7, child = {[1] = 1, [2] = thread_userdata, [3] = 3}, last = 8}\n"
    "end\n"
    "function many_userdata()\n"
    "    return {u0=u0,u1=u1,u2=u2,u3=u3,u4=u4,u5=u5,u6=u6,u7=u7,\n"
    "            u8=u8,u9=u9,u10=u10,u11=u11,u12=u12,u13=u13,u14=u14,u15=u15,\n"
    "            u16=u16}\n"
    "end\n";

static const char kNumbers[] =
    "function values()\n"
    "    return {large = 16777217, fraction = 0.1, negative = -16777219}\n"
    "end\n";

static const char kBadReturns[] =
    "function deep()\n"
    "    local root = {}\n"
    "    local cursor = root\n"
    "    for i = 1, 20 do cursor.child = {}; cursor = cursor.child end\n"
    "    return root\n"
    "end\n"
    "function wide()\n"
    "    local value = {}\n"
    "    for i = 1, 20 do value[i] = i end\n"
    "    return value\n"
    "end\n"
    "function long_string()\n"
    "    return {v = '12345678'}\n"
    "end\n"
    "function cycle()\n"
    "    local value = {}\n"
    "    value.self = value\n"
    "    return value\n"
    "end\n"
    "function fractional()\n"
    "    return {[1.5] = 1, [-1.5] = 2}\n"
    "end\n"
    "function infinite()\n"
    "    return {[1/0] = 1}\n"
    "end\n"
    "function negative_infinite()\n"
    "    return {[-1/0] = 1}\n"
    "end\n"
    "function too_large()\n"
    "    return {[1e20] = 1}\n"
    "end\n"
    "function negative_too_large()\n"
    "    return {[-1e20] = 1}\n"
    "end\n"
    "function shared()\n"
    "    local child = {value = 7}\n"
    "    return {a = child, b = child}\n"
    "end\n"
    "function shared_over_limit()\n"
    "    local child = {value = 7}\n"
    "    return {a = child, b = child, extra = '123456789'}\n"
    "end\n";

static const char kFunctions[] =
    "function make()\n"
    "    return {n = 1, twice = function(x) return x * 2 end,\n"
    "            inner = {add = function(a, b) return a + b end}}\n"
    "end\n"
    "function apply(t)\n"
    "    return {v = t.f(5)}\n"
    "end\n"
    "function triple(x)\n"
    "    return x * 3\n"
    "end\n"
    "function many()\n"
    "    local t = {}\n"
    "    for i = 1, 17 do t[i] = function() return i end end\n"
    "    return t\n"
    "end\n"
    "function then_too_long()\n"
    "    return {a = function() end, b = function() end, z = '1234567890123456789'}\n"
    "end\n"
    "function three()\n"
    "    return {a = function() return 1 end, b = function() return 2 end,\n"
    "            c = function() return 3 end}\n"
    "end\n";

static BreakLuaTableValue table_value(void)
{
    BreakLuaTableValue value;
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_TABLE;
    return value;
}

static BreakLuaTableValue number_value(double number)
{
    BreakLuaTableValue value;
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_NUMBER;
    value.as.n = number;
    return value;
}

static BreakLuaTableValue bool_value(bool boolean)
{
    BreakLuaTableValue value;
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_BOOL;
    value.as.b = boolean;
    return value;
}

static BreakLuaTableValue string_value(const char *string, u32 len)
{
    BreakLuaTableValue value;
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_STRING;
    value.as.s.data = string;
    value.as.s.len = len;
    return value;
}

static BreakLuaTableValue handle_value(BreakLuaHostHandle handle)
{
    BreakLuaTableValue value;
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_HOST_HANDLE;
    value.as.handle = handle;
    return value;
}

/* ISO C leaves %p implementation-defined (case, 0x prefix, width), so the
 * text Lua produced is compared by value: an optional 0x/0X prefix, then
 * hexadecimal digits and nothing else. */
static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool parse_pointer_text(const char *text, uintptr_t *out) {
    const char *digits = text;
    const char *cursor;
    unsigned long long value;
    if (!text || !out) return false;
    if (strncmp(text, "0x", 2) == 0 || strncmp(text, "0X", 2) == 0) digits = text + 2;
    if (*digits == '\0') return false;
    for (cursor = digits; *cursor != '\0'; ++cursor) {
        if (!is_hex_digit(*cursor)) return false;
    }
    errno = 0;
    value = strtoull(digits, NULL, 16);
    if (errno == ERANGE || value > (unsigned long long)UINTPTR_MAX) return false;
    *out = (uintptr_t)value;
    return true;
}

static u32 named_child(const BreakLuaTable *table, u32 parent, const char *name)
{
    BreakLuaTableNodeInfo info;
    u32 id;
    if (break_lua_table_node(table, parent, &info) != BREAK_LUA_OK) {
        return UINT32_MAX;
    }
    id = info.first_child;
    while (id != UINT32_MAX) {
        if (break_lua_table_node(table, id, &info) != BREAK_LUA_OK) {
            return UINT32_MAX;
        }
        if (!info.key_is_integer && info.key_len == strlen(name) &&
            memcmp(info.key, name, info.key_len) == 0) {
            return id;
        }
        id = info.next_sibling;
    }
    return UINT32_MAX;
}

static u32 integer_child(const BreakLuaTable *table, u32 parent, i64 wanted)
{
    BreakLuaTableNodeInfo info;
    u32 id;
    if (break_lua_table_node(table, parent, &info) != BREAK_LUA_OK) {
        return UINT32_MAX;
    }
    id = info.first_child;
    while (id != UINT32_MAX) {
        if (break_lua_table_node(table, id, &info) != BREAK_LUA_OK) {
            return UINT32_MAX;
        }
        if (info.key_is_integer && info.integer_key == wanted) {
            return id;
        }
        id = info.next_sibling;
    }
    return UINT32_MAX;
}

static bool module_table_has_post_thread_integer_key(lua_State *L, int env_ref)
{
    int base = lua_gettop(L);
    bool saw_thread = false;
    bool found = false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, env_ref);
    lua_pushliteral(L, "thread_prefix");
    lua_rawget(L, -2);
    lua_remove(L, -2);
    if (lua_pcall(L, 0, 1, 0) != LUA_OK || !lua_istable(L, -1)) {
        lua_settop(L, base);
        return false;
    }
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -1) == LUA_TTHREAD) {
            saw_thread = true;
        } else if (saw_thread && lua_isinteger(L, -2) &&
                   lua_tointeger(L, -2) == 4) {
            found = true;
        }
        lua_pop(L, 1);
    }
    lua_settop(L, base);
    return found;
}

TEST(table_create_validates_hard_limits)
{
    ASSERT_TRUE(break_lua_table_create(0u, 1u, 1u) == NULL);
    ASSERT_TRUE(break_lua_table_create(BREAK_LUA_TABLE_MAX_NODES + 1u, 1u, 1u) == NULL);
    ASSERT_TRUE(break_lua_table_create(4u, 0u, 1u) == NULL);
    ASSERT_TRUE(break_lua_table_create(4u, BREAK_LUA_TABLE_MAX_DEPTH + 1u, 1u) == NULL);
    ASSERT_TRUE(break_lua_table_create(4u, 1u, 0u) == NULL);
    ASSERT_TRUE(break_lua_table_create(4u, 1u, BREAK_LUA_TABLE_MAX_STRING + 1u) == NULL);
    break_lua_table_destroy(NULL);
}

TEST(table_builder_enforces_depth_node_and_string_bounds_atomically)
{
    BreakLuaTable *table = break_lua_table_create(4u, 1u, 3u);
    BreakLuaTableValue table_kind = table_value();
    BreakLuaTableValue number = number_value(7.0);
    BreakLuaTableValue string = string_value("xyz", 3u);
    BreakLuaTableValue too_long = string_value("abcd", 4u);
    u32 root;
    u32 child = 0u;
    u32 node = 0u;
    u32 before;
    ASSERT_NOT_NULL(table);
    root = break_lua_table_root(table);
    ASSERT_EQ(root, 0u);
    ASSERT_EQ(break_lua_table_count(table), 1u);
    ASSERT_EQ(break_lua_table_add(table, root, "c", 1u, &table_kind, &child),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(table, child, "d", 1u, &table_kind, &node),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(table), 2u);

    ASSERT_EQ(break_lua_table_add(table, child, "abc", 3u, &string, &node),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add_index(table, root, 9, &number, &node),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(table), 4u);
    before = break_lua_table_count(table);
    ASSERT_EQ(break_lua_table_add_index(table, root, 10, &number, &node),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(table), before);
    ASSERT_EQ(break_lua_table_add(table, root, "abcd", 4u, &number, &node),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_add(table, root, "ok", 2u, &too_long, &node),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(table), before);
    break_lua_table_destroy(table);
}

TEST(table_builder_stores_reference_float_numbers)
{
    BreakLuaTable *table = break_lua_table_create(3u, 1u, 8u);
    BreakLuaTableValue value = number_value(16777217.0);
    BreakLuaTableNodeInfo info;
    u32 large = 0u;
    u32 fraction = 0u;
    ASSERT_NOT_NULL(table);
    ASSERT_EQ(break_lua_table_add(table, break_lua_table_root(table),
                                  "large", 5u, &value, &large), BREAK_LUA_OK);
    value = number_value(0.1);
    ASSERT_EQ(break_lua_table_add(table, break_lua_table_root(table),
                                  "fraction", 8u, &value, &fraction), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_node(table, large, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_EQ(info.value.as.n, 16777216.0);
    ASSERT_EQ(break_lua_table_node(table, fraction, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_EQ(info.value.as.n, 0.100000001490116119384765625);
    break_lua_table_destroy(table);
}

TEST(table_call_round_trips_nested_values_keys_and_host_handle)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(16u, 2u, 16u);
    BreakLuaTable *output = break_lua_table_create(16u, 2u, 16u);
    BreakLuaHostHandle handle = {0u, 0u};
    BreakLuaTableValue value;
    BreakLuaTableNodeInfo info;
    u32 root;
    u32 child = 0u;
    u32 node = 0u;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_host_handle_acquire(rt, 0xabcdefu, &handle),
              BREAK_LUA_OK);
    root = break_lua_table_root(input);
    value = number_value(12.5);
    ASSERT_EQ(break_lua_table_add(input, root, "number", 6u, &value, &node),
              BREAK_LUA_OK);
    value = string_value("hello", 5u);
    ASSERT_EQ(break_lua_table_add(input, root, "text", 4u, &value, &node),
              BREAK_LUA_OK);
    value = bool_value(true);
    ASSERT_EQ(break_lua_table_add(input, root, "flag", 4u, &value, &node),
              BREAK_LUA_OK);
    value = handle_value(handle);
    ASSERT_EQ(break_lua_table_add(input, root, "actor", 5u, &value, &node),
              BREAK_LUA_OK);
    value = table_value();
    ASSERT_EQ(break_lua_table_add(input, root, "nested", 6u, &value, &child),
              BREAK_LUA_OK);
    value = number_value(99.0);
    ASSERT_EQ(break_lua_table_add_index(input, child, -4, &value, &node),
              BREAK_LUA_OK);

    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "echo", input, output),
              BREAK_LUA_OK);
    root = break_lua_table_root(output);
    node = named_child(output, root, "number");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 12.5, 1e-12);
    node = named_child(output, root, "text");
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_STRING);
    ASSERT_EQ(info.value.as.s.len, 5u);
    ASSERT_TRUE(memcmp(info.value.as.s.data, "hello", 5u) == 0);
    node = named_child(output, root, "flag");
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.value.as.b);
    node = named_child(output, root, "actor");
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_HOST_HANDLE);
    ASSERT_EQ(info.value.as.handle.slot, handle.slot);
    ASSERT_EQ(info.value.as.handle.generation, handle.generation);
    child = named_child(output, root, "nested");
    ASSERT_TRUE(child != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, child, &info), BREAK_LUA_OK);
    node = info.first_child;
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, -4);
    ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);

    ASSERT_EQ(break_lua_host_handle_release(rt, handle), BREAK_LUA_OK);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST(table_call_returns_reference_float_numbers)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(4u, 1u, 8u);
    BreakLuaTableNodeInfo info;
    u32 node;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "numbers", kNumbers,
                                            strlen(kNumbers)), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "numbers", "values", input, output),
              BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "large");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_EQ(info.value.as.n, 16777216.0);
    node = named_child(output, break_lua_table_root(output), "fraction");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.as.n, 0.100000001490116119384765625);
    node = named_child(output, break_lua_table_root(output), "negative");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.as.n, -16777220.0);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST(table_call_round_trips_light_userdata) {
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(4u, 1u, 8u);
    BreakLuaTable *output = break_lua_table_create(4u, 1u, 32u);
    int token = 0;
    BreakLuaTableValue value;
    BreakLuaTableNodeInfo info;
    u32 node = 0u;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)),
              BREAK_LUA_OK);
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_LIGHTUSERDATA;
    value.as.light_userdata = &token;
    ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input),
                                  "opaque", 6u, &value, &node), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "echo", input, output),
              BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "opaque");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_LIGHTUSERDATA);
    ASSERT_TRUE(info.value.as.light_userdata == &token);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "inspect", input, output),
              BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "text");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_STRING);
    {
        char host_address[64];
        uintptr_t lua_address = 0u;
        uintptr_t host_address_value = 0u;
        ASSERT_TRUE(info.value.as.s.len >= sizeof("userdata: ") - 1u);
        ASSERT_EQ(info.value.as.s.len, (u32)strlen(info.value.as.s.data));
        ASSERT_TRUE(memcmp(info.value.as.s.data, "userdata: ",
                           sizeof("userdata: ") - 1u) == 0);
        ASSERT_TRUE(parse_pointer_text(info.value.as.s.data + sizeof("userdata: ") - 1u,
                                       &lua_address));
        ASSERT_TRUE(snprintf(host_address, sizeof(host_address), "%p", (void *)&token) > 0);
        ASSERT_TRUE(parse_pointer_text(host_address, &host_address_value));
        ASSERT_EQ(lua_address, host_address_value);
        ASSERT_EQ(lua_address, (uintptr_t)&token);
    }
    node = named_child(output, break_lua_table_root(output), "kind");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_STRING);
    ASSERT_STR_EQ(info.value.as.s.data, "userdata");
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

/* The portable pointer check depends on this parser accepting only an
 * optional 0x/0X prefix and hexadecimal digits: strtoull alone also accepts
 * a sign and leading whitespace. */
TEST(pointer_text_parser_accepts_only_hexadecimal_addresses)
{
    static const struct { const char *text; bool ok; uintptr_t value; } cases[] = {
        { "000000884a1ffcc0", true, (uintptr_t)0x884a1ffcc0ULL },
        { "000000884A1FFCC0", true, (uintptr_t)0x884a1ffcc0ULL },
        { "0x7ffce15f191c", true, (uintptr_t)0x7ffce15f191cULL },
        { "0X7FFCE15F191C", true, (uintptr_t)0x7ffce15f191cULL },
        { "0x0000000000000000", true, (uintptr_t)0 },
        { "00000000ffffffff", true, (uintptr_t)0xffffffffULL },
        { "(nil)", false, 0 },
        { "0x", false, 0 },
        { "", false, 0 },
        { "0x7ffce15f191cZ", false, 0 },
        { "7ffce15f191c ", false, 0 },
        { "-1", false, 0 },
        { "+1", false, 0 },
        { " 1", false, 0 },
        { "0x1p3", false, 0 },
        { "10000000000000000", false, 0 }
    };
    u32 i;
    for (i = 0u; i < (u32)(sizeof(cases) / sizeof(cases[0])); ++i) {
        uintptr_t parsed = (uintptr_t)0x5a5a5a5a5a5a5a5aULL;
        bool ok = parse_pointer_text(cases[i].text, &parsed);
        if (ok != cases[i].ok || (ok && parsed != cases[i].value)) {
            printf("  FAIL: %s:%d: case %u (%s) ok=%d value=%llx\n", __FILE__, __LINE__,
                   (unsigned)i, cases[i].text, (int)ok, (unsigned long long)parsed);
            g_test_fail++;
            return;
        }
    }
    /* On a target whose pointer is narrower than unsigned long long, a value
     * above UINTPTR_MAX must be rejected instead of truncated. This is a
     * preprocessor condition so that no compiler sees a constant `if`
     * condition, which some toolchains reject under warnings-as-errors. */
#if UINTPTR_MAX < UINTMAX_MAX
    {
        uintptr_t parsed = (uintptr_t)1u;
        ASSERT_FALSE(parse_pointer_text("ffffffffffffffff", &parsed));
        ASSERT_EQ(parsed, (uintptr_t)1u);
    }
#endif
}

TEST(table_call_preserves_full_userdata_and_stops_at_threads)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(3u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(8u, 1u, 8u);
    BreakLuaTableValue value;
    BreakLuaTableNodeInfo info;
    u32 full_ref;
    u32 node = 0u;
    u32 child = 0u;
    lua_State *L;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)),
              BREAK_LUA_OK);
    L = (lua_State *)break_lua_test_lua_state(rt);
    lua_rawgeti(L, LUA_REGISTRYINDEX, rt->modules[0].env_ref);
    lua_pushliteral(L, "full_userdata");
    lua_newuserdatauv(L, 0u, 0u);
    lua_settable(L, -3);
    lua_pushliteral(L, "thread_userdata");
    lua_newthread(L);
    lua_settable(L, -3);
    lua_pop(L, 1);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "make_full_userdata",
                                           input, output), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 2u);
    node = named_child(output, break_lua_table_root(output), "v");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_USERDATA);
    full_ref = info.value.as.userdata_ref;
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 1u);

    break_lua_table_clear(input);
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_USERDATA;
    value.as.userdata_ref = full_ref;
    ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input),
                                  "a", 1u, &value, &node), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input),
                                  "b", 1u, &value, &node), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "same", input, output),
              BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "same");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_BOOL);
    ASSERT_TRUE(info.value.as.b);
    ASSERT_EQ(break_lua_runtime_unref_userdata(rt, full_ref), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
    ASSERT_EQ(break_lua_runtime_unref_userdata(rt, full_ref), BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "echo", input, output),
              BREAK_LUA_INVALID);
    node = named_child(output, break_lua_table_root(output), "same");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_BOOL);
    ASSERT_TRUE(info.value.as.b);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_table_clear(input);
    ASSERT_TRUE(module_table_has_post_thread_integer_key(L, rt->modules[0].env_ref));
    ASSERT_EQ(lua_gettop(L), 0);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "thread_prefix",
                                           input, output), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 3u);
    ASSERT_EQ(break_lua_table_node(output, break_lua_table_root(output), &info),
              BREAK_LUA_OK);
    node = info.first_child;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 3);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 3.0, 0.0);
    node = info.next_sibling;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 1);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 1.0, 0.0);
    ASSERT_EQ(info.next_sibling, BREAK_LUA_TABLE_NONE);
    ASSERT_EQ(lua_gettop(L), 0);

    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "thread_nested",
                                           input, output), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 6u);
    node = named_child(output, break_lua_table_root(output), "first");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 7.0, 0.0);
    child = named_child(output, break_lua_table_root(output), "child");
    ASSERT_TRUE(child != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, child, &info), BREAK_LUA_OK);
    node = info.first_child;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 3);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 3.0, 0.0);
    node = info.next_sibling;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 1);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 1.0, 0.0);
    ASSERT_EQ(info.next_sibling, BREAK_LUA_TABLE_NONE);
    node = named_child(output, break_lua_table_root(output), "last");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 8.0, 0.0);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

static void install_full_userdata_fixture(BreakLuaRuntime *rt)
{
    lua_State *L = (lua_State *)break_lua_test_lua_state(rt);
    lua_rawgeti(L, LUA_REGISTRYINDEX, rt->modules[0].env_ref);
    for (u32 i = 0u; i <= BREAK_LUA_MAX_USERDATA_REFS; ++i) {
        char name[4];
        ASSERT_TRUE(snprintf(name, sizeof(name), "u%u", i) > 0);
        lua_pushstring(L, name);
        lua_newuserdatauv(L, 0u, 0u);
        lua_settable(L, -3);
    }
    lua_pop(L, 1);
    ASSERT_EQ(lua_gettop(L), 0);
}

TEST(table_and_scalar_full_userdata_share_capacity_and_rollback)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(8u, 1u, 8u);
    BreakLuaValue scalar_refs[BREAK_LUA_MAX_USERDATA_REFS - 2u];
    BreakLuaValue failed[2];
    BreakLuaTableNodeInfo info;
    lua_State *L;
    u32 table_ref;
    u32 node;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)),
              BREAK_LUA_OK);
    install_full_userdata_fixture(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "make_full_userdata",
                                           input, output), BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "v");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_USERDATA);
    table_ref = info.value.as.userdata_ref;
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 1u);

    for (u32 i = 0u; i < BREAK_LUA_MAX_USERDATA_REFS - 2u; ++i) {
        ASSERT_EQ(break_lua_runtime_call(rt, "tables", "scalar_userdata", NULL,
                                         0u, &scalar_refs[i], 1u), BREAK_LUA_OK);
        ASSERT_EQ(scalar_refs[i].type, BREAK_LUA_VALUE_USERDATA);
        ASSERT_EQ(break_lua_test_userdata_ref_count(rt), i + 2u);
    }
    memset(failed, 0xFF, sizeof(failed));
    ASSERT_EQ(break_lua_runtime_call(rt, "tables", "scalar_pair", NULL, 0u,
                                     failed, 2u), BREAK_LUA_OVERLOAD);
    ASSERT_EQ(failed[0].type, BREAK_LUA_VALUE_NIL);
    ASSERT_EQ(failed[1].type, BREAK_LUA_VALUE_NIL);
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt),
              BREAK_LUA_MAX_USERDATA_REFS - 1u);
    ASSERT_EQ(lua_gettop(L), 0);

    ASSERT_EQ(break_lua_runtime_unref_userdata(rt, table_ref), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt),
              BREAK_LUA_MAX_USERDATA_REFS - 2u);
    for (u32 i = 0u; i < BREAK_LUA_MAX_USERDATA_REFS - 2u; ++i) {
        ASSERT_EQ(break_lua_runtime_unref_userdata(
                      rt, scalar_refs[i].as.userdata_ref), BREAK_LUA_OK);
    }
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST(table_full_userdata_ref_capacity_and_oom_roll_back)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(32u, 1u, 8u);
    BreakLuaTableValue marker = number_value(99.0);
    BreakLuaTableNodeInfo info;
    u32 marker_id = 0u;
    u32 node;
    u32 full_ref;
    lua_State *L;
    u64 budget;
    bool saw_oom = false;
    bool saw_ok = false;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "marker", 6u, &marker, &marker_id), BREAK_LUA_OK);
    L = (lua_State *)break_lua_test_lua_state(rt);
    install_full_userdata_fixture(rt);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "many_userdata",
                                           input, output), BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(output), 2u);
    ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
    ASSERT_EQ(lua_gettop(L), 0);

    for (budget = 0u; budget < 64u && !saw_ok; ++budget) {
        BreakLuaError err;
        break_lua_test_set_alloc_budget(budget);
        err = break_lua_runtime_call_table(rt, "tables", "make_full_userdata",
                                           input, output);
        break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
        if (err == BREAK_LUA_OK) {
            saw_ok = true;
            node = named_child(output, break_lua_table_root(output), "v");
            ASSERT_TRUE(node != UINT32_MAX);
            ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
            ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_USERDATA);
            full_ref = info.value.as.userdata_ref;
            ASSERT_EQ(break_lua_runtime_unref_userdata(rt, full_ref), BREAK_LUA_OK);
            ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
            break;
        }
        ASSERT_EQ(err, BREAK_LUA_OOM);
        saw_oom = true;
        ASSERT_EQ(break_lua_table_count(output), 2u);
        ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
        ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
        ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
        ASSERT_EQ(lua_gettop(L), 0);
    }
    ASSERT_TRUE(saw_oom);
    ASSERT_TRUE(saw_ok);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST(table_output_limits_and_cycles_preserve_previous_output)
{
    static const char *const functions[] = {
        "deep", "wide", "long_string", "cycle"
    };
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(2u, 2u, 3u);
    BreakLuaTable *output = break_lua_table_create(4u, 2u, 3u);
    BreakLuaTableValue marker = number_value(99.0);
    BreakLuaTableNodeInfo info;
    u32 node = 0u;
    u32 marker_id;
    usize i;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "bad", kBadReturns,
                                            strlen(kBadReturns)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "m", 1u, &marker, &node),
              BREAK_LUA_OK);
    marker_id = node;
    for (i = 0u; i < sizeof(functions) / sizeof(functions[0]); i++) {
        ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", functions[i],
                                               input, output),
                  BREAK_LUA_OVERLOAD);
        ASSERT_EQ(break_lua_table_count(output), 2u);
        ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
        ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
        ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    }
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST(table_call_converts_fractional_number_keys)
{
    static const char *const rejected[] = {
        "infinite", "negative_infinite", "too_large", "negative_too_large"
    };
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(8u, 1u, 8u);
    BreakLuaTableValue marker = number_value(99.0);
    BreakLuaTableNodeInfo info;
    u32 marker_id = 0u;
    u32 node;
    usize i;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "bad", kBadReturns,
                                            strlen(kBadReturns)), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "marker", 6u, &marker, &marker_id), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", "fractional", input, output),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 3u);
    node = integer_child(output, break_lua_table_root(output), 1);
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 1.0, 0.0);
    node = integer_child(output, break_lua_table_root(output), -1);
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 2.0, 0.0);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);

    break_lua_table_clear(output);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "marker", 6u, &marker, &marker_id), BREAK_LUA_OK);
    for (i = 0u; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", rejected[i], input, output),
                  BREAK_LUA_FAILED);
        ASSERT_EQ(break_lua_table_count(output), 2u);
        ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
        ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
        ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    }
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST(table_shared_references_expand_independently_and_followup_failure_is_atomic)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(6u, 2u, 8u);
    BreakLuaTableNodeInfo a_info;
    BreakLuaTableNodeInfo b_info;
    BreakLuaTableNodeInfo value_info;
    BreakLuaTableValue extra;
    u32 root;
    u32 a;
    u32 b;
    u32 a_value;
    u32 b_value;
    u32 added = 0u;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "bad", kBadReturns,
                                            strlen(kBadReturns)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", "shared", input, output),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 5u);
    root = break_lua_table_root(output);
    a = named_child(output, root, "a");
    b = named_child(output, root, "b");
    ASSERT_TRUE(a != UINT32_MAX && b != UINT32_MAX);
    ASSERT_TRUE(a != b);
    ASSERT_EQ(break_lua_table_node(output, a, &a_info), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_node(output, b, &b_info), BREAK_LUA_OK);
    a_value = a_info.first_child;
    b_value = b_info.first_child;
    ASSERT_TRUE(a_value != b_value);
    ASSERT_EQ(break_lua_table_node(output, a_value, &value_info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(value_info.value.as.n, 7.0, 1e-12);
    ASSERT_EQ(break_lua_table_node(output, b_value, &value_info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(value_info.value.as.n, 7.0, 1e-12);

    ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", "shared_over_limit",
                                           input, output),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(output), 5u);
    ASSERT_EQ(break_lua_table_node(output, a_value, &value_info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(value_info.value.as.n, 7.0, 1e-12);
    ASSERT_EQ(break_lua_table_node(output, b_value, &value_info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(value_info.value.as.n, 7.0, 1e-12);

    extra = number_value(9.0);
    ASSERT_EQ(break_lua_table_add(output, a, "only_a", 6u, &extra, &added),
              BREAK_LUA_OK);
    ASSERT_TRUE(named_child(output, a, "only_a") != UINT32_MAX);
    ASSERT_EQ(named_child(output, b, "only_a"), UINT32_MAX);
    ASSERT_EQ(break_lua_table_count(output), 6u);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

/* Pins every free function-reference slot, then releases them; returns how
 * many were free. */
static u32 free_fn_slots(BreakLuaRuntime *rt)
{
    u32 refs[BREAK_LUA_MAX_FN_REFS];
    u32 count = 0u;
    u32 i;
    while (count < BREAK_LUA_MAX_FN_REFS &&
           break_lua_runtime_ref_function(rt, "fns", "triple", &refs[count]) ==
               BREAK_LUA_OK) {
        count++;
    }
    for (i = 0u; i < count; i++) {
        (void)break_lua_runtime_unref_function(rt, refs[i]);
    }
    return count;
}

static f64 call_ref_number(BreakLuaRuntime *rt, u32 ref, const f64 *args, usize count)
{
    BreakLuaValue in[2];
    BreakLuaValue out[1];
    usize i;
    memset(in, 0, sizeof(in));
    for (i = 0u; i < count; i++) {
        in[i].type = BREAK_LUA_VALUE_NUMBER;
        in[i].as.n = args[i];
    }
    if (break_lua_runtime_call_ref(rt, ref, in, count, out, 1u) != BREAK_LUA_OK ||
        out[0].type != BREAK_LUA_VALUE_NUMBER) {
        return -1.0;
    }
    return out[0].as.n;
}

/* The reference converts a Lua function value to a callable reference
 * (lua_ref). A function in a returned table becomes a FUNCTION node whose
 * value is a function-reference handle owned by the caller: call it with
 * break_lua_runtime_call_ref and release it with unref_function. A pinned
 * handle placed in an argument table reaches Lua as that function. */
TEST(table_call_pins_function_values_as_callable_refs)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(4u, 2u, 8u);
    BreakLuaTable *output = break_lua_table_create(8u, 2u, 8u);
    BreakLuaTableNodeInfo info;
    BreakLuaTableValue value;
    const f64 twenty_one = 21.0;
    const f64 pair[2] = {2.0, 40.0};
    u32 root;
    u32 node;
    u32 twice;
    u32 add;
    u32 triple = 0u;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "fns", kFunctions, strlen(kFunctions)),
              BREAK_LUA_OK);
    ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "fns", "make", input, output), BREAK_LUA_OK);
    root = break_lua_table_root(output);
    node = named_child(output, root, "twice");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_FUNCTION);
    twice = info.value.as.function_ref;
    node = named_child(output, named_child(output, root, "inner"), "add");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_FUNCTION);
    add = info.value.as.function_ref;
    ASSERT_TRUE(twice != add);
    ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS - 2u);
    ASSERT_FLOAT_EQ(call_ref_number(rt, twice, &twenty_one, 1u), 42.0, 1e-12);
    ASSERT_FLOAT_EQ(call_ref_number(rt, add, pair, 2u), 42.0, 1e-12);
    ASSERT_EQ(break_lua_runtime_unref_function(rt, twice), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_unref_function(rt, add), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_unref_function(rt, add), BREAK_LUA_INVALID);
    ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS);

    ASSERT_EQ(break_lua_runtime_ref_function(rt, "fns", "triple", &triple), BREAK_LUA_OK);
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_FUNCTION;
    value.as.function_ref = triple;
    ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input), "f", 1u, &value, &node),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "fns", "apply", input, output), BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "v");
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(info.value.as.n, 15.0, 1e-12);
    ASSERT_EQ(break_lua_runtime_unref_function(rt, triple), BREAK_LUA_OK);
    /* a released handle in an argument is rejected before Lua runs */
    ASSERT_EQ(break_lua_runtime_call_table(rt, "fns", "apply", input, output),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(info.value.as.n, 15.0, 1e-12);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

/* A failed call keeps the previous output and releases every function it
 * pinned: running out of handle slots, a later over-long string, and every
 * allocation failure point. */
TEST(table_call_function_pins_roll_back_on_failure)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(32u, 2u, 8u);
    BreakLuaTableValue marker = number_value(99.0);
    BreakLuaTableNodeInfo info;
    u32 marker_id = 0u;
    u64 budget;
    bool saw_oom = false;
    bool saw_ok = false;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "fns", kFunctions, strlen(kFunctions)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output), "m", 1u, &marker,
                                  &marker_id),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "fns", "many", input, output),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(output), 2u);
    ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "fns", "then_too_long", input, output),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(output), 2u);
    ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS);
    for (budget = 0u; budget < 64u && !saw_ok; budget++) {
        BreakLuaError err;
        break_lua_test_set_alloc_budget(budget);
        err = break_lua_runtime_call_table(rt, "fns", "three", input, output);
        break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
        if (err == BREAK_LUA_OK) {
            saw_ok = true;
            break;
        }
        ASSERT_EQ(err, BREAK_LUA_OOM);
        saw_oom = true;
        ASSERT_EQ(break_lua_table_count(output), 2u);
        ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
        ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
        ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS);
        ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    }
    ASSERT_TRUE(saw_oom);
    ASSERT_TRUE(saw_ok);
    ASSERT_EQ(break_lua_table_count(output), 4u);
    ASSERT_EQ(free_fn_slots(rt), BREAK_LUA_MAX_FN_REFS - 3u);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}

TEST_MAIN_BEGIN()
    RUN_TEST(table_create_validates_hard_limits);
    RUN_TEST(table_builder_enforces_depth_node_and_string_bounds_atomically);
    RUN_TEST(table_builder_stores_reference_float_numbers);
    RUN_TEST(table_call_round_trips_nested_values_keys_and_host_handle);
    RUN_TEST(table_call_returns_reference_float_numbers);
    RUN_TEST(table_call_round_trips_light_userdata);
    RUN_TEST(pointer_text_parser_accepts_only_hexadecimal_addresses);
    RUN_TEST(table_call_preserves_full_userdata_and_stops_at_threads);
    RUN_TEST(table_and_scalar_full_userdata_share_capacity_and_rollback);
    RUN_TEST(table_full_userdata_ref_capacity_and_oom_roll_back);
    RUN_TEST(table_output_limits_and_cycles_preserve_previous_output);
    RUN_TEST(table_call_converts_fractional_number_keys);
    RUN_TEST(table_shared_references_expand_independently_and_followup_failure_is_atomic);
    RUN_TEST(table_call_pins_function_values_as_callable_refs);
    RUN_TEST(table_call_function_pins_roll_back_on_failure);
TEST_MAIN_END()
