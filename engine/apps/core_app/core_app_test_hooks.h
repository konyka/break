#pragma once

#include <script/break_lua.h>

#include "core_app_gpu.h"

typedef struct CoreAppTestLuaHooks {
    void *user;
    void (*modules_loaded)(void *user, BreakLuaRuntime *runtime);
    void (*shake_rejected)(void *user, BreakLuaRuntime *runtime);
} CoreAppTestLuaHooks;

void core_app_test_lua_hooks_set(const CoreAppTestLuaHooks *hooks);

typedef struct CoreAppTestGpuHooks {
    void *user;
    BreakRuntimeError (*upload_mesh)(void *user, const u8 *vertices, u32 vertex_count,
                                     const u32 *indices, u32 index_count, MeshGpu *out_gpu,
                                     MeshDrawDesc *out_draw);
    void (*destroy_mesh)(void *user, MeshGpu *gpu);
} CoreAppTestGpuHooks;

void core_app_test_gpu_hooks_set(const CoreAppTestGpuHooks *hooks);
