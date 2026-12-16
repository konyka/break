# Core App Formal Shake Entity Design

**Date:** 2026-12-16
**Status:** Phase 1 and formal scene wiring delivered. Focused `test_break_lua_module` 28/28, `test_movie_view` 35/35, and `test_core_app_runtime` 144/144 passed normally and with ASan+UBSan. Full CTest: 679 tests, 0 failures, 4 configuration-dependent skips. Independent review is ready to merge; the reviewer's parameter-position finding was checked against the source and withdrawn.

## References

- `Code/Game/GameDll/Environment/Shake.cpp`: `CShake::Init`, `PostInit`, `FullSerialize`, and `Update`.
- `Scripts/Entities/Environment/Shake.lua` (relative to the reference script root): the `Shake` table and its `Properties.Radius` / `Properties.Shake` values.
- `docs/design/core_style_runtime.md`: components and the class registry replace Cry's object-extension hierarchy.
- `docs/design/movie_sequence.md` section 65: the existing explicit-source checkpoint v6 contract.

## Problem and constraints

The movie-layer distance/update algorithm and the explicit core_app source already exist. A formal level entity still cannot be represented without addressing two concrete gaps:

1. The bundled `shake.lua` uses a custom global `Properties` table and `get_radius` / `get_shake` wrappers. The unmodified reference script instead defines `Shake.Properties`; the Lua facade has no read-only nested-value query for checking that table and reading its numeric fields.
2. The seven-node demo scene and sidecar have no Shake entity. The new entity must not become a visible mesh, a named material target, or a second generic Actor tick running before the User has reached its final position for the frame.

The implementation keeps the existing ECS/class-registry design. It does not add a proxy pointer, extension vtable, or a second entity registry. The current explicit configuration source and its legacy script wrappers remain compatible. Only one active source is supported by core_app in this design; generalized multi-source storage is out of scope.

## Considered approaches

### A. One non-rendered scene entity plus a bounded nested Lua query (recommended)

Add a read-only Lua path API first, then use it for `Shake.Properties` when the formal source is wired. Add one `has_mesh=false` scene entity and register the `Shake` class through the existing sidecar. This loads the reference script shape directly and preserves the established component model.

### B. Script wrappers only

Keep requiring `get_radius` and `get_shake` and add a `Shake` table around them. This is smaller but does not accept the unmodified reference script and retains a second property representation. It is suitable only for the existing explicit-source compatibility path, not the formal entity.

### C. General multi-source extension framework

Store an arbitrary number of sources, introduce a generic extension lifecycle, and revise scene/runtime formats for all of them. This is unnecessary for the current single-source demo and conflicts with the documented decision to use components instead of Cry's extension hierarchy.

## Phase 1: read-only nested Lua value access

Add a small result type and this public facade operation:

```c
typedef enum BreakLuaPathValueType {
    BREAK_LUA_PATH_NIL = 0,
    BREAK_LUA_PATH_NUMBER,
    BREAK_LUA_PATH_TABLE,
    BREAK_LUA_PATH_OTHER
} BreakLuaPathValueType;

typedef struct BreakLuaPathValue {
    BreakLuaPathValueType type;
    double number;
} BreakLuaPathValue;

BreakLuaError break_lua_runtime_get_module_path_value(
    BreakLuaRuntime *runtime, const char *module_name,
    const char *const path[], usize path_count, BreakLuaPathValue *out_value);
```

For the reference property, the path is `{"Shake", "Properties", "Radius"}` or `{"Shake", "Properties", "Shake"}`. The same operation with `{"Shake", "Properties"}` checks that the property table exists.

Contract:

- One through sixteen non-empty path components are accepted. Each component uses the existing bounded module-name length limit.
- Every lookup is a raw field access in the live module environment. Metatable fallback and Lua callbacks are not invoked.
- A missing or nil final field returns `BREAK_LUA_PATH_NIL`, a number returns `BREAK_LUA_PATH_NUMBER` with its exact `double` value, a table returns `BREAK_LUA_PATH_TABLE`, and other Lua types return `BREAK_LUA_PATH_OTHER` without exposing their contents. `number` is zero unless the type is `NUMBER`.
- An intermediate non-table returns `BREAK_LUA_INVALID`; an unknown module returns `BREAK_LUA_STALE`.
- Null pointers, an empty path, more than sixteen components, and malformed component names return `BREAK_LUA_INVALID`. Owner-thread checks follow the existing facade: invalid runtime returns `BREAK_LUA_INVALID`, and a non-owner call returns `BREAK_LUA_REJECTED`.
- The result is reset to `NIL` with a zero number on failure. All Lua access runs through the existing protected operation dispatcher and restores the Lua stack. No new global state or dependency is introduced.

This phase changes no core_app asset, scene, runtime state, or checkpoint behavior. Its evidence is direct facade coverage of nested numbers, table/nil/other types, raw lookup, malformed paths, missing fields, intermediate non-tables, unknown modules, stack balance, and owner-thread enforcement, followed by the normal and sanitizer suites.

## Later phase: one formal scene source

The subsequent scene wiring follows these fixed decisions so it cannot silently expand into a generic framework:

- Entity/node index 7 (entity id 8) is the single Shake source. `actors.sidecar` maps it to the registered `Shake` class. No generic Actor Lua module is bound, so the absence of `on_actor_tick` is not a script failure. core_app performs the already ported update after final User positioning.
- The node has `has_mesh=false`, reuses mesh index 0 and hidden material index 6 only to satisfy the current scene cross-reference model, and is excluded from visible draws. No eighth named material or `Shake` material target is added.
- The bundled source transform is `(0, 1, -32)`. It is outside the reference default Radius 30 at the initial User position, so adding the entity does not introduce a new shake at spawn. The view system may still exist because the source is enabled; this is distinct from producing a shake.
- The bundled script adopts the reference `Shake` table. The existing wrappers remain only for the explicit-configuration compatibility path. The formal source reads `Shake.Properties` through the Phase 1 API.
- An explicit `CoreAppConfig.environment_shake` source takes precedence over the formal scene source for backward compatibility. Without that explicit source, the enabled formal entity supplies the world position and the two Lua properties.
- checkpoint v6 already saves the selected source's position, Radius, Shake, and enabled state. No runtime-format version increase is required. v5 keeps its documented no-saved-source behavior.
- `CShake::Init` semantics are preserved: a missing or non-table `Shake.Properties` rejects initialization. Once that table exists, a missing or non-numeric `Radius` / `Shake` leaves the corresponding default at 30 / 0.05 because the reference ignores each field's `GetValue` return value. Existing explicit-configuration wrappers retain their separate established error behavior. Existing class-registration and sidecar failures remain fatal to staging.

The later scene phase must add real asset and runtime evidence for class adoption, the invisible node, out-of-range default behavior, in-range property-driven shaking, explicit-source precedence, and checkpoint restoration. Any changed BSCN golden bytes or extra view traces must be reviewed as intentional asset/lifecycle changes, not used to weaken unrelated assertions.

## Documentation and verification boundaries

Update `docs/design/movie_sequence.md`, `docs/design/lua_debug_binding.md` when the facade is added, `docs/design/core_app_integration.md` when scene wiring lands, `docs/cross_engine/missing_capabilities.md`, and `docs/Implementation_Status.md` with the actual phase delivered. Do not claim the formal entity is complete after Phase 1. Do not infer GPU, Windows, macOS, full movie continuation, or multi-source acceptance from headless property tests.
