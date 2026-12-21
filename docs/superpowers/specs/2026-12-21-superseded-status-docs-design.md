# Superseded status statements in the replication line: a documentation contract

**Date:** 2026-12-21
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Problem

The status documents of the World replication line were written one slice at a time. Each slice
appended its own section and closed with a list of what it did not deliver. Later slices delivered
several of those items but did not go back to the earlier lists. The documents themselves say that
earlier prose is kept and that later sections take precedence, so the history is not the defect;
the defect is that a reader who lands on an earlier "still not done" statement has no pointer to
the delivery that replaced it.

`docs/cross_engine/missing_capabilities.md:9` already states the reading rule: its current-status
section wins over the dated log. The dated log itself has no such rule per line. A reader of
`docs/design/online_session_network.md:189` reads "core_app enablement, production level
rebaseline, shared World across connections, prediction rollback and remote acceptance are still
not done" and has to find the 2026-12-14 list at line 819 to learn that all four were delivered.
That sentence was the source of the CryNetwork row in the gap table quoted in the request.

## Verified stale statements

Every entry below was checked against the tree at `d3e4931e` before this slice. "Still valid"
names the part of the same sentence that remains true and must not be marked as replaced.

| Document | Line | Stale part | Delivery | Still valid |
|---|---:|---|---|---|
| `docs/design/ecs_snapshot_replication_aoi.md` | 507 | adapter and core_app publish only through coalesce `BreakWorldSnapshotPublication` | `8d584134` adapter log mode, `a53aac0d` adapter log publish path | non-reliable path uses `publication` |
| same | 547 | adapter publish path still uses coalesce `publication` | `8d584134` | non-reliable path uses `publication` |
| same | 586 | core_app does not wire the per-connection diagnostic World into the merge | `920a1bcd` (`net_client_view_open/close/rebaseline/apply`, `net_client_view_validate`) | merge only accepts components 19 and 20 of the connection's own slot; the diagnostic World of other entities is not merged |
| same | 616 | adapter still passes `publication`; `--world-reliable` drives the log outside the adapter | `8d584134` | non-reliable path passes `publication` |
| same | 646 | adapter still passes `publication`; `publish_log_max_unacked` is a later slice | `8d584134` sets `publish_log_max_unacked = 4` (`CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT`) | non-reliable path passes `publication` |
| same | 700 | core_app does not call `BreakAuthorityMerge` on OPEN/CLOSE/REBASELINE, no validation callback | `920a1bcd` | — |
| same | 732 | view yaw is not used for movement direction | `b88d2fde` (`core_app_remote_input_move` rotates by `view_yaw`; `move_input_turns_with_the_view_yaw`; `test_core_app_network_remote_turn_move`) | only the view is delegatable (`component_count = 2u`) |
| same | 750 (first sentence) | server does not settle fire or line of sight from view direction | `b36ec634` (`build_request` uses yaw/pitch and 2000 m; `view_rotation_drives_fire_direction`) | line of sight is not settled from view direction; the stance boundaries listed in the second sentence stand |
| same | 241 | production core_app/editor wiring, World delta, reliable recovery and the full asset chain are still not done | World delta `0x400A/0x400B` and `core_app` `--world-replication` are delivered; reliable per-epoch publish is delivered | editor aspect wiring and the full asset chain |
| same | 252 | core_app enablement, production level rebaseline, reliability, prediction rollback | `491ffa02`, `61381f6e`, `b36ec634` and `test_core_app_network_remote_client_view` are delivered | — |
| same | 265 | no session, bridge or owner drain | `0x400A` `BreakWorldSession` bridge and owner drain delivered | — |
| same | 278, 287 | production level rebaseline, shared World across connections, persistent identity, authoritative simulation merge not done | core_app level rebaseline and shared World (`920a1bcd`) delivered; persistent identity via component 10 (`0f50fb87`) delivered | authoritative simulation merge |
| same | 323 | Runtime snapshot/lease/BRWD/BRFG data plane mapping not implemented | snapshot notice data plane delivered (`48d383c8` record) | Coordinator auto-registration remains open |
| same | 359 | identity map not wired into BRWD/aspect wire formats or core_app level changes | `920a1bcd` binds slot ids per connection (`client_view_ids`) | — |
| same | 369 | no filter wired into publication, world session or `--world-replication` | `491ffa02`, `61381f6e` (`publish_keep`, `net_world_prediction_keep`) | — |
| same | 399 | core_app and Runtime adapter do not call the filter | `491ffa02`, `61381f6e` | — |
| `docs/design/runtime_world_aoi_integration.md` | 172-174 | core_app `net_world_publish_runtime` does not set `publish_keep` | `491ffa02` (`core_app_net_transport_world_adapter_register` sets `publish_keep`) | — |
| same | 228, 237 | multi-dimensional position, per-identity range, fixed-object culling, level users, physics character not delivered | `a6ec4303` (physics radius), `de96f8af` (fixed-object cull), `5065659f` (identity group), `8223d3ab` (level users), `5a737773` (3D) | `break_aoi` grid deliberately not used |
| same | 245 | per-identity range, fixed objects, cross-process identity directory not delivered | `5065659f`, `de96f8af`, `9080ce8f`, `a6364b09` | — |
| `docs/Implementation_Status.md` | 15486 | level users, physics character, AOI culling, slot identity binding not done | `0f50fb87`, `8223d3ab`, `491ffa02`; client prediction correction uses BRCC (`0x4022`) and BRPS v2 as well as `0x400d` | non-level-users prediction path still uses `0x400d` only |
| same | 15514 | level users, physics character, AOI culling, cross-process identity directory, anonymous mode not done | `8223d3ab`, `491ffa02`, `9080ce8f`, `a6364b09`, `075757ac` | slot number not fixed by `key_id` (reclaim returns to preferred slot when free) |
| same | 15527 | AOI culling in core_app is a later slice | `491ffa02`, `61381f6e` | prediction slots remain 8 fixed entities |
| same | 15540 | reliable log path culling, multi-dimensional position, per-identity range, level users, physics character not delivered | `61381f6e`, `5a737773`, `5065659f`, `8223d3ab` | `break_aoi` grid deliberately not used |
| same | 15587 | 3D, per-identity range, fixed-object culling, level users, physics character not delivered | `5a737773`, `5065659f`, `de96f8af`, `8223d3ab` | `break_aoi` grid deliberately not used |
| same | 15618 | client physics character prediction and correction, physics radius culling, 3D, cross-process identity directory, anonymous mode not delivered | `3c907e3a`, `a6ec4303`, `5a737773`, `9080ce8f`, `a6364b09`, `075757ac` | remote user interaction and presentation and collision and saving remain open |
| same | 15705 | multi-server-instance shared directory, 3D prediction body not delivered | `5a737773` (3D delivered); `a6364b09` (remote directory) | multi-instance shared directory via a directory service |
| same | 15715 | client physics character prediction; multi-instance shared identity directory; remote user presentation | `3c907e3a`, `a6364b09` | remote user interaction and presentation remain out of scope |
| `docs/cross_engine/missing_capabilities.md` | 82 | AOI scope predicate is not called by Publication, Runtime adapter or `core_app --world-replication` | `491ffa02`, `61381f6e` | — |
| same | 1375 | core_app diagnostic World not wired into the merge | `920a1bcd` | merge only accepts components 19 and 20 |
| same | 1380-1382 | core_app AOI filtering precondition not met | `491ffa02` | `break_aoi` grid not used |
| same | 1419 | level users, physics character, AOI culling, cross-process identity directory, anonymous mode not delivered | as line 15514 | slot number not fixed by `key_id` |
| same | 1425 | AOI culling in core_app remains not delivered | `491ffa02`, `61381f6e` | prediction slots remain 8 fixed entities |
| same | 1431, 1451 | reliable log path culling, multi-dimensional position, per-identity range, fixed-object culling, level users, physics character, cross-process identity directory, anonymous mode not delivered | `61381f6e`, `5a737773`, `5065659f`, `de96f8af`, `8223d3ab`, `9080ce8f`, `075757ac` | `break_aoi` grid deliberately not used |
| same | 1457 | 3D, per-identity range, fixed-object culling, level users, physics character, cross-process identity directory, anonymous mode not delivered | as line 1431 | `break_aoi` grid deliberately not used |
| same | 1463 | client physics character prediction, physics radius culling, 3D, cross-process identity directory, anonymous mode not delivered | `a6ec4303`, `5a737773`, `9080ce8f`, `075757ac` | remote user interaction and presentation and collision and saving |
| same | 316 | `core_app` interest culling does not cull fixed diagnostic objects, needs `--level-user-interest-radius` | `de96f8af` (`--interest-cull-fixed-objects`) | `break_aoi` grid not used |
| `docs/design/online_session_network.md` | 145, 156, 169 | session send/receive, aspect bridge, core_app/editor wiring, World delta, reliable recovery not done | delivered through 2026-12-01 | editor aspect wiring; full asset chain |
| same | 189 | core_app enablement, production level rebaseline, shared World across connections, prediction rollback not done | 2026-12-14 list at line 819 | cross-machine acceptance |
| same | 225 | shared live World, authoritative simulation merge, Runtime Core mapping not done | `920a1bcd` | authoritative simulation merge |
| `docs/design/core_app_integration.md` | 2028 | client-side presentation/mirror World wiring, replacing prediction objects with real level user entities not done | `3c907e3a`, `6875776f` (prediction presentation mirror) | replacing prediction bodies with level user entities |
| same | 2175 | level users, physics character, AOI culling, cross-process identity directory, anonymous mode not delivered | as line 15514 | slot number not fixed by `key_id` |

Line numbers are the ones at `d3e4931e`. Inserted notes shift lines below them, so the notes and the
contract refer to statements by their text, not by number.

### Citations that the notes would invalidate

- `docs/cross_engine/missing_capabilities.md:82` cites `ecs_snapshot_replication_aoi.md:369`. That
  line moves when a note is inserted after it, and the statement it cites is itself stale. The
  citation is removed together with the note on line 82.
- `docs/cross_engine/missing_capabilities.md:316` cites `runtime_world_aoi_integration.md:245`. The
  line moves and the statement it cites is stale. The citation is replaced by a note naming
  `--interest-cull-fixed-objects`.
- `docs/cross_engine/missing_capabilities.md:83` cites `core_app_integration.md:2072`. Line 2072
  moves when the note on line 2028 is inserted above it. The citation is re-pointed to the note.
- `docs/cross_engine/missing_capabilities.md:315` cites `ecs_snapshot_replication_aoi.md:283`. A note
  is inserted after line 287, so 283 does not move. No change.
- `docs/cross_engine/missing_capabilities.md:97` cites `runtime_world_aoi_integration.md:228`. A note
  is inserted directly after line 228, so 228 itself still addresses the same sentence. No change.
- `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md:10` cites
  `ecs_snapshot_replication_aoi.md:750`. Notes are inserted above line 750, so that citation moves.
  The spec is a dated record of a completed slice and is left unchanged; reviewers should judge
  whether to re-point it. **Assumption:** leaving it is preferred over editing a closed record, and
  the plan lists it as a decision point for review rather than a silent omission.

All other `.md:NNN` citations found in the tree point at ranges at or above line 1 and below the
first insertion point (lines 1-240 of `ecs_snapshot_replication_aoi.md`, lines 1-1400 of
`missing_capabilities.md`, lines 1-120 of `online_session_network.md`, lines 1-171 of
`runtime_world_aoi_integration.md`, lines 1-2000 of `core_app_integration.md`) and do not move.
`docs/Implementation_Status.md` has no `.md:NNN` citation from another document to a line after
15486.

## Approach

Two changes, no production code:

1. **Supersession notes.** After each stale statement (or the paragraph carrying it) append one
   short paragraph in the style the documents already use: a line that begins
   `已由本切片之前的交付取代`, then in parentheses the delivery commit and the test name, then the
   delivered behavior, then `仍成立：` followed by what still holds where there is such a part, and
   finally `旧条目保留原文。` The wording is Chinese to match the surrounding text. The original
   sentence is never deleted or rewritten, so every historical record stays byte-identical.
2. **A documentation contract test.** `engine/tests/test_superseded_status_notes.py`, registered as
   `test_superseded_status_notes` with labels `headless;platform_contract`, is a Python 3 script
   that reads the six documents and checks a fixed table of `(document, stale phrase)` entries:
   within the same section (a block between two `## ` headings) and within 8 lines after a line
   containing the stale phrase, a note line must contain the word `取代` and the delivery commit.
   The script is RED on the current tree with one finding per entry and turns GREEN when the notes
   are in place.

The contract is what makes this a TDD change rather than a prose edit: a reviewer or a later
contributor can run it and see whether any listed statement lost its note, and a mutation that
deletes one note fails the contract.

### Why a contract rather than an append-only audit section

| Option | Trade-off |
|---|---|
| **Notes at each statement plus a contract (chosen)** | A reader at the stale sentence finds the pointer where it is needed; the contract keeps the set closed; the diff is spread over six documents. |
| One "status reconciliation" section appended to each document | Small diff, but a reader at line 189 still sees the stale sentence first and the document index becomes another list that drifts. |
| Rewrite the stale sentences | Loses the historical record the documents explicitly keep, and no test can tell an intended rewrite from a mistake. |

## Contract details

`engine/tests/test_superseded_status_notes.py`:

- Usage: `test_superseded_status_notes.py [REPOSITORY_ROOT]`; exit 0 clean, 1 findings, 2 self-test
  failure. The repository root defaults to `Path(__file__).resolve().parents[2]`.
- Self-tests run before the scan and exercise the matcher on inline strings: a note within range
  passes; a note beyond the 8-line window fails; a note across a `## ` boundary fails; a note
  missing `取代` fails; a note naming the wrong commit fails; a stale phrase that no longer exists
  is reported separately as a missing anchor (exit 2) because it means the table drifted from the
  documents.
- The table lives in the script as a tuple of `(document, section_hint, stale_phrase,
  delivery_commit)`. `section_hint` is the `## ` heading text that introduces the stale sentence,
  so that a phrase that appears in several sections is matched in the right one. Matching is done
  on the line text with the heading of the enclosing section tracked.
- Note range: from the line after the stale sentence up to and including line 8 after it, stopping
  at the next `## ` heading. A note is one line that contains `取代` and the delivery commit
  string.

The table is derived from the verified table in this design; the implementation plan lists the
exact entries and the exact note text for each.

## Verification

- RED: `python3 engine/tests/test_superseded_status_notes.py` on the unchanged tree prints one
  finding per table entry and exits 1; CTest `test_superseded_status_notes` fails after the CMake
  reconfigure.
- GREEN: after the notes, the same command prints `superseded status notes: N entries, 0 findings`
  and exits 0.
- Mutation: remove one note and confirm the contract reports exactly that entry (exit 1), restore.
- The three repository contracts of the gate:
  `test_repo_naming_contract` (STAGE 4 scans every edited document; the note wording must pass
  the role-word and legacy-prefix filters),
  `test_core_app_contract_compat` and `test_source_encoding` (mojibake scan of `docs/*.md`).
  The `core_app` naming contract scans `docs/design/core_app_integration.md` up to its history
  marker `<!-- CORE_APP_HISTORY_BEGIN -->` at line 1277 only; the notes are at lines 2028 and 2175,
  below the marker, but the script still runs for the edited file.
- The complete, unfiltered gate (`cmake --build build-predict`, then `ctest --test-dir build-predict
  -j3 --output-on-failure`) with the new test registered: 686 tests expected, 0 failures, 4
  configuration skips unchanged.
- An independent `coder` reviewer checks each note against the code and commits cited in it and
  checks the stale-phrase table against the tree.

## Assumptions

- Notes are written in Chinese to match every surrounding document; no English note is added.
- Commit ids in notes are short 8-character ids as the documents use them.
- Test names in notes are the CTest names or the direct test function names as the documents use
  them.
- The dated spec `2026-12-20-remote-view-pitch-stance-design.md` is not edited; its line citation
  to `ecs_snapshot_replication_aoi.md:750` is recorded here as a known shift.
- The contract table is the source of truth for the set; a later slice that supersedes another
  statement adds one row and one note in the same change.
