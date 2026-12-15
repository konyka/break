# Environment Shake Port Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Port CryENGINE `CShake::Update` into the Break movie view layer with reference-identical distance falloff and shake parameters.

**Architecture:** A new `movie_environment_shake` module owns only the source properties and distance calculation; it calls the existing `movie_view_set_view_shake` implementation. core_app entity/script/save integration is deliberately outside this slice.

**Tech Stack:** C99, existing `MovieViewSystem`, `test_movie_view`, CMake/CTest, ASan+UBSan.

## Global Constraints

- Match `Environment/Shake.cpp` and `IViewSystem.h` defaults exactly: radius 30, shake 0.05, strength factor 0.5, duration 0.1, frequency 0.0225, randomness 1.5, shake id 1, flip true.
- Use strict `dist2 < radius * radius`; no active-view requirement.
- No new dependencies and no changes to flow-graph serialization.
- Follow TDD: compile failure first, then behavior RED, minimal GREEN, mutations RED and restored.

---

### Task 1: Movie environment shake module

**Files:**
- Create: `engine/src/movie/movie_environment_shake.h`
- Create: `engine/src/movie/movie_environment_shake.c`
- Modify: `engine/tests/test_movie_view.c`
- Modify: movie test/library source lists in `CMakeLists.txt` or the existing movie cmake fragment discovered by `grep -n "movie_view_shake_node.c" CMakeLists.txt engine/**/CMakeLists.txt`

**Interfaces:**
- Consumes: `movie_view_system_view`, `movie_view_system_create_view`, `movie_view_set_view_shake`, and the view's public `entity_id`/shake inspection already used by `test_movie_view.c`.
- Produces:
  ```c
  typedef struct {
      MovieVec3 position;
      f32 radius;
      f32 shake;
  } MovieEnvironmentShake;

  void movie_environment_shake_init(MovieEnvironmentShake *shake);
  bool movie_environment_shake_update(const MovieEnvironmentShake *shake,
                                      MovieViewSystem *views,
                                      u32 client_entity_id,
                                      MovieVec3 client_position);
  ```
  `update` returns true exactly when it issues `SetViewShake`.

- [ ] **Step 1: Write failing tests**

Add tests to `engine/tests/test_movie_view.c` that include the new header and:

1. Assert init gives radius 30 and shake 0.05.
2. Create a view for entity 7, put client and source at the same position, update, and inspect the view's shake: angle `(0,0,0)`, shift `(0.025,0,0.025)`, fade-out 0.1, frequency 0.0225, randomness 1.5, id 1, flip true, sustain 0.
3. Assert distance exactly equal to radius and distance above radius both return false and leave the view without a shake.
4. Assert no view for the client returns false; a view belonging to a different entity is not used.
5. Assert a nonzero distance uses `(1 - dist2/radius²) * 0.5`, including axis components `(shake*strength, 0, shake*strength)`.
6. Assert custom radius/shake values affect the result and two updates reuse id 1 rather than adding a second shake.

Register the tests with the file's existing `RUN_TEST` macro.

- [ ] **Step 2: Run tests to verify RED**

Run: `cd build-predict && make -j16 test_movie_view`
Expected: compilation fails because `movie_environment_shake.h` and its functions do not exist.

- [ ] **Step 3: Implement the module**

Header includes `movie_view.h`. Implementation:

```c
#include "movie_environment_shake.h"

void movie_environment_shake_init(MovieEnvironmentShake *shake) {
    shake->position = movie_vec3(0.0f, 0.0f, 0.0f);
    shake->radius = 30.0f;
    shake->shake = 0.05f;
}

bool movie_environment_shake_update(const MovieEnvironmentShake *shake,
                                    MovieViewSystem *views,
                                    u32 client_entity_id,
                                    MovieVec3 client_position) {
    MovieVec3 delta = movie_vec3_sub(client_position, shake->position);
    f32 dist2 = movie_vec3_dot(delta, delta);
    f32 max_range = shake->radius * shake->radius;
    if (!(dist2 < max_range)) return false;
    MovieView *view = /* find the view whose entity_id == client_entity_id */;
    if (!view) return false;
    f32 strength = (1.0f - dist2 / max_range) * 0.5f;
    movie_view_set_view_shake(views, view->id,
        movie_vec3(0.0f, 0.0f, 0.0f),
        movie_vec3(shake->shake * strength, 0.0f, shake->shake * strength),
        0.1f, 0.0225f, 1.5f, 1, true, false, false);
    return true;
}
```

Use the actual `MovieVec3` helper names and view-id field from `movie_view.h` (do not invent compatibility wrappers). Iterate the existing fixed view storage to find the linked entity, matching the access pattern already used in `movie_view.c`; if storage is private, add a small `movie_view_system_view_by_entity` accessor in `movie_view.{h,c}` and test it through the same public behavior.

- [ ] **Step 4: Run tests to verify GREEN**

Run: `cd build-predict && make -j16 test_movie_view && ./test_movie_view`
Expected: all previous tests plus the new environment-shake tests pass.

- [ ] **Step 5: Mutation-check the new behavior**

Temporarily change, one at a time: `<` to `<=`, strength 0.5 to 1.0, omit the distance falloff, shift x to 0, duration/frequency/randomness/id, and entity-id comparison. Rebuild and run after each; the suite must fail. Restore the original after each mutation and finish GREEN.

- [ ] **Step 6: Commit**

```bash
git add engine/src/movie/movie_environment_shake.[ch] engine/src/movie/movie_view.[ch] engine/tests/test_movie_view.c CMakeLists.txt
git commit -m "movie: port environment shake update"
```

### Task 2: Documentation, regression, and push

**Files:**
- Modify: `docs/design/movie_sequence.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1's public API and actual test/mutation counts.
- Produces: an explicit record that the update logic is ported while core_app level/script/save integration remains pending.

- [ ] **Step 1: Update documentation**

Replace the statement that `Environment/Shake.cpp` is entirely unported with a reference to the new section. Append the exact defaults, formula, view lookup semantics, constants, test names/counts, and the remaining entity integration scope. Append (never replace an ambiguous repeated tail) to `Implementation_Status.md`.

- [ ] **Step 2: Run ordinary and sanitizer verification**

```bash
cd build-predict && make -j16 && ctest -j8 --output-on-failure
cd ../build-cry-asan && make -j16 test_movie_view test_core_app_movie test_core_app_runtime
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest -R '^(test_movie_view|test_core_app_movie|test_core_app_runtime|test_repo_naming_contract)$' -j2 --output-on-failure
```
Expected: no failures. Record actual totals in the status document.

- [ ] **Step 3: Review, commit, rebase, and push**

Run `git diff --check`, obtain a read-only review, fix findings, then:

```bash
git add docs/design/movie_sequence.md docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs: record environment shake port"
git fetch -q && git rebase -q origin/master && git push -q origin master
```
After a rebase, rebuild and rerun focused tests before pushing if source changes were involved. Do not force-push.
