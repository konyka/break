# Camera Flow Data Activation Design

**Date:** 2026-12-16
**Reference:** `FlowCameraNodes.cpp:17-178`

## Problem

The existing `break_flow` runtime has exec events and pull-based scalar evaluation only. `Camera:Camera` additionally needs Vec3 ports, and both camera nodes are activated by value inputs and emit outputs during regular Update. Adding an artificial exec input would not match the reference.

## Design

1. Add `BREAK_FLOW_PORT_VECTOR` alongside EXEC and VALUE. Camera pos/dir use VECTOR; roll/active and all YPR ports use VALUE. Add an EVENT vector output port and `break_flow_runtime_post_vector` for hosts that have a Vec3 event.
2. Extend queued events with an optional Vec3 payload. Scalar and vector output activation enqueue the target port and preserve payload through delays and event ordering, as exec activation already does.
3. Add runtime input storage for math and camera nodes, initialized from node fields. Value activation updates exactly one stored input before evaluating/activating the node. Legacy pull-based `eval_input` remains unchanged for existing graphs.
4. Math nodes activated by scalar inputs emit scalar outputs; camera nodes emit scalar/vector outputs. Value outputs targeting legacy action nodes keep the legacy pull-only behavior and do not enqueue new work. A graph flag enables this new data-activation path only when a camera node is present, so legacy graphs do not change event counts or budgets.
5. Camera activation uses `MovieCameraFlowHost` owned by the runtime, with per-node local-entity checks identical to ViewShake. No active-view requirement is added.
6. Initialize/reset computes regular-update flags: Camera reads active, YPR is always on. Each tick schedules due Update work in node-id order; Update emits current camera outputs. Runtime rollback includes camera state, stored inputs, and regular flags.
7. core_app synchronizes the runtime camera from the active view before flow ticking and applies it back afterward. When a sequence camera is active, that sequence camera is the system camera; the inactive follow view is not updated.

## Serialization

Node records keep the v3 layout. New node types and link kind 3 are rejected by older readers as unknown; existing v1/v2/v3 assets are unchanged. Camera fields: a/b/c=position, d/e/f=direction, g=roll, h=active (0 false, nonzero true). YPR: a/b/c=yaw/pitch/roll. No golden bytes for existing fixtures change; new golden coverage includes VECTOR links.

## Acceptance

TDD covers direct scalar and Vec3 activation, partial-port fallback, math-to-camera activation, regular Update ordering, zero-direction atomicity, local entities, rollback, v1/v2 compatibility, and the real core_app active follow camera. Mutation tests must kill each new branch before documentation claims parity.
