# Device Enrollment Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Devices exchange a one-time enrollment code for their own key id and PSK over TLS; the server adds the key to its keyring and persists it.

**Architecture:** Pure C11 library `break_enroll` (code table with SHA-256 hashes, one-time redeem, expiry, key generation into `break_keyring`); `break_session` handles `ENROLL`/`ENROLL_RESULT` in the NEW state when an enroll table is set; core_app opts in with `--enroll-codes-file`.

**Tech Stack:** C11, `break_crypto` (SHA-256, CSPRNG), `break_keyring`, `break_session`, CTest.

Spec: `docs/superpowers/specs/2026-11-29-device-enrollment-design.md`.

## Global Constraints

- Codes are 16 random bytes, text form 32 hex digits; only their SHA-256 is stored.
- `ENROLL` id `0x400e` v1 payload 16 bytes, phase ANY, accepted only while the session is NEW; `ENROLL_RESULT` id `0x400f` v1 payload 41 bytes `status u8 || key_id[8] || psk[32]` (zeros after status on reject).
- One ENROLL per connection; the server closes the session after answering.
- Rejection reasons are not distinguished on the wire; they are counted in stats.
- Code comparison scans every stored hash without early exit.
- `BREAK_ENROLL_MAX_CODES` 1024. Code file lines: `<32 hex code> <expires unix ms>`, `#` comments and blank lines skipped, all-or-nothing.
- Builds `build-aoi-net` (-Werror), `build-aoi-asan`; full ctest stays green; mutations turn tests red.

---

### Task 1: `break_enroll` library

**Files:** Create `engine/src/network/break_enroll.{h,c}`, `engine/tests/test_break_enroll.c`; modify `engine/CMakeLists.txt` (add to `break_net` sources after `break_keyring.c`, plus a standalone test target linking `break_crypto` and compiling `break_keyring.c`, guarded by `BREAK_ENABLE_CRYPTO`).

**Interfaces (exact):**

```c
#define BREAK_ENROLL_MAX_CODES 1024u
typedef struct BreakEnroll BreakEnroll;
typedef u64 (*BreakEnrollClockMsFn)(void *user);
BreakEnroll *break_enroll_create(BreakKeyring *ring, u32 max_codes,
                                 BreakEnrollClockMsFn clock, void *clock_user);
void break_enroll_destroy(BreakEnroll *enroll);
bool break_enroll_add_code(BreakEnroll *enroll, const u8 code[16], u64 expires_ms);
bool break_enroll_load_codes_file(BreakEnroll *enroll, const char *path);
typedef enum BreakEnrollResult {
    BREAK_ENROLL_OK = 0,
    BREAK_ENROLL_REJECTED,
    BREAK_ENROLL_FULL
} BreakEnrollResult;
BreakEnrollResult break_enroll_redeem(BreakEnroll *enroll, const u8 code[16],
                                      u8 out_key_id[8], u8 out_psk[32]);
typedef struct BreakEnrollStats {
    u64 redeemed, unknown, reused, expired, ring_full;
} BreakEnrollStats;
void break_enroll_stats(const BreakEnroll *enroll, BreakEnrollStats *out);
u32 break_enroll_code_count(const BreakEnroll *enroll); /* unused, unexpired-or-not */
```

Semantics: create returns NULL for a NULL ring or clock, or max_codes outside 1..1024. add_code refuses NULL, a duplicate code, a full table. load_codes_file replaces the table with the file's codes (all-or-nothing; a code already redeemed in this process stays redeemed if it reappears — keep a redeemed flag keyed by hash). redeem: hash the code, scan all slots without early exit; no match → unknown; matched but used → reused; matched but `clock() >= expires_ms` → expired; otherwise generate key_id (8 random bytes, retry up to 8 times if `break_keyring_resolve` finds it) and psk (32 random bytes), `break_keyring_add`; on add failure → ring_full and the code stays unused; on success mark used and return OK. On any non-OK result the outputs are zeroed. Key and code bytes in locals are wiped with volatile stores.

- [ ] Step 1: failing tests in `test_break_enroll.c`: create argument checks; add/duplicate/full; redeem OK returns a key that `break_keyring_resolve` finds with the same PSK; second redeem of the same code → REJECTED and stats.reused 1; unknown code → REJECTED, stats.unknown; expiry boundary (valid at expires-1, rejected at expires) with an injected clock; ring full (ring capacity 1 already holding a key) → FULL, code still unused (a later redeem after removing the key succeeds); outputs zeroed on reject; codes file: comments/blank lines/CRLF, malformed line or bad hex → false and table unchanged, over 1024 codes → false; a code redeemed before a reload stays redeemed after the file is reloaded with it; `code_count`.
- [ ] Step 2: configure/build fails (missing source) — RED.
- [ ] Step 3: implement.
- [ ] Step 4: run in `build-aoi-net`, `build-aoi-asan`, `build-aoi-tsan`.
- [ ] Step 5: mutations: skip the used check; `>` instead of `>=` on expiry; store the code instead of its hash (assert via a test that the table never contains the plaintext — expose nothing; instead test that two codes with equal hash prefix are distinct is not possible, so cover by review); early-exit scan (review); outputs not zeroed on reject; code consumed on ring-full; reload forgets redeemed state.
- [ ] Step 6: commit `network: add one-time device enrollment codes`.

### Task 2: session wiring and wire messages

**Files:** `engine/src/network/break_net_message_registry.{h,c}` (ids 0x400e/0x400f, payload limits 16/41, phase ANY), `engine/src/network/break_session.{h,c}` (`break_session_manager_set_enroll(manager, BreakEnroll *)`, NEW-state handling, reply, close; `bool break_session_enroll_client_send(BreakNetReactor *, BreakConnectionKey, const u8 code[16])`), `engine/tests/test_break_session.c`.

- [ ] Failing loopback tests: without an enroll table ENROLL is rejected (session CLOSING, no reply); with one, a valid code gets `ENROLL_RESULT` status 0 with key id/psk and the session closes; a new connection authenticates with AUTH v2 using that key (auth callback `break_keyring_resolve` on the same ring); the same code again gets status 1; ENROLL on an authenticated session is rejected; a wrong-size ENROLL is rejected by the registry.
- [ ] Implement, run normal/ASan/TSan, mutations (no NEW-state check, no close after reply, reply sent before redeem), commit `network: answer ENROLL with a fresh device key`.

### Task 3: core_app `--enroll-codes-file` and docs

**Files:** core_app transport + main + tests; docs `transport_security.md` §4, `core_app_integration.md`, `security_threat_model.md`, `Implementation_Status.md`, spec status line.

- [ ] Failing tests: start with keyring + codes file; a client enrolls with a code, then authenticates with the returned key; the keyring file now contains that key line; the code cannot be reused; `--enroll-codes-file` without `--keyring-file` is a CLI error.
- [ ] Implement (append the new key line to the keyring file with one write; reload the codes file on the keyring cadence), run full suites, mutations, docs, commit, push.
