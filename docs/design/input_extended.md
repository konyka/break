# Extended Input: Touch, Gestures, and Pad Feedback

Date: 2026-11-02

## Scope

This is the P7 implementation contract from `docs/superpowers/specs/2026-11-02-core-capability-completion-design.md`. It adds bounded multi-touch input, common gestures, and pad haptic requests without changing the layout of `InputState`. Wayland and Win32 touch messages feed the same sidecar. Linux evdev and Windows XInput execute haptic commands on the platform polling thread. X11 support and its XInput2 backend were removed in 2.0.0; current behavior and pre-2.0.0 implementation evidence are documented separately below.

Cocoa, mobile, and QNX Screen expose the sidecar so the platform API remains linkable, but this change does not claim new native touch or haptic support on those backends. No physical touchscreen or force-feedback device is available for this implementation; hardware validation remains a separate requirement.

## Alternatives

1. **Versioned per-window sidecar (selected).** `Platform` owns an `InputExtended` next to `InputState`, and `platform_input_extended()` returns it. Existing input ABI and consumers remain unchanged. Fixed arrays provide predictable memory use and deterministic tests.
2. Append touch fields to `InputState`. This is smaller code but changes structure size and initialization/layout expectations, so it does not meet the ABI constraint.
3. A process-global input manager. It would simplify backend access but mix independent windows and make ownership, test isolation, and device-thread rules less clear. Rejected.

## Public model

`engine/src/platform/input_extended.h` defines ABI version 1 and these hard limits:

- 16 simultaneously active touch points;
- 32 touch events and 16 gesture events per frame;
- 32 outstanding haptic commands, with at most 8 executed per platform poll;
- haptic duration 0..5000 ms, where zero stops the current effect;
- motor strengths in [0,1], finite coordinates in [0,1].

`InputExtended` starts with `abi_version` and `struct_size`. It contains active touches, per-frame touch/gesture events, per-pad connection/feedback status, and fixed haptic slots. It is initialized before use and is not copied after initialization because its haptic lock is atomic.

A public `InputTouchId` is a nonzero 64-bit handle composed from a slot and a nonzero generation. The OS id remains available as `source_id` but is not the persistent identity. Reusing an OS id allocates a new generation, including release-and-press within one frame. Terminal events retain the old handle while the active slot can be reused.

Touch functions accept either normalized coordinates or finite pixel coordinates plus nonzero dimensions. Negative, NaN, infinite, and greater-than-window coordinates return `INPUT_EXT_INVALID` without changing state. Move/release for an unknown OS id returns `INPUT_EXT_STALE`. A full active array or event queue returns `INPUT_EXT_OVERLOAD`; cumulative drop counters and `touch_last_error` make backend-visible overflow explicit. Terminal events always deactivate the touch even if their event record cannot be queued, preventing stuck input; the failed event record is counted.

Touch phases are press, move, release, and cancel. Active snapshots also use held. `input_extended_new_frame()` clears per-frame events and turns press/move into held. `input_extended_cancel_all()` is used on focus/seat loss and never synthesizes a tap or swipe.

## Gestures

All thresholds use normalized window coordinates and caller-supplied monotonic milliseconds:

- tap: one touch, at most 300 ms, travel at most 0.04;
- long press: one unblocked touch held for at least 500 ms, travel at most 0.04, emitted once;
- swipe: one unblocked touch released within 700 ms with travel at least 0.08; displacement is final minus initial position;
- pinch/rotate: exactly two active touches, reported on motion with centroid, distance ratio, and cumulative angle in radians in [-pi, pi]. A zero initial distance establishes the baseline on the first later nonzero-distance motion.

Starting a second touch blocks tap/long-press/swipe for the whole contact sequence until all touches end. Cancel never produces a completion gesture. Gesture queue overflow is reported and counted; it does not allocate memory.

## Haptic command and completion protocol

`input_extended_request_haptic()` may be called from any thread. It validates range and current pad status, then claims a free slot under a short C11 atomic-flag lock. A nonnull output pointer is required because every accepted command must be retrievable and its result slot must eventually be released. A command contains a nonzero request id, pad index, pad generation, motor strengths, and duration. A full outstanding set returns `INPUT_EXT_OVERLOAD`; disconnected and no-feedback devices return `INPUT_EXT_DISCONNECTED` and `INPUT_EXT_UNSUPPORTED` respectively. No device call occurs in this function.

Only the platform polling thread calls `input_extended_haptic_pump()` and the backend executor. The pump validates the captured generation immediately before execution, marks a slot running, releases the lock, and invokes the executor. Disconnect completes a pending request as disconnected; reconnect with a new connection serial completes an old request as stale. Backend errors become disconnected, unsupported, or failed as appropriate.

A result remains in its slot until `input_extended_haptic_result()` retrieves it. Retrieval returns the final status and frees the slot; an unfinished request returns pending and an unknown/already-retrieved id returns stale. Thus result delivery cannot silently overwrite a newer request. Backend connection serials distinguish two devices that reuse the same numeric pad slot without an intervening public snapshot.

## Real backends

### Wayland

Create/destroy `wl_touch` with seat touch capability. Down/motion normalize surface-local fixed-point coordinates; up uses the last known coordinates. Native `time` is not compared with the local clock: down/motion/up all use dispatch-time `time_microseconds()/1000`, so the wrapping u32 Wayland timestamp cannot distort tap, long-press, or swipe durations. `wl_touch.cancel`, capability removal, and seat removal cancel every active touch through one shared handler. Ignore downs for another surface and release the object during every teardown path.

### Win32

Register the HWND for `WM_TOUCH`. Convert each `TOUCHINPUT` screen position in hundredths of a pixel to client coordinates and normalize with the current client size. Down/move validate their coordinates; up always uses the last valid coordinates so an out-of-window or negative final position cannot leave a stuck touch. Oversize batches, `GetTouchInputInfo` failure, and client-origin conversion failure cancel every active touch before the handle is closed; oversize also retains its overload count. Focus or capture loss cancels all touches without releasing unrelated held keys.

### Linux evdev haptics

Try `O_RDWR|O_NONBLOCK`, then fall back to the existing read-only path. Feedback is available only on a writable device advertising `EV_FF` and `FF_RUMBLE`. The polling thread uploads/reuses one bounded rumble effect per device and writes `EV_FF`; zero duration stops it. Remove the effect when closing the device. Read-only or non-FF devices degrade to unsupported without affecting ordinary pad input.

### Windows XInput haptics

Dynamically load `XInputSetState` and optionally `XInputGetCapabilities` beside `XInputGetState`. If capabilities are queryable, honor `XINPUT_CAPS_FFB_SUPPORTED`; otherwise a successful `XInputSetState` remains the capability test. Because XInput has no native duration parameter, the polling thread records a monotonic deadline and sends zero motors on expiry; shutdown also stops any active effect. `ERROR_DEVICE_NOT_CONNECTED` maps to disconnected and other failures to failed. Missing DLL/functions or devices without feedback degrade to unsupported/disconnected while input polling continues.

## Historical X11/XI2 backend (pre-2.0.0)

When XInput2 2.2 or newer is available, select `XI_TouchBegin`, `XI_TouchUpdate`, and `XI_TouchEnd` on the window. Combine `sourceid` and `detail` into the source identity so two devices can reuse a detail value safely. Begin/update normalize `event_x/event_y`; end always uses the last valid coordinates through `input_extended_touch_end`, even when the final native position is outside the window. All events use dispatch-time `time_microseconds()/1000`, the same monotonic epoch as gesture updates, rather than the wrapping XI2 `time`. XI2 has no portable `XI_TouchCancel` event, so focus loss and `XI_HierarchyChanged` cancel all touches. Servers without XI2 touch retain existing keyboard/mouse behavior and report no touches.

## Error handling and ownership

The sidecar uses `INPUT_EXT_OK`, `INVALID`, `OVERLOAD`, `STALE`, `DISCONNECTED`, `UNSUPPORTED`, `FAILED`, `PENDING`, and `REJECTED`. Touch state and platform-private device fields are platform-thread confined. The haptic lock protects only POD queue/status fields and is never held across an OS call. No callback writes another thread's device state. Platform destruction requires the owner to have stopped external producers before freeing the sidecar.

## Scenario replay input (2026-12-12)

`core-app-scenario 1` adds two input event forms:

```text
<tick> key mouse-left <0|1>
<tick> pad-button <pad> <button> <0|1>
```

`mouse-left` is exact and maps to `INPUT_MOUSE_LEFT` (300); other mouse names remain invalid. Existing single-letter/digit keys and `space` keep their original codes and use `CORE_APP_SCENARIO_KEYBOARD`. A mouse-left event instead has `key_source = CORE_APP_SCENARIO_MOUSE_BUTTON`. Pad and button are unsigned decimals below `INPUT_MAX_PADS` and `INPUT_MAX_PAD_BUTTONS` respectively (currently 0..3 and 0..15), and down is 0 or 1. Missing or extra fields, negative values, overflow, and out-of-range values invalidate the whole scenario with no partial output, just like the existing tick, NUL, line-length, and post-quit checks.

A pad-button event has kind `CORE_APP_SCENARIO_PAD_BUTTON`; its pad is in `pad`, its button is in `key_code` (not `axis`), and its down state is in `key_down`. `core_app_input_apply()` passes mouse and pad-button events to the existing `input_set_key()` and `input_set_pad_button()` state machines after range checks. A `pad` axis event still establishes the pad connection; `pad-button` does not set `connected`, including when the button state changes on a disconnected pad.

No pressed edge is synthesized. A down/up pair in one input tick ends in the released state, while snapshots taken before and after each apply retain the real intermediate press for an edge consumer. That slice added local scenario parsing and `InputState` application only; remote scheduling and network sending were added later (see below).

### Remote fire edges (2026-12-12)

`core_app --connect` now accepts `--scenario` and `--input-bindings`. A remote scenario may contain only `key` (keyboard or `mouse-left`), `touch`, `pad` axis, `pad-button`, and `quit`; any other command (for example `level`, `save`, `load`, `screenshot`, flow, or device switching) makes client creation fail before connecting. The scenario's `fixed-dt-ns` must equal `CORE_APP_FIXED_DT_NS` (16666667), as offline. Bindings files are validated the same way, and an unknown action is rejected. Each of these failures prints `core_app: --scenario PATH: reason` or `core_app: --input-bindings PATH: reason` to stderr and returns `BREAK_RUNTIME_INVALID`; only allocation failure returns OOM.

The first accepted CSNP sets the replay start point. Unapplied events with `tick < frame_id` are skipped, so input from before the connection is never replayed; a skipped `quit` is still honoured. Events at exactly that `frame_id` are applied. Each later accepted CSNP applies, in file order, every unapplied event with `tick <= frame_id`. The server may skip frames, so this can cover several input ticks: `core_app_input_begin_tick()` runs once per distinct tick, with `time_ms` taken from the event's own tick, and events in one tick keep their file order. An input tick that never gets its own CSNP is therefore applied with the next accepted CSNP rather than dropped. An earlier version applied only `tick == frame_id` on every snapshot; that was fixed by `fix(core_app): replay remote input across skipped frames`. The regression tests are `later_snapshots_replay_input_ticks_skipped_by_server_frames` and `one_snapshot_replays_each_skipped_tick_in_order_with_own_edges` in `test_core_app_remote_input`. After each `key` or `pad-button` event the client asks the shared `BreakKernelActionMap` whether that exact source/code/pad produced a `fire` press: it must be up before the event and just-pressed after it. Release, held, repeated down, axis bindings, and touch never fire. A pad-button on a pad that no `pad` axis event has connected also never fires. A same-tick press/release still yields one fire request; two different bound sources pressed in the same tick yield two.

Each fire edge becomes one bounded, ordered request; the client sends it as BRCF only when the presented World view matches the latest snapshot. Receiving stays read-only, and the client never evaluates weapons or damage locally. Network semantics, acknowledgement, and exit rules are in `online_session_network.md` (2026-12-12); evidence is `CRY-NETWORK-REMOTE-INPUT-FIRE-001`.

### Remote movement input (2026-12-13)

`core_app_remote_input_move()` turns the scenario state the snapshots have applied so far into one level-user movement input in the prediction wire layout: little-endian `i32 ax, ay, az`. The server's level users move with `strafe = ax / 8` and `forward = ay / 8`. The client computes forward and strafe exactly like `core_app_simulation_intent()`: forward minus back, right minus left, plus the first active touch stick. Each value is clamped to [-1, 1] and rounded to the nearest eighth, and `az` is 0. Before the first snapshot every axis is 0. Jump and interact are not sent, because the level-user input has no field for them.

Tests `move_input_quantises_the_held_movement_intent` (W forward, A+D cancelling, S+D back-right, release to 0) and `move_input_rounds_a_pad_axis_to_eighths` (-0.35 → 3 on forward through the inverted stick binding, -0.5 → -4) were written first and failed to link. They pass now (`test_core_app_remote_input` 19/19). Three mutations were caught and reverted: truncating instead of rounding, swapping the axes, and dropping the back action. With `--level-users` the client now sends these inputs as BRPI; see `client_prediction.md` section 13. Predicting the local character was still to do at this 2026-12-13 stage; the current behavior follows below.

### Remote movement prediction coordinates and completion (2026-12-17)

Producing a movement input still uses the quantised scenario state above and still allocates the next real BRPI input tick `T`. Prediction does **not** apply that input at predictor tick `T`: predictor ticks are server simulation steps, so the input is applied at `predicted_tick + 1`. Its collision-context tick remains `T+1`. The client separately tracks `(P,Q)`, the last confirmed input tick and server simulation step. A server-idle step repeats the last consumed input `P` and therefore uses context `P+1`; it is inserted only when reported by BRPS, never inferred from a client-local frame count.

For an accepted snapshot `(T,S,state)`, the same-input branch `T==P` inserts `S-Q` repeated steps. The one-new-input branch `T==P+1` inserts `S-Q-1` repeated steps before real input `T` only after proving that predictor entry zero is at `Q+1`, its absolute metadata/context is `T+1`, and its bytes equal pre-ack `move_inputs[0]`. A missing/mismatched entry resets to `(T,S)` and replays only inputs `>T`, without exact-reconcile or convergence credit. Both valid branches reconcile at `S`. The insertion includes the repeated input bytes and shifted pending history atomically, including physical ring wrap; after validation it preserves the source in bounded `BREAK_PREDICTION_MAX_INPUT_BYTES` storage so a borrowed `pending_input` alias cannot be overwritten before callbacks and repeated-byte commits finish. `S<Q` preserves the newer prediction history. Other unprovable mappings rebuild from the authoritative state and replay only wire inputs whose original input ticks are strictly greater than `T`. These rules keep real input tick, simulation step, and context tick distinct even when the eight-entry BRPI window is full.

Once scenario input is complete, the client stops producing new movement inputs and continues resending only the existing window. Successful completion requires `move_last_tick == move_acked_tick`, no pending wire inputs, and no pending predictor entries, bounded by the existing quit `io_timeout_ms`. This drain lets an ordinary exact reconciliation increment `predict_converged` without changing its zero-pending/byte-identical meaning. `predict_idle_steps` counts successful inserted repetitions, `predict_timing_resyncs` counts authoritative timing fallbacks, and the former same-input defer counter is no longer incremented by this path.

The full algorithm and evidence are in `client_prediction.md` §14. Task 1/2 were accepted by agent-896/897 and agent-899/900; the controller independently obtained prediction **19/19** and focused **6/6 PASS in 8.18 seconds**. The real production-server/production-client Linux loopback requires final `last==acked`, nonzero idle/convergence, and zero corrections/failures/deferred/timing resyncs. BRPI/BRPS bytes, Snowflake, and the active eight-input window are unchanged. This slice does not add target-step input scheduling, predicted rendering, arbitrary-latency zero-correction guarantees, or general multiplayer.

### Final prediction review and code-HEAD evidence (2026-12-17)

Whole-slice reviewer agent-903 found two Important production defects, fixed together in `e593bee5fccd251645bfe4e0d7481a82bae91c72`; agent-905 confirmed both ADDRESSED with no new breakage. The wrong-pending regression first observed false exact/correction/convergence credit, while the alias regression first stored 4 instead of the borrowed 8 at tick 9 (**18/19 RED**). Both now have deterministic GREEN coverage within the existing 19-case prediction executable and remote self-test.

Final ordinary focused selection passed **6/6 in 8.13 seconds** with loopback `last=acked=33 reconciles=586 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 idle=553 timing_resyncs=0`. Snowflake ASan+UBSan passed **6/6 in 11.18 seconds**, including real loopback/self-tests and no sanitizer/leak diagnostics, with `reconciles=780 idle=747` and the same zero/one invariants. A separate concurrent-lane sanitizer run once failed the pre-existing `client_x>5` check with 25 inputs and `client_x=1.58000028`; isolated and sequential runs passed, so timing sensitivity is still documented rather than declared gone.

The first `e593bee5` full gate was **684 registered = 679 PASS + 4 configuration SKIP + 1 FAIL in 226.60 seconds**, failing turn-move's `moved_z<3` measurement despite an approximately 8:1 x/z path. A controlled drain bypass failed too, establishing that drain was not the sole cause and that the final-sample measurement depended on connection duration. At that bounded-window stage, test-only `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` required at least 255 rotated samples and measured indices 0/254, preserving all original wire and displacement assertions; this is history, with the current ratio contract recorded below. agent-906 confirmed ADDRESSED. Ordinary turn/level passed **2/2 in 1.61 seconds**, turn repetition **20/20 in 15.62 seconds**, and sanitizer turn/level **2/2 in 2.02 seconds**. The bounded endpoint is `x=0.984343588 -> 22.4075928`, `z=0.0105429534 -> 2.6884501`.

Controller's clean code-HEAD `6ea4ebe` full gate passed **684 = 680 PASS + 4 configuration SKIP + 0 FAIL in 235.65 seconds**, and final contracts passed **3/3 in 48.41 seconds**. This completes review and code-HEAD verification only. The final documentation-HEAD gate and push/remote identity remain pending; no full CryENGINE parity, dynamic Cry, native-platform, cross-machine, or CI claim is added.

## Verification

Tests use `test_framework.h` and deterministic timestamps. They cover press/move/release/cancel, same-frame id reuse and generations, normalized/pixel range rejection, active/event/gesture capacities, tap/long-press/swipe/pinch/rotation, stale ids, no-feedback and disconnect degradation, stale commands after reconnect, result-slot reuse, and multithreaded producers with a deterministic fake executor. Producer waits yield only while a result is pending or the queue is full; the consumer waits yield only when a pump executes no new commands. The existing bounded guard and all 256 command/result assertions remain mandatory. A Linux `test_input_extended_single_cpu` target pins the process to its first available CPU (and fails affinity setup explicitly), reproducing Release scheduling starvation deterministically instead of relying on multi-core timing.

Each feature group is compiled and run before implementation to capture RED, then run after the minimal implementation for GREEN. Focused suites run in normal, ASan+UBSan, and TSan builds with `-j3`. Current native `wl_fixed_t`/`wl_surface` and `TOUCHINPUT` fixtures inject down/move/up/cancel, out-of-window positions, id reuse, rejected batches, and wrapping OS timestamps into the same production handlers called by each event loop. A portable direct-source build also executes the real XInput backend against a deterministic fake on non-Windows hosts, while the native Windows targets remain registered. A real `zig cc -target x86_64-windows-gnu` cross build compiles the Windows engine, XInput fake tests, WM_TOUCH tests, and Win32 runtime tests; the resulting executables still require a Windows runtime and are not claimed as executed when that lane is unavailable.

Mutation checks deliberately break cancel, id generation, coordinate range checks, disconnect handling, haptic capacity, terminal UP cleanup, rejected-batch cleanup, and dispatch-time selection in separate build-tree copies. Each focused suite must fail for the intended reason. These mutations never enter the committed source.

## Historical verification evidence (pre-2.0.0)

Native `XIDeviceEvent` fixtures injected down/move/up/cancel, out-of-window positions, id reuse, rejected batches, two XI2 devices, and wrapping OS timestamps into the same production XI2 handlers then called by the X11 event loop. XI2 source-identity mutations were also made to fail the focused suite for the intended reason. These tests and mutations are historical evidence only; the X11/XI2 production handlers and their dedicated tests were removed in 2.0.0 and are not claimed to execute now.

Completion evidence distinguishes real implementation and fake/device tests from physical touchscreen, vibration feel, and Windows runtime validation, none of which is implied by unit-test success.

## 补充（2026-12-13）：平台后端与参考的对照

参考 `CryInput.cpp:36-56` 只有两条 PC 后端：`USE_DXINPUT` 时创建 `CDXInput`（Windows，DirectInput 键鼠加 `XInputDevice.cpp` 的 XInput 手柄与 `PS3PadWin.cpp`），`USE_LINUXINPUT` 时创建 `CLinuxInput`（`LinuxInput.cpp`，基于 SDL 1.x，只注册 `CLinuxKeyboardMouse`，没有手柄）；专用服务器用不处理输入的 `CBaseInput`。其余是 PS3 与 Xenon 主机后端。参考没有 macOS 或移动端输入后端，也没有触摸。

因此“只实现 Linux 和 Windows 后端能支持的部分”与参考 PC 版的平台范围相同，不是 parity 缺口；Break 在 Linux 上另有 evdev 手柄与振动、Wayland/Win32 触摸，超出参考。主机后端（PS3/Xenon）不在 Break 目标平台内。

## 补充（2026-12-14）：视角偏航动作 `rotate_yaw`

参考的鼠标视角动作 `rotateyaw`（`Game/GameDll` 的动作声明表第 14 行）由 `CPlayerInput::OnActionRotateYaw`（`PlayerInput.cpp:1040`）处理：`m_deltaRotation.z -= value`，鼠标向右偏航减小；之后每帧乘以 `0.00333 * cl_sensitivity`（默认 45）加到视角（第 581、612 行），数值不被夹到 ±1。

- core_app 动作表新增 `rotate_yaw`（`CORE_APP_ACTION_ROTATE_YAW`），默认绑定 `mouse_axis 0`、scale -1，与参考方向一致；`input_bindings_default_text()` 同步新增 `rotate_yaw mouse_axis 0 0 -1`。
- `BreakKernelActionValue` 新增 `delta`：所有绑定之和、不夹取。`axis` 仍夹到 [-1, 1]，已有调用不变。鼠标视角读 `delta`。
- 测试：`test_input_bindings` 的默认表两项用例与新用例 `rotate_yaw_reads_the_mouse_x_delta`（`mouse_dx = 12` 时 `delta = -12`、`axis = -1`）先 RED 后 GREEN；input/action/kernel/core_app runtime/lifecycle/remote/合同相关 77/77。变异：`delta` 置零、scale 改为 +1，均 RED。

`core_app_remote_input_view_yaw(input, &yaw)` 给出生产客户端的本地视角偏航：每个被接受的快照帧处理完该 tick 的 scenario 事件后，把 `rotate_yaw` 的 `delta` 乘以 `0.00333 × 45` 弧度累加，换算为 1/65536 圈并按 2^32 回绕（组件 19 的格式）。测试 `view_yaw_accumulates_the_rotate_yaw_delta`（帧 2、帧 4 各 `mouse-move 10 0`，帧 3 不动）先编译失败为 RED；三项变异（系数 45 改 40、累加改赋值、最后一个 tick 不积分）均 RED。remote/runtime/input/命名相关 40/40。

客户端已把它写入自己槽的组件 19 并发送（`ecs_snapshot_replication_aoi.md` 2026-12-14 生产客户端第 2–4 步）。

**视角驱动移动方向**：参考客户端在输入 `GetState`（`PlayerInput.cpp:834-836`）把本地移动乘以自身基准旋转、保持长度，得到世界坐标的 `deltaMovement` 再发送；服务端 `CNetPlayerInput::PreUpdate`（`NetPlayerInput.cpp:49-53`）再转回本地。`core_app_remote_input_move` 现在用本地视角偏航把 `(strafe, forward)` 旋转到世界坐标（与 `break_kernel_move_wish` 的偏航变换相同：`strafe' = forward·sin y + strafe·cos y`、`forward' = forward·cos y − strafe·sin y`）后再量化发送，服务端与客户端预测保持 `camera_yaw = 0`。偏航为 0 时输出不变，已有回路不受影响。测试 `move_input_turns_with_the_view_yaw`（`mouse-move -10` 后按 W，偏航约 1.4985 rad，得 `ax = 8, ay = 1`）先 RED 后 GREEN；remote/runtime/input/命名相关 40/40；把 `sin` 项取反的变异 RED。

两进程回路 `test_core_app_network_remote_turn_move`：生产服务端 `--prediction --level-users`，生产客户端 `--connect --level-users`，scenario 第 100 帧 `mouse-move -10 0`、第 150–400 帧按住 W。服务端收到的前进输入全是旋转后的 `ax=8 ay=1`（255 帧），没有未旋转的 `ax=0 ay=8`；角色 x 从 0.98 增到 22.41，z 只从 0.01 到 2.69。连续 3 次通过；去掉旋转的变异 RED（旋转后的帧数为 0）。

## 补充（2026-12-14）：视角俯仰动作 `rotate_pitch`

参考 `CPlayerInput::OnActionRotatePitch`（`PlayerInput.cpp:1059` 起）：`m_deltaRotation.x -= value`，`cl_invertMouse` 为真时取反。core_app 动作表新增 `rotate_pitch`（`CORE_APP_ACTION_ROTATE_PITCH`），默认绑定 `mouse_axis 1`、scale -1，`input_bindings_default_text()` 同步新增 `rotate_pitch mouse_axis 1 0 -1`。读不夹取的 `delta`，与 `rotate_yaw` 相同。

测试：默认表两项用例与 `rotate_yaw_reads_the_mouse_x_delta` 中新增的俯仰断言（`mouse_dy = 5` 得 `delta = -5`，偏航为 0）先 RED 后 GREEN；input/action/kernel/runtime/remote/合同/命名相关 71/71。把绑定轴改成 0 的变异 RED。

**俯仰积分**：客户端每个快照帧把 `rotate_pitch` 的 `delta` 乘以与偏航相同的 `0.00333 × 45` 弧度加到本地俯仰。2026-12-14 当时记录为“然后夹到 ±80°……趴下（−35°..45°）、梯子、抓重物的限制依赖 Break 尚未有的姿态，未做”，这是该日的历史；2026-12-20 起改为按姿态夹取（站立/蹲伏 −80°..80°、趴下 −35°..45°）；此处当时写的“趴下优先”已被 2026-12-20 的 crouch-first 更正取代：蹲伏与趴下同时按住保持蹲伏范围（±80°），单独趴下才收窄到 −35°..45°。当前合同见文末“补充（2026-12-20）：远端视角俯仰的姿态限制”。参考 `CPlayerRotation::ClampAngles`（`PlayerRotation.cpp:465`）按 `GetStanceAngleLimits`（第 146 行）夹取，站立与蹲伏都是 −80°..80°，趴下是 −35°..45°；仍未做的是梯子、抓重物下限和趴下圆柱限制，它们依赖 Break 尚未有的姿态。接口 `core_app_remote_input_view_pitch`（弧度，正值向上看）。测试 `view_pitch_integrates_and_clamps_to_the_standing_limits`（`core_app_remote_view_pitch.scenario`：`mouse-move 0 -2` 得 `2 × 0.14985`，再 `-100` 夹到 +80°，`+300` 夹到 −80°）先 RED 后 GREEN；`ctest -L core_app` 全绿。

**反转鼠标**：参考 `cl_invertMouse`（CVar 表第 101 行，默认 0）在 `OnActionRotatePitch` 里把俯仰增量取反，偏航不受影响。Break 在网络构建中注册布尔 CVar `cl.invert_mouse`（默认假），启动锁定后读入 `CoreAppRemoteConfig.invert_mouse`，远端客户端创建输入时调用 `core_app_remote_input_set_invert_mouse`。测试 `invert_mouse_negates_the_pitch_only`（同一 scenario 下 `mouse-move 0 -2` 得 `-2 × 0.14985`）先编译失败 RED 后 GREEN；去掉取反的变异 RED；`test_core_app_target_contract` 的网络构建 CVar 数从 5 改为 6，并新增 `+cl.invert_mouse=1` 的运行用例。载具里的同一 CVar（参考 `VehicleClient.cpp:234`）跟随 Break 载具输入另行处理，未做。

俯仰已由客户端写入自己槽的组件 20 并发送（`ecs_snapshot_replication_aoi.md` 同日“客户端视角俯仰”）。



## 补充（2026-12-16）：crouch/prone 动作绑定

`CORE_APP_ACTION_CROUCH` 和 `CORE_APP_ACTION_PRONE` 追加在既有 action 枚举之后，旧枚举值不变。默认文本增加 `crouch key c 0 1` 与 `prone key z 0 1`，因此动作总数为 13；平台常量测试同步覆盖这两个键。部分 override 文件不替换这两个动作时保留默认绑定，按名字替换时遵循既有合并规则。

`core_app_simulation_intent` 读取 held actions，prone 优先于 crouch，二者都未按下为站立。2026-12-16 当时该 stance 只用于武器散布，不改变移动、触摸、视角、跳跃、载具或角色姿态；2026-12-20 起远端客户端视角俯仰的夹取范围也由 held `crouch`/`prone` 动作决定，但按参考 crouch-first 顺序求值，不取本段的 prone 优先 stance——把本段的 prone 优先套到视角俯仰上的理解已被 2026-12-20 的 crouch-first 更正取代（见文末“补充（2026-12-20）：远端视角俯仰的姿态限制”），`core_app_simulation_intent` 自身的 prone 优先仍只用于武器散布、未改。移动、触摸、跳跃、载具和角色姿态仍不受影响。`test_core_app_actions` 为 4/4，`test_input_bindings` 为 13/13，普通和 ASan+UBSan 均通过。


## 补充（2026-12-17）：视角驱动远端开火方向

远端输入已有 yaw/pitch 积分，但此前 BRCF 总是自动瞄准快照 Chaser。现在 `build_request` 按本地视角构造方向：Y-up、yaw 0 朝 +Z、正 yaw 朝 +X、正 pitch 向上，三个分量为 `sin(yaw)*cos(pitch)`、`sin(pitch)`、`cos(yaw)*cos(pitch)`；射程使用参考 `WEAPON_HIT_RANGE=2000`。`rotate_yaw = -mouse_dx`、`rotate_pitch = -mouse_dy`，`cl.invert_mouse` 仍只额外反转 pitch。初始 snapshot 之前的事件仍按既有游标规则跳过，因此生产视角输入放在基线后的 tick 55、开火前的 tick 60。

新增 `view_rotation_drives_fire_direction`：初始空 snapshot 后，`mouse-move 1 1` 产生 yaw/pitch=-0.14985，BRCF 方向逐分量符合公式，范围 2000；直接测试总数为 **26/26**。身份/呈现门控不变，位置重合不再因目标差为零而拒绝独立视角，相关等待计数由 10 降为 9。真实生产场景用 72° yaw，jump 为 -19° pitch，载具为 -7° pitch。普通与 Snowflake+ASan+UBSan 的 remote-input/peer 均为 **13/13**，恢复自动瞄准的变异在组件和真实回路中均 RED。

这改变了客户端声称的命中点，不是客户端伤害授权；服务端仍以自己的眼位、BRCF 声称方向和真实几何结算。无通用 aim assist、角色物理角速度、动态 Cry 或原生 Windows/macOS 验证。


### 时序复审补充（2026-12-17）

首快照前跳过输入的规则没有改变。测试服务端采用 2 ms 网络轮询，避免高负载下认证晚于 tick 55 而丢失视角输入；曾实测认证在 tick 56、随后以默认方向开火且未命中，因此该场景时序问题不能通过自动瞄准掩盖。修正后普通和 Snowflake+ASan+UBSan 的 remote-input/peer 各 **13/13**，方向仍来自实际 yaw/pitch。

`(1,1)` 经默认绑定产生 yaw=`-0.14985`、pitch=`-0.14985`；设计和计划中一处 pitch 正号示例已更正。载具座位检查跟随服务端权威发射 tick，而不是客户端输入 tick。


### Remote fire 的 SHOT ACK 背压（2026-12-17）

高负载下，REVIVE 场景在 tick 60 产生 8 个开火边沿、tick 80 再产生 7 个，并不天然保证服务端 8 项 FIFO 已有足够空间。原始失败中第二批到达时首批只 pump 了 2 个，队列仍有 6 个，只有 2 个空位；因此第二批只接受 2 个、拒绝 5 个，合计 `accepted=10 rejected=5`，客户端 15 个请求只有 10 个 SHOT ACK 并遗留 5 个 pending。这解释了目标停在 health 30 且没有死亡/复活的完整计数。

实现提交 `58b01ad2462d02f5222e3d3c256bc7ccaef3c770` 让客户端与服务端共用 `BREAK_COMBAT_FIRE_QUEUE_CAPACITY=8`。`core_app_remote_input_prepare` 每次从现有槽数组计算 `sent && !acknowledged`；达到 8 时，在选择下一 unsent 槽之前返回 `BREAK_RUNTIME_OK`，保留入口已清零的 request 和 `ready=false`，`remote_pump_input` 因而暂停新发送。只有匹配既有精确 SHOT ACK 规则的确认才释放这一发送预算，随后继续下一 unsent sequence；unsent 输入不丢弃，也不伪造拒绝或通用 rejected-shot retry。

不变量是“最多 8 个已发送且尚未收到精确 SHOT ACK 的请求”。服务端 `break_combat_session_pump_at` 先推进 queue head 并减少 count，之后才 emit SHOT，所以客户端收到 SHOT ACK 时对应服务端队列槽已经释放，再发一个请求不会突破该容量。`fire_pending` 的含义保持为所有本地尚未 ACK 的开火边沿（包括 unsent），不能用作发送门控；回归中 15 个边沿在发送 1..8 后暂停，ACK sequence 1 再发送 sequence 9，最终 `edges=15 sent=9 acks=1 pending=14`。BRCF/BRCE 字段、长度、版本、消息 id 和 Snowflake 格式均未改变。

直接 RED 为 **26 passed / 1 failed**，失败于新用例的 `ASSERT_FALSE(ready)`；GREEN 为 remote-input **27/27**、Session **57/57**、生产 revive **1/1**。本步相关 CTest 为 **16/16**，生产 revive 连续 **20/20**；Snowflake+ASan+UBSan/LSan 下 remote-input **27/27**、Session **57/57**、生产 revive **1/1**，无 sanitizer/leak 诊断。这些是直接组件和固定 Linux loopback 证据；本步未运行完整 CTest、最终合同或远端交付，也不宣称动态 Cry 验证。


### Remote fire 服务端 fixture 包络（2026-12-17）

一次完整 `-j16` 运行中的 sequence 失败不是前节八项队列背压问题：两发均 accepted、launch 后 EXPIRED、无 DAMAGE，客户端有 2/2 SHOT ACK 且 pending=0，同一两进程测试单独运行可通过。成功轨迹的权威 launch tick 为 **76/123**，User 保持在 z≈2.5；失败轨迹的 `fire_view_waits` 从 62 增至 309。旧服务端 scenario 只在 tick 120 前交替 W/S，之后持续 W：tick 31–120 的 y≈0、z 在 2.465/2.55 间交替，**tick 121 已为 y=-8.38190317e-09、z=2.63500094**，tick 300 为 y=-1.17199063、z=17.8500252，tick 396 为 y=-37.7053299、z=26.0099373。延迟发射时服务端眼位到客户端声称点的几何因此合法 miss，根因是 fixture 离开近距区域。

`test_core_app_remote_fire_spread.py --sequence` 现对 tick **31–1500** 的每个真实 User 记录要求 `abs(y)<=0.001` 且 `2.4<=z<=2.6`，缺记录和越界分别报错。旧 fixture 的确定性 RED 精确为 `fixture User left envelope at tick 121: y=-8.38190317e-09 z=2.63500094`，不是间歇性的 `combat_damage_events=0`。独立复审又发现 `abs(NaN)>0.001` 为假；`cc80cd0d` 将 Y 拒绝条件改为 `not abs(y)<=0.001`，使 NaN/Inf 不能通过。一次性谓词探针由 `old_envelope_rejects_nan=False`（exit 1）变为 `new_envelope_rejects_nan=True`（exit 0），随后 sequence **1/1 PASS**。

最终 `core_app_remote_fire_view_server.scenario` 保留原 214 行前缀及其 tick-120 实际顺序 `120 key s 0`、`120 key w 1`，从 121 到 **1500** 每个 tick 继续 W/S 交替：奇数 tick 为 `key w 0`/`key s 1`，偶数 tick 为 `key w 1`/`key s 0`，最后是 **`1501 quit`**；文件精确 **2975 行**并保留末尾换行。中间 2973 行版本在四场景运行中为 3/4，sequence 缺 User tick 1500；只把 quit 移到 1501 又因 tick 1500 没有输入而得到 z=2.38000083 越界。scenario quit 在 `app_tick_level` 前处理，所以最终版本必须同时具有 tick-1500 W/S 输入和 1501 quit。Task 1 最终 sequence **1/1**、共享 fixture 四场景 **4/4**、相关选择 **16/16**。

本步精确循环取得 sequence **20/20 PASS（50.04 秒）**；Snowflake+ASan+UBSan 在 `detect_leaks=1`、UBSan halt 下运行 fire/spread/revive/sequence **4/4 PASS（CTest 2.85 秒）**，无 sanitizer/leak 诊断。改动仅为 validator、共享服务端 fixture 和文档，生产 C/C++、客户端 scenario、武器/瞄准/散布公式、协议与 Snowflake 均未改变。这里只消除该 fixture 的调度相关几何漂移，不宣称生产瞄准变化或所有网络时序问题已解决；完整 CTest、最终合同和远端交付尚未在本步执行。


### Remote movement 的本地 prediction presentation（2026-12-17）

前述 scenario 量化、视角旋转、BRPI 输入 tick、BRPS `(T,S)` 校正和完成排空规则不变。`6875776f` 在每次成功解码预测状态后保存完整 76 字节状态，并把其位置投影到独立 `prediction_world`；`2c7bf93a` 修正 trace 的权威来源和身份失效回退。输入产生仍只使用本地 scenario/ActionMap 状态，预测 mirror 不反向修改输入，也不作为 BRPI、BRPS 或 outbound World 的来源。

本地只读 API `core_app_remote_prediction_world()` 仅在 predictor、有效保存状态、mirror 和唯一 `remote_own_slot` 同时有效时返回 prediction mirror，否则返回权威 `presentation_world`。只有该唯一 AUTH 身份实体的组件 13/14/15 被预测位置覆盖，组件 16、身份、视角组件及其它实体保持权威值。缺失/重复身份不写其它实体并回退；恢复唯一身份且 projection 成功后才恢复 prediction view。权威提交先 clone/replace mirror，再重应用预测，OOM/FAILED/trace 错误沿现有 remote step 传播。

`network_client_prediction_present` 的 `authoritative=` 来自权威 presentation World。持久 observation 保存完整 `(entity,predicted,authoritative)` tuple，每个实际变化都更新，包括 predicted==authoritative；只有 pair-change 且二者不同才发射，equality update 使后续 re-divergence 可观察。Previous mirror position 只控制是否写组件。真实 loopback 验证每条 triple 不同，**不要求 last emitted x == final `predict_x`**；最终 stats/convergence 断言保持。普通 focused turn/level **2/2**、相关回归 **5/5**、额外 repeat **5/5**，ASan+UBSan direct **380/380** 加真实 turn/level **2/2** 已通过；Controller 独立运行两个 self-tests 与 turn/level **2/2**。早期普通和 sanitizer loopback 分别观测 620/726 present records 及各自 `present_x==predict_x`，这些只是历史运行观测，不是当前相等要求，也不是 canonical 值；中间 **246/255** turn observation 仍保留。

当前 `--connect` **没有 renderer/render loop**，所以这里的“presentation”是本地 World/API 状态，不是 GPU 或屏幕输出。whole-slice 终审、完整 CTest/最终合同和远端交付尚未在本 Step 1 执行；完整 mirror 合同和计数见 `client_prediction.md` §15。


### Presentation 评审修复与 code-HEAD 证据（2026-12-18）

`agent-912`/`agent-913` 的 whole-slice/scoped review 由 `a43bd93b915e063b10653f93b75d54c8684e1f07` 关闭 trace pair-change/equality finding；三条确定性 refresh 记录覆盖相同 refresh、authoritative-only change、equality suppression 和 re-divergence。输入产生仍不读取 prediction mirror，最终相等时不发射，不改变 scenario/BRPI/BRPS 语义。

`320e6c212e9af7fc1f07e552137f030fc2ba4117` 另以独立 `refresh_result` 修复初始实现的 ACK 生产回归，`agent-915` 确认 ADDRESSED；world trace 失败现在保持 FAILED 且在 controls 前返回，`remote_auth` 为 first/second FAILED、`acks=0`。Test-only `fd244292e3351ed04729e9dce5189dda1838bda1` 是独立 projectile fixture stabilization，仅改变单个测试的既有 scenario 选择并保留最初 25 个输入状态及 sibling registrations，`agent-916` 确认合理；它不是生产 projectile 修复。

此前 Controller 在 clean code HEAD `fd244292` 取得 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（234.70 秒）** 和三项 contracts **3/3（49.35 秒）**，Task 2 Step 2/3 完成。一次中间 fire-sequence 缺 damage、孤立 rerun 通过，连同 246/255 turn observation 保留。Step 4 最终 documentation-HEAD 门禁和 Step 5 远端身份仍 PENDING；可选 failure-injection/reset-drain hardening 与预存 tmpnam 警告继续 deferred，无渲染/GPU、完整 parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论。


### Turn direction ratio 与最新 code-HEAD 证据（2026-12-18）

上述 `6ea4ebe` 至少 255 samples/indices 0/254 方案是 bounded-window 历史。最终 documentation-HEAD full gate 的 `only 144 rotated forward frames; need 255` 失败中，x `0.984343588 -> 13.0454912`、z `0.0105429534 -> 1.51818609` 约 8:1，`moved_x=12.061147612 > 5` 且 `2 * abs(moved_z)=3.0152862732 < moved_x`，证明固定窗口仍依赖连接时长。

当前 test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 要求至少 8 个 rotated samples、first/last full-trajectory `moved_x>5` 和 **`2 * abs(moved_z) < moved_x`**，保留全部 rotated/no-unrotated wire 断言。`agent-917` 确认 ADDRESSED、无新破坏；这是测量修正，不是生产变化或削弱方向要求。普通 turn/level **2/2（0.58/0.62 秒）**、turn **20/20（12.92 秒）**、Snowflake ASan+UBSan turn/level **2/2（0.94/0.79 秒，无诊断）**。

Controller 随后在 clean committed HEAD `4757c8a4` 取得 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（227.91 秒）** 和三项 contracts **3/3（48.18 秒）**，diff/status 干净，Task 2 Step 3 在该最新 code HEAD 完成。既有 prediction mirror、tuple trace、`refresh_result`、stable projectile fixture 与此前 gate 证据保留；中间 fire-sequence、246/255 和其它时序观察不删除。Step 4 最终 documentation-HEAD 门禁和 Step 5 远端身份仍 PENDING，无渲染/GPU、CI、动态 Cry、原生平台、跨机或完整 CryENGINE parity 结论。


## 补充（2026-12-20）：远端视角俯仰的姿态限制

**当前合同（2026-12-20 crouch-first 更正）**：`remote_input_integrate_yaw`（`engine/apps/core_app/core_app_remote_input.c:48-79`）在把本 tick 的 `rotate_pitch` 增量加到本地俯仰之后，按本 tick 求值出的 held 动作夹取：站立与蹲伏 −80°..80°，趴下 −35°..45°。姿态顺序是参考 crouch-first：先看 `crouch`，再看 `prone`，否则站立——参考 `FigureOutStance`（`Game/GameDll/PlayerInput.cpp:779-792`）先测 `ACTION_CROUCH` 再测 `ACTION_PRONE`，`OnActionProne`（`:1229-1262`）只置 `ACTION_PRONE` 而不清 `ACTION_CROUCH`（清除那几行在 1247-1250 被注释掉）。因此蹲伏与趴下同时按住时保持蹲伏范围（±80°）；只有单独趴下才收窄到 −35°..45°。实现是 `prone = !crouch.down && prone.down`（同文件 66-67 行）。常量是同文件 38-42 行的 `CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT`、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT`、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT`（弧度），原固定 `CORE_APP_REMOTE_VIEW_PITCH_LIMIT` 已删除。参考是 `CPlayerRotation::GetStanceAngleLimits`（`PlayerRotation.cpp:146-173`）与 `ClampAngles`（`PlayerRotation.cpp:465-480`）。本节此前的“趴下优先于蹲伏（与 `core_app_simulation_intent` 相同）”已被本次更正取代。

**切片外的 open item**：`core_app_simulation_intent` 仍按 prone > crouch > stand 求值并只喂武器散布，与 `FigureOutStance` 的 crouch-first 不一致；它不在本切片内，未改动，记为 open item。

**夹取对象与重夹**：夹取作用于“已存俯仰 + 本 tick 增量”，与参考每帧夹取 `currentViewPitch + m_deltaAngles.x` 相同，鼠标增量每帧清零（`PlayerInput.cpp:773`）。因此收窄姿态会把已存俯仰拉回最近的合法值（站立或蹲伏时合法的 +80°，在只剩趴下、蹲伏已松开后的下一帧变成 +45°，不需要鼠标输入；蹲伏与趴下同时按住期间保持 +80°），而松开姿态不会移动已在更宽范围内的俯仰（−35° 松开趴下后保持 −35°，只有继续向下移动才到 −80°）。上段 2026-12-14 的“然后夹到 ±80°”、2026-12-16 的“stance 不改变视角”以及该两处把 prone 优先套到视角俯仰上的写法，都是各自日期的历史，已被 2026-12-20 的 crouch-first 更正取代。

**未改变**：偏航积分、`0.00333 × 45` 弧度比例、`cl.invert_mouse` 分支、`core_app_remote_input_view_pitch` 的签名与单位（弧度，正值向上看）、组件 19/20 编码、BRCF 布局、Snowflake 与网络代码都没有变化。服务端组件 20 合并门仍是固定 ±80°（`|值| ≤ 14564`，`core_app_net_transport.c:114,1399`），没有随客户端姿态变化；趴下范围落在该门之内。

**实测证据（2026-12-20 crouch-first 更正后）**：测试 `view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change`（`engine/tests/test_core_app_remote_input.c:877-932`，fixture `engine/tests/data/core_app_remote_view_pitch_stance.scenario`）。Task 3 RED（更正前，先改测试期望、仍是 prone 优先的夹取）：**27 passed / 1 failed / 28 total**，失败在二者同时按住的期望 `test_core_app_remote_input.c:902: fabs(pitch - stand) < 1e-9 is false`（prone 优先给出 +45°，参考保持 +80°）；Task 3 GREEN（`d64af166`）：`test_core_app_remote_input` **28/28**、`test_core_app_actions` **4/4**，相关 CTest 选择 17/17、注册数 684 不变。Task 4 Step 1 的 Snowflake+ASan+UBSan（`build-aoi-asan`，`BREAK_ENABLE_SNOWFLAKE=ON`，Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，C flags `-fsanitize=address,undefined -fno-omit-frame-pointer`，`ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`）在更正后的代码上重建两个目标并运行：remote-input **28/28**、actions **4/4**，退出码均为 0，输出中 AddressSanitizer/LeakSanitizer/UBSan/runtime error/SUMMARY 行数为 0，无 leak 诊断；本次构建无 linker warning（既有 vendored-Lua `tmpnam` warning 未出现在本次链接输出中，仅记为 pre-existing）。切片最初一轮（prone 优先版本）的 RED 为 27/1、失败在 `test_core_app_remote_input.c:900` 的第一个趴下期望，那一段属于已更正的历史。

**剩余边界**：梯子（−40°..80°）、抓重物把下限抬到 −35°、以及 `g_proneAimAngleRestrict_Enable` 后的趴下圆柱限制仍未实现，因为 Break 的远端客户端没有梯子、持物或 `raise_distance` 状态。参考的姿态状态机与有效性守卫（`CPlayer::Update` 中例如持重物时把趴下降为蹲伏，`Player.cpp:1298-1310`）也未实现：Break 在集成点只读本 tick 的 held 动作，没有 `STANCE_NULL`/既往姿态状态。本切片只交付站立/蹲伏/趴下的俯仰限制，不含姿态状态机、胶囊、动画、移动速度变化、服务端姿态、渲染相机、动态 Cry 对照、跨机或原生 Windows/macOS 验证；`core_app_simulation_intent` 的 prone 优先顺序是切片外 open item；CryENGINE parity 长期目标继续 active。

**完整门禁（2026-12-20）**：在 `a44bcd8d` 上首跑失败——未过滤 CTest 为 684 项中 4 项失败（452.05 秒），三项合同中 2 项失败；失败项为 `test_core_app_checkout_attributes_dangling`、`test_core_app_naming_contract`、`test_core_app_contract_compat`、`test_core_app_ctest_config_contract`。门禁日志显示单一原因：本切片在 `core_app_remote_input.c` 的两处注释里写了参考源文件名，而 `core_app` 中性角色命名合同禁止 `core_app` 源码出现旧角色词；不是时序失败，也不是既有缺陷。`8e552312` 把两处注释改为引用参考函数名 `GetStanceAngleLimits` 与 `FigureOutStance`（仅注释，合同与测试未改）；`d660def8` 改写了计划 Task 5 段落里一处引用合同 CJK 违禁词的句子。全新独立评审 `agent-936` 核验该修复波：生产改动仅注释、去注释后的对象代码与基线逐字节相同、扫描范围内无违禁词、合同通过、无新破坏。在 `d660def8` 上复跑：构建退出码 0，未过滤 CTest **684 项全部通过、0 失败（570.04 秒）**，4 项按配置跳过，三项合同 **3/3（54.30 秒）**。本段改变了文档 HEAD，推送前在该 HEAD 上再跑一次完整门禁，其结果不在仓库内回写。


## 补充（2026-12-23）：simulation 姿态选择统一为 crouch-first

`029f58c3` 将 `core_app_simulation_intent` 的 stance 从 prone > crouch > stand 改为 **crouch > prone > stand**，与参考 `FigureOutStance`（`Game/GameDll/PlayerInput.cpp:779-792`）一致。crouch 单独为 CROUCH，prone 单独为 PRONE，都未按下为 STAND；二者同时按住为 CROUCH。该值继续只经 `CoreAppMoveIntent.stance` → `CoreAppCombatBinding.user_stance` 用于武器散布，不改变移动、触摸、视角、跳跃、载具、动画、胶囊或姿态有效性状态机，网络格式与 Snowflake 不变。

直接测试 `simulation_intent_prioritizes_crouch_over_prone` 覆盖同时按住、先松开 crouch、再松开 prone。未改生产代码时精确为 **153 PASS / 1 FAIL**（同时按下仍返回 PRONE）；交换判断后 runtime、weapons、projectile、core_app combat **4/4 PASS**，Clang ASan+UBSan 同四项 **4/4** 且无诊断。完整普通 CTest **619 项 = 615 PASS + 4 个既有条件 SKIP + 0 FAIL**。上文 prone-first 及“切片外 open item”均为历史记录。
