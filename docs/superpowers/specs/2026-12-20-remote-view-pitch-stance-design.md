# Remote view pitch stance limits design

**Date:** 2026-12-20
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

> **Superseded history (2026-12-20).** The gap described in this section was closed by commit `9a785098` (`core_app: clamp remote view pitch by stance`): the client pitch is now clamped by stance (stand/crouch −80°..80°, prone −35°..45°) and the fixed `CORE_APP_REMOTE_VIEW_PITCH_LIMIT` macro no longer exists. This paragraph and the reference-source notes below are kept as the design-time record. The **Contract** section below is current and was corrected on 2026-12-20 after the whole-slice review: the first implementation gave prone precedence when crouch and prone were both held, which the reference does not.

The remote client's local view pitch is integrated from `rotate_pitch` and clamped to a fixed ±80° (`CORE_APP_REMOTE_VIEW_PITCH_LIMIT` in `engine/apps/core_app/core_app_remote_input.c`). The documentation records prone and ladder limits as not done (`docs/design/input_extended.md` 2026-12-14 section, `docs/design/ecs_snapshot_replication_aoi.md:750`).

The CryENGINE source at `~/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742` was checked directly:

- `Game/GameDll/PlayerRotation.cpp:146-173` — `GetStanceAngleLimits`: stand and crouch are −80°..80°; prone is −35°..45°; on a ladder −40°..80°; holding a heavy entity raises the minimum to −35°. The same function later narrows the prone minimum from a physics cylinder test behind `g_proneAimAngleRestrict_Enable`.
- `Game/GameDll/PlayerRotation.cpp:465-480` — `ClampAngles` clamps the pitch delta to `currentViewPitch + m_deltaAngles.x` inside those limits. It runs on the client in the normal ground path (`PlayerRotation.cpp:89`); the freefall, parachute and zero-gravity paths do not call it.
- `Game/GameDll/PlayerInput.cpp:1059-1078` — `OnActionRotatePitch` only accumulates `m_deltaRotation.x -= value` (negated by `cl_invertMouse`); it does not clamp.
- `Game/GameDll/PlayerRotation.h:27-30` — `GetLocalPitch` is the elevation of the view forward axis.
- `Game/GameDll/PlayerInput.cpp:773` — the mouse rotation delta is reset every frame, so a frame without mouse input contributes zero and an in-range pitch is unchanged.
- `Game/GameDll/PlayerInput.cpp:779-792` — `FigureOutStance` tests `ACTION_CROUCH` before `ACTION_PRONE`, and `OnActionProne` (`:1229-1262`) sets `ACTION_PRONE` without clearing `ACTION_CROUCH` (the clearing lines are commented out). With crouch and prone both held the reference stance is therefore crouch, not prone. `CPlayer::Update` later applies validity guards (`Player.cpp:1298-1310`), for example demoting prone to crouch while holding a heavy entity.

The server merge check in `core_app_net_transport.c` stays a fixed ±80° gate on component 20. That is Break's own input-gate hardening and is not changed here.

## Approaches

### A. Clamp the client pitch by the locally evaluated stance (selected)

Evaluate the held `crouch`/`prone` actions with the existing action map at the integration point and clamp the pitch to the reference stand/crouch or prone range. The server, wire format, public input API and pitch encoding are unchanged. This matches where the reference clamps and needs no new authority or protocol.

### B. Send the stance to the server and clamp there

Rejected. The reference clamps on the client, the server has no stance for a remote connection, and adding one would change the wire or the level-user intents for a limit the reference never enforces server-side.

### C. Clamp only when the pitch is sent

Rejected. The local pitch also drives the BRCF fire direction; clamping only on send would leave the local value outside the reference range and make the two disagree.

## Contract

- `remote_input_integrate_yaw` derives the stance from the evaluated action values in the reference order: crouch first, then prone, else stand (`FigureOutStance`). The limits are stand/crouch −80°..80° and prone −35°..45°, converted from degrees to radians. With crouch and prone both held the pitch keeps the crouch range. This differs from `core_app_simulation_intent`, which gives prone precedence; that function feeds weapon spread, is outside this slice, and its divergence from `FigureOutStance` is recorded as an open item.
- The clamp runs after the pitch delta is added and before the value is read by any caller. Positive pitch looks up; the existing sign, `cl_invertMouse` and the 0.00333 × 45 scale are unchanged.
- The clamp applies to the stored pitch plus this tick's delta, as the reference clamps `currentViewPitch + m_deltaAngles.x` every frame. Narrowing the stance therefore pulls the stored pitch to the nearest legal value on the next integration: a pitch that was legal while standing becomes the nearest legal prone value. Widening the stance never moves a pitch that is already inside the wider range; the wider limit only applies to further mouse movement.
- `core_app_remote_input_view_pitch` keeps its signature and units. The server merge limit, component 19/20 encoding, BRCF layout, Snowflake and network code are unchanged.
- The ladder limit, the heavy-entity minimum and the prone cylinder restriction are not implemented: Break has no ladder, held-entity or `raise_distance` state for the remote client. The existing documentation must keep saying so.

## TDD and acceptance criteria

1. Add one real remote-input test with a new scenario: hold crouch, move the view past the standing limit, hold prone as well, release crouch so prone is held alone, move the view past the prone limit, release prone, move further down while standing, hold prone again and release it. Expected: crouch keeps +80°; with crouch and prone both held the pitch stays at +80° (reference crouch-first order); prone alone yields +45° with no mouse input and −35° after further movement; releasing prone leaves −35°; further downward movement while standing reaches −80°; holding prone again pulls it back to −35° without mouse input, and releasing prone leaves it there. Expected values are hand-derived from the reference constants, not from the production clamp.
2. Run the new test before the production change and require exactly the new case to fail while the current 27 `test_core_app_remote_input` cases stay green.
3. Implement only the stance-derived limits. Require `test_core_app_remote_input` **28/28** (verify the actual count), `test_core_app_actions` **4/4**, and no change in CTest registration count.
4. Request independent review of the reference constants, sign convention, stance precedence, re-clamp behavior and unchanged server gate. Resolve Critical/Important findings through RED tests. The first review round exposed a crouch-and-prone-both-held divergence; the correction must be proved by a test that fails while prone has precedence.
5. Run the full ordinary build and unfiltered CTest on the final HEAD, then the three repository contracts, and report actual counts. Push `origin master` only after that gate and remote identity checks pass.

## Documentation and scope limits

Update `docs/design/input_extended.md`, `docs/design/ecs_snapshot_replication_aoi.md`, `docs/design/cryengine_parity.md`, `docs/design/core_app_integration.md` and `docs/Implementation_Status.md` with the current stance limits, the executed evidence and the remaining ladder/heavy-entity/prone-cylinder boundaries.

This closes only the stand/crouch/prone pitch limits for the remote client. It does not deliver a stance state machine, capsules, animation, movement-speed changes, ladder or held-entity state, the reference's stance validity guards, the prone-first order that `core_app_simulation_intent` still uses for weapon spread, server-side stance, rendered camera, dynamic Cry comparison, cross-machine or native Windows/macOS verification. The overall CryENGINE parity goal remains active.
