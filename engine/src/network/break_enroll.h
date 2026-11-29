#pragma once
/* One-time device enrollment codes: a fixed-capacity table of codes an
 * operator hands to devices out of band. A device redeems its code once for
 * a fresh AUTH v2 key id and PSK, which are added to a break_keyring.
 *
 * A code is 16 random bytes; the table stores only its SHA-256 and an
 * expiry time in the injected clock's milliseconds. A code is redeemable
 * while clock() < expires_ms. Redeeming compares the hash against every slot
 * in constant time (no early exit on a match).
 *
 * Codes file: one "<32 hex code> <expires unix ms>" per line (one space, the
 * expiry is decimal digits that fit in a u64); lines starting with '#' and
 * empty lines are skipped; "\r\n" line ends are accepted; codes must not
 * repeat; at most max_codes codes and 256 KiB. Loading is all-or-nothing:
 * the file is parsed into a scratch table first and only then replaces the
 * table; on any failure the table is unchanged.
 *
 * Redeemed state lives only in this process. Every code redeemed through a
 * table stays redeemed for that table's lifetime, even when a reload or
 * add_code brings it back.
 *
 * One owner, no locks: use a table and its ring from one thread only (for
 * a server, the Logic thread that runs break_session). The ring must outlive
 * the table. Every copy of code, key and PSK bytes the library makes is
 * wiped before it is released. */

#include <core/types.h>

#include "network/break_keyring.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_ENROLL_MAX_CODES 1024u

typedef struct BreakEnroll BreakEnroll;

/* Milliseconds on the same scale as the codes' expires_ms (unix ms for a
 * codes file). */
typedef u64 (*BreakEnrollClockMsFn)(void *user);

/* max_codes 1..BREAK_ENROLL_MAX_CODES; NULL for a NULL ring or clock, a bad
 * max_codes or OOM. The table does not own the ring. */
BreakEnroll *break_enroll_create(BreakKeyring *ring, u32 max_codes,
                                 BreakEnrollClockMsFn clock, void *clock_user);
/* Wipes the table, then frees. NULL is a no-op. */
void break_enroll_destroy(BreakEnroll *enroll);

/* Adds a code (16 raw bytes) valid while clock() < expires_ms. False for
 * NULL, a code already in the table, a full table or a hashing failure. */
bool break_enroll_add_code(BreakEnroll *enroll, const u8 code[16], u64 expires_ms);
/* Replaces the table with the codes file at path (see the header comment).
 * False when the file is unreadable, too large, malformed or holds more
 * than max_codes codes. The file is read unbuffered into a heap buffer that
 * is wiped before it is freed. */
bool break_enroll_load_codes_file(BreakEnroll *enroll, const char *path);

typedef enum BreakEnrollResult {
    BREAK_ENROLL_OK = 0,
    BREAK_ENROLL_REJECTED, /* unknown, already redeemed or expired code */
    BREAK_ENROLL_FULL,     /* the key could not be issued: the ring is full,
                            * 8 random key ids all collided, or the CSPRNG,
                            * allocation failed, or persistence append failed
                            * and was verifiably rolled back; code stays unused */
    BREAK_ENROLL_PERSISTENCE_UNKNOWN /* disk state is unknown: outputs are zero,
                                      * but the code and issued key stay redeemed */
} BreakEnrollResult;

/* Redeems code: on BREAK_ENROLL_OK a new random key id and PSK are in the
 * ring and copied to out_key_id/out_psk, and the code is used up. On any
 * other result both outputs are zeroed (when non-NULL). */
BreakEnrollResult break_enroll_redeem(BreakEnroll *enroll, const u8 code[16],
                                      u8 out_key_id[8], u8 out_psk[32]);

typedef enum BreakEnrollPersistResult {
    BREAK_ENROLL_PERSIST_OK = 0,
    BREAK_ENROLL_PERSIST_FAILED_ROLLED_BACK,
    BREAK_ENROLL_PERSIST_FAILED_UNKNOWN
} BreakEnrollPersistResult;
typedef BreakEnrollPersistResult (*BreakEnrollAppendFn)(void *user, const u8 key_id[8],
                                                        const u8 psk[32]);
typedef BreakEnrollPersistResult (*BreakEnrollRollbackFn)(void *user,
                                                          const u8 key_id[8]);

/* Optional synchronous persistence, normally installed by the embedding app
 * before any code is redeemed. append runs after the key enters the ring but
 * before the code is consumed. FAILED_ROLLED_BACK removes the key, leaves the
 * code unused and returns BREAK_ENROLL_FULL. FAILED_UNKNOWN instead keeps the
 * code and key redeemed, zeroes the outputs and returns
 * BREAK_ENROLL_PERSISTENCE_UNKNOWN: the caller must not pretend that ring,
 * code and disk are all unchanged. rollback runs before cancel removes the
 * key and must return OK before cancel has any effect; every other result
 * keeps the redeemed state. Callbacks must not mutate the table or ring. Both
 * functions are NULL to clear; otherwise both are required. False after any
 * historical redeem, including one later cancelled. */
bool break_enroll_set_persistence(BreakEnroll *enroll, BreakEnrollAppendFn append,
                                  BreakEnrollRollbackFn rollback, void *user);

/* Undoes a redeem whose result could not be delivered: when code was
 * redeemed through this table and key_id is the key that redeem issued
 * (still in the ring), removes that key from the ring and makes the code
 * redeemable again. The issued key is resolved (and its temporary PSK wiped)
 * before rollback; if it is already absent, rollback is not called. Call it
 * right after the redeem: reloading or re-adding the code clears the issued
 * id, and cancel then fails without changing the redeemed state.
 * stats.redeemed is not lowered. False, changing nothing, for NULL
 * arguments, a code not redeemed here, or a key_id that is not its issued
 * key. */
bool break_enroll_cancel(BreakEnroll *enroll, const u8 code[16], const u8 key_id[8]);

/* Redeem outcomes since create; ring_full counts every BREAK_ENROLL_FULL. */
typedef struct BreakEnrollStats {
    u64 redeemed, unknown, reused, expired, ring_full, persistence_unknown;
} BreakEnrollStats;

/* Copies the counters into out; all zero for a NULL enroll. */
void break_enroll_stats(const BreakEnroll *enroll, BreakEnrollStats *out);
/* Codes in the table not yet redeemed, expired or not; 0 for NULL. */
u32 break_enroll_code_count(const BreakEnroll *enroll);

#ifdef __cplusplus
} /* extern "C" */
#endif
