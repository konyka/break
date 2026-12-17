#pragma once

#include <script/break_lua.h>

typedef struct CoreAppTestLuaHooks {
    void *user;
    void (*modules_loaded)(void *user, BreakLuaRuntime *runtime);
    void (*shake_rejected)(void *user, BreakLuaRuntime *runtime);
} CoreAppTestLuaHooks;

void core_app_test_lua_hooks_set(const CoreAppTestLuaHooks *hooks);
