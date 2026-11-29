#include "network/break_enroll.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <crypto/break_crypto.h>

#define ENROLL_MAX_FILE_BYTES (256u * 1024u)
#define ENROLL_KEY_ID_ATTEMPTS 8u

typedef struct BreakEnrollSlot {
    u8 occupied;
    u8 redeemed;
    u8 hash[32];
    u64 expires_ms;
    /* key issued by the redeem of this slot (valid while issued_valid) */
    u8 issued_key_id[8];
    u8 issued_valid;
} BreakEnrollSlot;

/* Occupied slots are kept contiguous: slots[0..count). redeemed_hashes
 * holds the hash of every code redeemed through this table, so a code that
 * comes back through a reload or add_code stays redeemed. */
struct BreakEnroll {
    BreakKeyring *ring;
    BreakEnrollClockMsFn clock;
    void *clock_user;
    BreakEnrollSlot *slots;
    u32 capacity;
    u32 count;
    u8 (*redeemed_hashes)[32];
    usize redeemed_count;
    usize redeemed_capacity;
    BreakEnrollAppendFn append;
    BreakEnrollRollbackFn rollback;
    void *persistence_user;
    BreakEnrollStats stats;
};

static void enroll_wipe(void *p, usize n)
{
    volatile u8 *v = (volatile u8 *)p;
    while (n-- != 0u) {
        *v++ = 0u;
    }
}

static bool enroll_was_redeemed(const BreakEnroll *enroll, const u8 hash[32])
{
    usize i;
    for (i = 0u; i < enroll->redeemed_count; i++) {
        if (memcmp(enroll->redeemed_hashes[i], hash, 32u) == 0) return true;
    }
    return false;
}

/* Index of hash among the occupied slots, or enroll->count when absent. For
 * management calls only; redeem scans with enroll_match. */
static u32 enroll_find(const BreakEnroll *enroll, const u8 hash[32])
{
    u32 i;
    for (i = 0u; i < enroll->count; i++) {
        if (memcmp(enroll->slots[i].hash, hash, 32u) == 0) return i;
    }
    return enroll->count;
}

/* Compares hash against every slot without an early exit. */
static bool enroll_match(const BreakEnroll *enroll, const u8 hash[32], u32 *out_index)
{
    u32 found = 0u;
    u32 selected = 0u;
    u32 i;
    for (i = 0u; i < enroll->capacity; i++) {
        const BreakEnrollSlot *slot = &enroll->slots[i];
        u32 diff = 0u;
        u32 match;
        u32 j;
        for (j = 0u; j < 32u; j++) diff |= (u32)(slot->hash[j] ^ hash[j]);
        /* diff is 0..255: (diff - 1) >> 8 is 1 exactly when diff == 0 */
        match = ((diff - 1u) >> 8) & (u32)slot->occupied & 1u;
        selected |= i & (0u - match);
        found |= match;
    }
    *out_index = selected;
    return found != 0u;
}

static bool enroll_reserve_redeemed(BreakEnroll *enroll)
{
    u8 (*grown)[32];
    usize capacity;
    if (enroll->redeemed_count < enroll->redeemed_capacity) return true;
    capacity = enroll->redeemed_capacity == 0u ? 16u : enroll->redeemed_capacity * 2u;
    if (capacity > ((usize)-1) / 32u) return false;
    grown = (u8 (*)[32])calloc(capacity, 32u);
    if (grown == NULL) return false;
    if (enroll->redeemed_count != 0u) {
        memcpy(grown, enroll->redeemed_hashes, enroll->redeemed_count * 32u);
        enroll_wipe(enroll->redeemed_hashes, enroll->redeemed_capacity * 32u);
    }
    free(enroll->redeemed_hashes);
    enroll->redeemed_hashes = grown;
    enroll->redeemed_capacity = capacity;
    return true;
}

BreakEnroll *break_enroll_create(BreakKeyring *ring, u32 max_codes,
                                 BreakEnrollClockMsFn clock, void *clock_user)
{
    BreakEnroll *enroll;
    if (ring == NULL || clock == NULL) return NULL;
    if (max_codes == 0u || max_codes > BREAK_ENROLL_MAX_CODES) return NULL;
    enroll = (BreakEnroll *)calloc(1u, sizeof(*enroll));
    if (enroll == NULL) return NULL;
    enroll->slots = (BreakEnrollSlot *)calloc(max_codes, sizeof(*enroll->slots));
    if (enroll->slots == NULL) {
        free(enroll);
        return NULL;
    }
    enroll->ring = ring;
    enroll->clock = clock;
    enroll->clock_user = clock_user;
    enroll->capacity = max_codes;
    return enroll;
}

void break_enroll_destroy(BreakEnroll *enroll)
{
    if (enroll == NULL) return;
    enroll_wipe(enroll->slots, (usize)enroll->capacity * sizeof(*enroll->slots));
    free(enroll->slots);
    if (enroll->redeemed_hashes != NULL) {
        enroll_wipe(enroll->redeemed_hashes, enroll->redeemed_capacity * 32u);
        free(enroll->redeemed_hashes);
    }
    free(enroll);
}

bool break_enroll_add_code(BreakEnroll *enroll, const u8 code[16], u64 expires_ms)
{
    BreakEnrollSlot *slot;
    u8 hash[32];
    bool added = false;
    if (enroll == NULL || code == NULL) return false;
    if (enroll->count >= enroll->capacity) return false;
    if (break_crypto_sha256(code, 16u, hash) && enroll_find(enroll, hash) == enroll->count) {
        slot = &enroll->slots[enroll->count];
        slot->occupied = 1u;
        slot->redeemed = enroll_was_redeemed(enroll, hash) ? 1u : 0u;
        slot->issued_valid = 0u;
        memcpy(slot->hash, hash, 32u);
        slot->expires_ms = expires_ms;
        enroll->count++;
        added = true;
    }
    enroll_wipe(hash, sizeof(hash));
    return added;
}

static int enroll_hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decodes exactly 2 * out_len hex characters. */
static bool enroll_hex_decode(const char *hex, u8 *out, usize out_len)
{
    usize i;
    for (i = 0u; i < out_len; i++) {
        int hi = enroll_hex_nibble(hex[2u * i]);
        int lo = enroll_hex_nibble(hex[2u * i + 1u]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (u8)((hi << 4) | lo);
    }
    return true;
}

/* Parses len (>= 1) decimal digits into a u64; false on any other
 * character or overflow. */
static bool enroll_parse_u64(const char *text, usize len, u64 *out)
{
    u64 value = 0u;
    usize i;
    if (len == 0u) return false;
    for (i = 0u; i < len; i++) {
        u64 digit;
        if (text[i] < '0' || text[i] > '9') return false;
        digit = (u64)(text[i] - '0');
        if (value > (UINT64_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    *out = value;
    return true;
}

/* Parses every line of text into slots (room for capacity); *out_count is
 * the number of codes parsed. Nothing is applied here. */
static bool enroll_parse(const char *text, usize len, BreakEnrollSlot *slots, u32 capacity,
                         u32 *out_count)
{
    bool ok = true;
    u8 code[16];
    u8 hash[32];
    u32 n = 0u;
    usize pos = 0u;
    while (pos < len) {
        usize end = pos;
        usize line_len;
        const char *line = text + pos;
        u64 expires_ms;
        u32 k;
        while (end < len && text[end] != '\n') end++;
        line_len = end - pos;
        pos = end + 1u;
        if (line_len > 0u && line[line_len - 1u] == '\r') line_len--;
        if (line_len == 0u || line[0] == '#') continue;
        if (line_len < 32u + 1u + 1u || line[32] != ' ' ||
            !enroll_hex_decode(line, code, 16u) ||
            !enroll_parse_u64(line + 33, line_len - 33u, &expires_ms) ||
            !break_crypto_sha256(code, 16u, hash)) {
            ok = false;
            break;
        }
        for (k = 0u; k < n; k++) {
            if (memcmp(slots[k].hash, hash, 32u) == 0) break;
        }
        if (k < n || n == capacity) {
            ok = false;
            break;
        }
        slots[n].occupied = 1u;
        memcpy(slots[n].hash, hash, 32u);
        slots[n].expires_ms = expires_ms;
        n++;
    }
    enroll_wipe(code, sizeof(code));
    enroll_wipe(hash, sizeof(hash));
    *out_count = n;
    return ok;
}

static bool enroll_load_text(BreakEnroll *enroll, const char *text, usize len)
{
    BreakEnrollSlot *scratch;
    usize bytes = (usize)enroll->capacity * sizeof(*scratch);
    u32 n = 0u;
    u32 i;
    bool ok;
    scratch = (BreakEnrollSlot *)calloc(enroll->capacity, sizeof(*scratch));
    if (scratch == NULL) return false;
    ok = enroll_parse(text, len, scratch, enroll->capacity, &n);
    if (ok) {
        for (i = 0u; i < n; i++) {
            scratch[i].redeemed = enroll_was_redeemed(enroll, scratch[i].hash) ? 1u : 0u;
        }
        enroll_wipe(enroll->slots, bytes);
        memcpy(enroll->slots, scratch, bytes);
        enroll->count = n;
    }
    enroll_wipe(scratch, bytes);
    free(scratch);
    return ok;
}

bool break_enroll_load_codes_file(BreakEnroll *enroll, const char *path)
{
    bool ok = false;
    char *buf;
    usize n;
    bool read_failed;
    FILE *f;
    if (enroll == NULL || path == NULL) return false;
    f = fopen(path, "rb");
    if (f == NULL) return false;
    /* unbuffered: no stdio heap buffer is left holding the code bytes */
    if (setvbuf(f, NULL, _IONBF, 0) != 0) {
        fclose(f);
        return false;
    }
    buf = (char *)malloc(ENROLL_MAX_FILE_BYTES + 1u);
    if (buf == NULL) {
        fclose(f);
        return false;
    }
    n = fread(buf, 1u, ENROLL_MAX_FILE_BYTES + 1u, f);
    read_failed = ferror(f) != 0;
    fclose(f);
    if (!read_failed && n <= ENROLL_MAX_FILE_BYTES) ok = enroll_load_text(enroll, buf, n);
    enroll_wipe(buf, n);
    free(buf);
    return ok;
}

/* Fills key_id with random bytes no key in the ring already uses. */
static bool enroll_fresh_key_id(BreakKeyring *ring, u8 key_id[8])
{
    u8 existing_psk[32];
    bool fresh = false;
    u32 attempt;
    for (attempt = 0u; attempt < ENROLL_KEY_ID_ATTEMPTS && !fresh; attempt++) {
        if (!break_crypto_random(key_id, 8u)) break;
        fresh = !break_keyring_resolve(ring, key_id, existing_psk);
    }
    enroll_wipe(existing_psk, sizeof(existing_psk));
    return fresh;
}

static void enroll_zero_outputs(u8 out_key_id[8], u8 out_psk[32])
{
    if (out_key_id != NULL) enroll_wipe(out_key_id, 8u);
    if (out_psk != NULL) enroll_wipe(out_psk, 32u);
}

bool break_enroll_set_persistence(BreakEnroll *enroll, BreakEnrollAppendFn append,
                                  BreakEnrollRollbackFn rollback, void *user)
{
    if (enroll == NULL || enroll->stats.redeemed != 0u ||
        (append == NULL) != (rollback == NULL)) {
        return false;
    }
    enroll->append = append;
    enroll->rollback = rollback;
    enroll->persistence_user = user;
    return true;
}

BreakEnrollResult break_enroll_redeem(BreakEnroll *enroll, const u8 code[16],
                                      u8 out_key_id[8], u8 out_psk[32])
{
    BreakEnrollResult result = BREAK_ENROLL_REJECTED;
    BreakEnrollSlot *slot;
    u8 hash[32];
    u8 key_id[8];
    u8 psk[32];
    u32 index = 0u;
    u64 now_ms;
    if (enroll == NULL || code == NULL || out_key_id == NULL || out_psk == NULL) {
        enroll_zero_outputs(out_key_id, out_psk);
        return BREAK_ENROLL_REJECTED;
    }
    if (!break_crypto_sha256(code, 16u, hash)) {
        enroll->stats.ring_full++;
        enroll_wipe(hash, sizeof(hash));
        enroll_zero_outputs(out_key_id, out_psk);
        return BREAK_ENROLL_FULL;
    }
    now_ms = enroll->clock(enroll->clock_user);
    if (!enroll_match(enroll, hash, &index)) {
        enroll->stats.unknown++;
    } else if (enroll->slots[index].redeemed != 0u) {
        enroll->stats.reused++;
    } else if (now_ms >= enroll->slots[index].expires_ms) {
        enroll->stats.expired++;
    } else if (!enroll_reserve_redeemed(enroll) ||
               !enroll_fresh_key_id(enroll->ring, key_id) ||
               !break_crypto_random(psk, 32u) ||
               !break_keyring_add(enroll->ring, key_id, psk)) {
        enroll->stats.ring_full++;
        result = BREAK_ENROLL_FULL;
    } else {
        BreakEnrollPersistResult persisted = BREAK_ENROLL_PERSIST_OK;
        slot = &enroll->slots[index];
        if (enroll->append != NULL) {
            persisted = enroll->append(enroll->persistence_user, key_id, psk);
        }
        if (persisted == BREAK_ENROLL_PERSIST_FAILED_ROLLED_BACK) {
            (void)break_keyring_remove(enroll->ring, key_id);
            enroll->stats.ring_full++;
            result = BREAK_ENROLL_FULL;
        } else {
            slot->redeemed = 1u;
            slot->issued_valid = 1u;
            memcpy(slot->issued_key_id, key_id, 8u);
            memcpy(enroll->redeemed_hashes[enroll->redeemed_count++], hash, 32u);
            enroll->stats.redeemed++;
            if (persisted == BREAK_ENROLL_PERSIST_FAILED_UNKNOWN) {
                enroll->stats.persistence_unknown++;
                result = BREAK_ENROLL_PERSISTENCE_UNKNOWN;
            } else {
                memcpy(out_key_id, key_id, 8u);
                memcpy(out_psk, psk, 32u);
                result = BREAK_ENROLL_OK;
            }
        }
    }
    enroll_wipe(hash, sizeof(hash));
    enroll_wipe(key_id, sizeof(key_id));
    enroll_wipe(psk, sizeof(psk));
    if (result != BREAK_ENROLL_OK) enroll_zero_outputs(out_key_id, out_psk);
    return result;
}

bool break_enroll_cancel(BreakEnroll *enroll, const u8 code[16], const u8 key_id[8])
{
    BreakEnrollSlot *slot;
    u8 hash[32];
    u8 issued_psk[32];
    u8 diff = 0u;
    u32 index = 0u;
    usize i;
    bool issued_present = false;
    bool cancelled = false;
    if (enroll == NULL || code == NULL || key_id == NULL) return false;
    if (!break_crypto_sha256(code, 16u, hash)) {
        enroll_wipe(hash, sizeof(hash));
        return false;
    }
    if (enroll_match(enroll, hash, &index) && enroll->slots[index].redeemed != 0u &&
        enroll->slots[index].issued_valid != 0u) {
        slot = &enroll->slots[index];
        for (i = 0u; i < 8u; i++) diff |= (u8)(slot->issued_key_id[i] ^ key_id[i]);
        if (diff == 0u) issued_present = break_keyring_resolve(enroll->ring, key_id, issued_psk);
        enroll_wipe(issued_psk, sizeof(issued_psk));
        if (diff == 0u && issued_present &&
            (enroll->rollback == NULL ||
             enroll->rollback(enroll->persistence_user, key_id) == BREAK_ENROLL_PERSIST_OK) &&
            break_keyring_remove(enroll->ring, key_id)) {
            for (i = 0u; i < enroll->redeemed_count; i++) {
                if (memcmp(enroll->redeemed_hashes[i], hash, 32u) == 0) {
                    enroll->redeemed_count--;
                    memcpy(enroll->redeemed_hashes[i],
                           enroll->redeemed_hashes[enroll->redeemed_count], 32u);
                    enroll_wipe(enroll->redeemed_hashes[enroll->redeemed_count], 32u);
                    break;
                }
            }
            slot->redeemed = 0u;
            slot->issued_valid = 0u;
            enroll_wipe(slot->issued_key_id, sizeof(slot->issued_key_id));
            cancelled = true;
        }
    }
    enroll_wipe(hash, sizeof(hash));
    return cancelled;
}

void break_enroll_stats(const BreakEnroll *enroll, BreakEnrollStats *out)
{
    if (out == NULL) return;
    if (enroll == NULL) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = enroll->stats;
}

u32 break_enroll_code_count(const BreakEnroll *enroll)
{
    u32 unused = 0u;
    u32 i;
    if (enroll == NULL) return 0u;
    for (i = 0u; i < enroll->count; i++) {
        if (enroll->slots[i].redeemed == 0u) unused++;
    }
    return unused;
}
