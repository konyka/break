/* One-time device enrollment codes: add, redeem into a keyring, reuse,
 * expiry, full ring and all-or-nothing codes-file reloads. */
#include "test_framework.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <network/break_enroll.h>
#include <network/break_keyring.h>

typedef struct TestClock {
    u64 now_ms;
    u32 calls;
} TestClock;

static u64 test_clock_ms(void *user)
{
    TestClock *clock = (TestClock *)user;
    clock->calls++;
    return clock->now_ms;
}

typedef struct TestCode {
    u8 bytes[16];
} TestCode;

static TestCode test_code(u32 seed)
{
    TestCode c;
    u32 i;
    for (i = 0u; i < 16u; i++) c.bytes[i] = (u8)(seed * 31u + i * 7u + 3u);
    c.bytes[0] = (u8)(seed & 0xffu);
    c.bytes[1] = (u8)((seed >> 8) & 0xffu);
    return c;
}

/* "<32 hex code>" without a terminator into out (32 bytes). */
static void test_code_hex(const TestCode *c, char out[33], bool upper)
{
    u32 i;
    for (i = 0u; i < 16u; i++) snprintf(out + 2u * i, 3u, upper ? "%02X" : "%02x", c->bytes[i]);
}

static const char *test_file_path(char *buf, size_t cap, const char *name)
{
    snprintf(buf, cap, "break_enroll_%s_%d.txt", name, (int)TEST_GETPID());
    return buf;
}

static bool write_file(const char *path, const char *text, size_t len)
{
    FILE *f = fopen(path, "wb");
    size_t n;
    if (f == NULL) return false;
    n = fwrite(text, 1u, len, f);
    return fclose(f) == 0 && n == len;
}

/* Writes text to a fresh file, loads it and removes the file. */
static bool load_via_file(BreakEnroll *enroll, const char *name, const char *text,
                          bool *written)
{
    char path[128];
    bool loaded;
    test_file_path(path, sizeof(path), name);
    *written = write_file(path, text, strlen(text));
    loaded = break_enroll_load_codes_file(enroll, path);
    remove(path);
    return loaded;
}

static bool all_zero(const u8 *p, usize n)
{
    usize i;
    for (i = 0u; i < n; i++) {
        if (p[i] != 0u) return false;
    }
    return true;
}

static bool ring_holds(BreakKeyring *ring, const u8 key_id[8], const u8 psk[32])
{
    u8 out[32];
    if (!break_keyring_resolve(ring, key_id, out)) return false;
    return memcmp(out, psk, 32u) == 0;
}

static BreakEnrollResult redeem(BreakEnroll *enroll, const TestCode *c)
{
    u8 key_id[8];
    u8 psk[32];
    return break_enroll_redeem(enroll, c->bytes, key_id, psk);
}

TEST(enroll_create_checks_arguments)
{
    TestClock clock = {0u, 0u};
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *null_ring;
    BreakEnroll *null_clock;
    BreakEnroll *zero;
    BreakEnroll *over;
    BreakEnroll *one;
    BreakEnroll *max;
    ASSERT_NOT_NULL(ring);
    null_ring = break_enroll_create(NULL, 4u, test_clock_ms, &clock);
    null_clock = break_enroll_create(ring, 4u, NULL, &clock);
    zero = break_enroll_create(ring, 0u, test_clock_ms, &clock);
    over = break_enroll_create(ring, BREAK_ENROLL_MAX_CODES + 1u, test_clock_ms, &clock);
    one = break_enroll_create(ring, 1u, test_clock_ms, &clock);
    max = break_enroll_create(ring, BREAK_ENROLL_MAX_CODES, test_clock_ms, NULL);
    break_enroll_destroy(null_ring);
    break_enroll_destroy(null_clock);
    break_enroll_destroy(zero);
    break_enroll_destroy(over);
    break_enroll_destroy(one);
    break_enroll_destroy(max);
    break_enroll_destroy(NULL);
    break_keyring_destroy(ring);
    ASSERT_TRUE(null_ring == NULL);
    ASSERT_TRUE(null_clock == NULL);
    ASSERT_TRUE(zero == NULL);
    ASSERT_TRUE(over == NULL);
    ASSERT_TRUE(one != NULL);
    ASSERT_TRUE(max != NULL);
    ASSERT_EQ(BREAK_ENROLL_MAX_CODES, 1024u);
}

TEST(enroll_add_refuses_null_duplicate_and_full)
{
    TestClock clock = {0u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    TestCode c = test_code(3u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 2u, test_clock_ms, &clock);
    bool add_a, dup_a, add_b, add_c, null_enroll, null_code;
    u32 count, count_null;
    if (ring == NULL || enroll == NULL) {
        break_enroll_destroy(enroll);
        break_keyring_destroy(ring);
        ASSERT_TRUE(false);
    }
    add_a = break_enroll_add_code(enroll, a.bytes, 100u);
    dup_a = break_enroll_add_code(enroll, a.bytes, 200u);
    add_b = break_enroll_add_code(enroll, b.bytes, 100u);
    add_c = break_enroll_add_code(enroll, c.bytes, 100u);
    null_enroll = break_enroll_add_code(NULL, c.bytes, 100u);
    null_code = break_enroll_add_code(enroll, NULL, 100u);
    count = break_enroll_code_count(enroll);
    count_null = break_enroll_code_count(NULL);
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(add_a);
    ASSERT_FALSE(dup_a);
    ASSERT_TRUE(add_b);
    ASSERT_FALSE(add_c);
    ASSERT_FALSE(null_enroll);
    ASSERT_FALSE(null_code);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(count_null, 0u);
}

TEST(enroll_redeem_issues_a_key_the_ring_resolves)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    BreakEnrollStats null_stats;
    u8 key_id[8];
    u8 psk[32];
    BreakEnrollResult result;
    bool added, held;
    u32 ring_count, codes_before, codes_after;
    if (ring == NULL || enroll == NULL) {
        break_enroll_destroy(enroll);
        break_keyring_destroy(ring);
        ASSERT_TRUE(false);
    }
    memset(&stats, 0xff, sizeof(stats));
    memset(&null_stats, 0xff, sizeof(null_stats));
    added = break_enroll_add_code(enroll, a.bytes, 1000u);
    codes_before = break_enroll_code_count(enroll);
    result = break_enroll_redeem(enroll, a.bytes, key_id, psk);
    held = ring_holds(ring, key_id, psk);
    ring_count = break_keyring_count(ring);
    codes_after = break_enroll_code_count(enroll);
    break_enroll_stats(enroll, &stats);
    break_enroll_stats(NULL, &null_stats);
    break_enroll_stats(enroll, NULL);
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(added);
    ASSERT_EQ(codes_before, 1u);
    ASSERT_EQ(result, BREAK_ENROLL_OK);
    ASSERT_TRUE(held);
    ASSERT_FALSE(all_zero(psk, 32u));
    ASSERT_EQ(ring_count, 1u);
    ASSERT_EQ(codes_after, 0u);
    ASSERT_EQ(stats.redeemed, 1u);
    ASSERT_EQ(stats.unknown, 0u);
    ASSERT_EQ(stats.reused, 0u);
    ASSERT_EQ(stats.expired, 0u);
    ASSERT_EQ(stats.ring_full, 0u);
    ASSERT_TRUE(all_zero((const u8 *)&null_stats, sizeof(null_stats)));
}

TEST(enroll_two_codes_issue_distinct_keys)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    u8 id_a[8] = {0}, psk_a[32] = {0}, id_b[8] = {0}, psk_b[32] = {0};
    BreakEnrollResult ra = BREAK_ENROLL_REJECTED, rb = BREAK_ENROLL_REJECTED;
    bool held_a = false, held_b = false;
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 1000u) &&
        break_enroll_add_code(enroll, b.bytes, 1000u)) {
        ra = break_enroll_redeem(enroll, a.bytes, id_a, psk_a);
        rb = break_enroll_redeem(enroll, b.bytes, id_b, psk_b);
        held_a = ring_holds(ring, id_a, psk_a);
        held_b = ring_holds(ring, id_b, psk_b);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(ra, BREAK_ENROLL_OK);
    ASSERT_EQ(rb, BREAK_ENROLL_OK);
    ASSERT_TRUE(held_a);
    ASSERT_TRUE(held_b);
    ASSERT_TRUE(memcmp(id_a, id_b, 8u) != 0);
    ASSERT_TRUE(memcmp(psk_a, psk_b, 32u) != 0);
}

TEST(enroll_second_redeem_is_rejected_as_reused)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    BreakEnrollResult first = BREAK_ENROLL_REJECTED, second = BREAK_ENROLL_OK;
    u32 ring_count = 0u;
    memset(&stats, 0, sizeof(stats));
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 1000u)) {
        first = redeem(enroll, &a);
        second = redeem(enroll, &a);
        ring_count = break_keyring_count(ring);
        break_enroll_stats(enroll, &stats);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_EQ(second, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(ring_count, 1u);
    ASSERT_EQ(stats.redeemed, 1u);
    ASSERT_EQ(stats.reused, 1u);
    ASSERT_EQ(stats.unknown, 0u);
    ASSERT_EQ(stats.expired, 0u);
}

TEST(enroll_unknown_code_is_rejected)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode other = test_code(9u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    BreakEnrollResult empty_table = BREAK_ENROLL_OK, miss = BREAK_ENROLL_OK;
    u32 ring_count = 1u, codes = 0u;
    memset(&stats, 0, sizeof(stats));
    if (ring != NULL && enroll != NULL) {
        empty_table = redeem(enroll, &other);
        if (break_enroll_add_code(enroll, a.bytes, 1000u)) miss = redeem(enroll, &other);
        ring_count = break_keyring_count(ring);
        codes = break_enroll_code_count(enroll);
        break_enroll_stats(enroll, &stats);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(empty_table, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(miss, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(ring_count, 0u);
    ASSERT_EQ(codes, 1u);
    ASSERT_EQ(stats.unknown, 2u);
    ASSERT_EQ(stats.redeemed, 0u);
}

TEST(enroll_expiry_boundary_uses_the_injected_clock)
{
    TestClock clock = {0u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    BreakEnrollResult before = BREAK_ENROLL_REJECTED, at = BREAK_ENROLL_OK,
                      after = BREAK_ENROLL_OK;
    u32 calls = 0u, codes = 0u;
    memset(&stats, 0, sizeof(stats));
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 5000u) &&
        break_enroll_add_code(enroll, b.bytes, 5000u)) {
        clock.now_ms = 4999u;
        before = redeem(enroll, &a);
        clock.now_ms = 5000u;
        at = redeem(enroll, &b);
        clock.now_ms = 9000u;
        after = redeem(enroll, &b);
        calls = clock.calls;
        codes = break_enroll_code_count(enroll);
        break_enroll_stats(enroll, &stats);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(before, BREAK_ENROLL_OK);
    ASSERT_EQ(at, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(after, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(calls >= 3u);
    ASSERT_EQ(codes, 1u);
    ASSERT_EQ(stats.redeemed, 1u);
    ASSERT_EQ(stats.expired, 2u);
    ASSERT_EQ(stats.reused, 0u);
}

TEST(enroll_full_ring_keeps_the_code_unused)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    u8 held_id[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    u8 held_psk[32];
    u8 key_id[8];
    u8 psk[32];
    BreakKeyring *ring = break_keyring_create(1u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    BreakEnrollResult full = BREAK_ENROLL_OK, later = BREAK_ENROLL_REJECTED;
    u32 codes_after_full = 0u, codes_after_ok = 1u;
    bool zeroed = false, held = false;
    memset(held_psk, 0x5a, sizeof(held_psk));
    memset(&stats, 0, sizeof(stats));
    if (ring != NULL && enroll != NULL && break_keyring_add(ring, held_id, held_psk) &&
        break_enroll_add_code(enroll, a.bytes, 1000u)) {
        memset(key_id, 0xaa, sizeof(key_id));
        memset(psk, 0xaa, sizeof(psk));
        full = break_enroll_redeem(enroll, a.bytes, key_id, psk);
        zeroed = all_zero(key_id, 8u) && all_zero(psk, 32u);
        codes_after_full = break_enroll_code_count(enroll);
        if (break_keyring_remove(ring, held_id)) {
            later = break_enroll_redeem(enroll, a.bytes, key_id, psk);
            held = ring_holds(ring, key_id, psk);
        }
        codes_after_ok = break_enroll_code_count(enroll);
        break_enroll_stats(enroll, &stats);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(full, BREAK_ENROLL_FULL);
    ASSERT_TRUE(zeroed);
    ASSERT_EQ(codes_after_full, 1u);
    ASSERT_EQ(later, BREAK_ENROLL_OK);
    ASSERT_TRUE(held);
    ASSERT_EQ(codes_after_ok, 0u);
    ASSERT_EQ(stats.ring_full, 1u);
    ASSERT_EQ(stats.redeemed, 1u);
    ASSERT_EQ(stats.reused, 0u);
}

/* Redeems code into outputs prefilled with 0xaa; true when both are zero. */
static bool rejected_with_zero_outputs(BreakEnroll *enroll, const u8 *code,
                                       BreakEnrollResult *result)
{
    u8 key_id[8];
    u8 psk[32];
    memset(key_id, 0xaa, sizeof(key_id));
    memset(psk, 0xaa, sizeof(psk));
    *result = break_enroll_redeem(enroll, code, key_id, psk);
    return all_zero(key_id, 8u) && all_zero(psk, 32u);
}

TEST(enroll_outputs_are_zeroed_on_reject)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    TestCode unknown = test_code(3u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult r_unknown = BREAK_ENROLL_OK, r_reused = BREAK_ENROLL_OK,
                      r_expired = BREAK_ENROLL_OK, r_null = BREAK_ENROLL_OK,
                      r_first = BREAK_ENROLL_REJECTED;
    bool z_unknown = false, z_reused = false, z_expired = false, z_null = false;
    BreakEnrollStats before, after;
    u8 key_id[8];
    u8 psk[32];
    BreakEnrollResult r_null_id = BREAK_ENROLL_OK, r_null_psk = BREAK_ENROLL_OK,
                      r_null_enroll = BREAK_ENROLL_OK;
    u32 codes_after = 0u;
    memset(&before, 0xff, sizeof(before));
    memset(&after, 0, sizeof(after));
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 1000u) &&
        break_enroll_add_code(enroll, b.bytes, 5u)) {
        z_unknown = rejected_with_zero_outputs(enroll, unknown.bytes, &r_unknown);
        r_first = redeem(enroll, &a);
        z_reused = rejected_with_zero_outputs(enroll, a.bytes, &r_reused);
        z_expired = rejected_with_zero_outputs(enroll, b.bytes, &r_expired);
        break_enroll_stats(enroll, &before);
        z_null = rejected_with_zero_outputs(enroll, NULL, &r_null);
        r_null_id = break_enroll_redeem(enroll, b.bytes, NULL, psk);
        r_null_psk = break_enroll_redeem(enroll, b.bytes, key_id, NULL);
        r_null_enroll = break_enroll_redeem(NULL, b.bytes, key_id, psk);
        break_enroll_stats(enroll, &after);
        codes_after = break_enroll_code_count(enroll);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(r_unknown, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(z_unknown);
    ASSERT_EQ(r_first, BREAK_ENROLL_OK);
    ASSERT_EQ(r_reused, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(z_reused);
    ASSERT_EQ(r_expired, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(z_expired);
    ASSERT_EQ(r_null, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(z_null);
    ASSERT_EQ(r_null_id, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(r_null_psk, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(r_null_enroll, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(memcmp(&before, &after, sizeof(before)) == 0);
    ASSERT_EQ(after.unknown, 1u);
    ASSERT_EQ(after.reused, 1u);
    ASSERT_EQ(after.expired, 1u);
    ASSERT_EQ(after.redeemed, 1u);
    ASSERT_EQ(after.ring_full, 0u);
    ASSERT_EQ(codes_after, 1u);
}

TEST(enroll_codes_file_accepts_comments_blank_lines_and_crlf)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    TestCode c = test_code(3u);
    TestCode stale = test_code(4u);
    char ha[33] = {0}, hb[33] = {0}, hc[33] = {0};
    char text[512];
    BreakKeyring *ring = break_keyring_create(8u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult ra = BREAK_ENROLL_REJECTED, rc = BREAK_ENROLL_REJECTED, r_stale = BREAK_ENROLL_OK,
                      r_max = BREAK_ENROLL_REJECTED;
    bool written = false, loaded = false;
    u32 codes = 0u;
    test_code_hex(&a, ha, false);
    test_code_hex(&b, hb, true);
    test_code_hex(&c, hc, false);
    snprintf(text, sizeof(text),
             "# enrollment codes\n"
             "\n"
             "%s 1000\r\n"
             "#%s 1000\n"
             "\r\n"
             "%s 18446744073709551615\n"
             "%s 20",
             ha, hc, hb, hc);
    if (ring != NULL && enroll != NULL &&
        break_enroll_add_code(enroll, stale.bytes, 1000u)) {
        loaded = load_via_file(enroll, "comments", text, &written);
        codes = break_enroll_code_count(enroll);
        ra = redeem(enroll, &a);
        r_max = redeem(enroll, &b);
        clock.now_ms = 19u;
        rc = redeem(enroll, &c);
        r_stale = redeem(enroll, &stale);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(written);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(codes, 3u);
    ASSERT_EQ(ra, BREAK_ENROLL_OK);
    ASSERT_EQ(r_max, BREAK_ENROLL_OK);
    ASSERT_EQ(rc, BREAK_ENROLL_OK);
    ASSERT_EQ(r_stale, BREAK_ENROLL_REJECTED);
}

TEST(enroll_codes_file_rejects_each_malformed_shape_and_keeps_the_table)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode kept = test_code(2u);
    char ha[33] = {0};
    char bad[33] = {0};
    char text[512];
    const char *shapes[] = {
        "%s",                          /* no expiry */
        "%s ",                         /* empty expiry */
        "%s  1000",                    /* two spaces */
        "%s\t1000",                    /* tab separator */
        "%s 1000 ",                    /* trailing space */
        "%s 10a0",                     /* non-digit expiry */
        "%s -1",                       /* sign */
        "%s 18446744073709551616",     /* u64 overflow */
        "%s 1000\n%s 2000",            /* duplicate code */
        " %s 1000",                    /* leading space */
    };
    BreakKeyring *ring = break_keyring_create(8u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    u32 i;
    u32 accepted = 0u;
    u32 unwritten = 0u;
    bool short_hex = true, long_hex = true, bad_hex = true, unreadable = true,
         null_path = true, null_enroll = true;
    BreakEnrollResult r_new = BREAK_ENROLL_OK, r_kept = BREAK_ENROLL_REJECTED;
    u32 codes = 0u;
    bool written = false;
    test_code_hex(&a, ha, false);
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, kept.bytes, 1000u)) {
        for (i = 0u; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
            snprintf(text, sizeof(text), shapes[i], ha, ha);
            if (load_via_file(enroll, "malformed", text, &written)) accepted++;
            if (!written) unwritten++;
        }
        snprintf(text, sizeof(text), "%.31s 1000\n", ha);
        short_hex = load_via_file(enroll, "short", text, &written);
        snprintf(text, sizeof(text), "%s0 1000\n", ha);
        long_hex = load_via_file(enroll, "long", text, &written);
        memcpy(bad, ha, 32u);
        bad[7] = 'g';
        snprintf(text, sizeof(text), "%s 1000\n%s 1000\n", ha, bad);
        bad_hex = load_via_file(enroll, "badhex", text, &written);
        unreadable = break_enroll_load_codes_file(enroll, "break_enroll_no_such_file.txt");
        null_path = break_enroll_load_codes_file(enroll, NULL);
        null_enroll = break_enroll_load_codes_file(NULL, "x");
        codes = break_enroll_code_count(enroll);
        r_new = redeem(enroll, &a);
        r_kept = redeem(enroll, &kept);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(unwritten, 0u);
    ASSERT_EQ(accepted, 0u);
    ASSERT_FALSE(short_hex);
    ASSERT_FALSE(long_hex);
    ASSERT_FALSE(bad_hex);
    ASSERT_FALSE(unreadable);
    ASSERT_FALSE(null_path);
    ASSERT_FALSE(null_enroll);
    ASSERT_EQ(codes, 1u);
    ASSERT_EQ(r_new, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(r_kept, BREAK_ENROLL_OK);
}

/* n code lines "<hex> 1000\n" for seeds 1..n; caller frees. */
static char *codes_text(u32 n)
{
    char *text = (char *)malloc((size_t)n * 40u + 1u);
    char *p = text;
    u32 i;
    if (text == NULL) return NULL;
    for (i = 1u; i <= n; i++) {
        TestCode c = test_code(i);
        test_code_hex(&c, p, false);
        memcpy(p + 32, " 1000\n", 6u);
        p += 38;
    }
    *p = '\0';
    return text;
}

TEST(enroll_codes_file_rejects_more_codes_than_the_table_holds)
{
    TestClock clock = {10u, 0u};
    BreakKeyring *ring = break_keyring_create(8u);
    BreakEnroll *big = break_enroll_create(ring, BREAK_ENROLL_MAX_CODES, test_clock_ms, &clock);
    BreakEnroll *small = break_enroll_create(ring, 2u, test_clock_ms, &clock);
    char *max_text = codes_text(BREAK_ENROLL_MAX_CODES);
    char *over_text = codes_text(BREAK_ENROLL_MAX_CODES + 1u);
    char *three = codes_text(3u);
    char *two = codes_text(2u);
    bool w1 = false, w2 = false, w3 = false, w4 = false;
    bool max_ok = false, over_ok = true, three_ok = true, two_ok = false;
    u32 big_codes = 0u, small_codes = 0u;
    if (ring != NULL && big != NULL && small != NULL && max_text != NULL &&
        over_text != NULL && three != NULL && two != NULL) {
        max_ok = load_via_file(big, "max", max_text, &w1);
        over_ok = load_via_file(big, "over", over_text, &w2);
        big_codes = break_enroll_code_count(big);
        three_ok = load_via_file(small, "three", three, &w3);
        two_ok = load_via_file(small, "two", two, &w4);
        small_codes = break_enroll_code_count(small);
    }
    free(max_text);
    free(over_text);
    free(three);
    free(two);
    break_enroll_destroy(big);
    break_enroll_destroy(small);
    break_keyring_destroy(ring);
    ASSERT_TRUE(w1 && w2 && w3 && w4);
    ASSERT_TRUE(max_ok);
    ASSERT_FALSE(over_ok);
    ASSERT_EQ(big_codes, BREAK_ENROLL_MAX_CODES);
    ASSERT_FALSE(three_ok);
    ASSERT_TRUE(two_ok);
    ASSERT_EQ(small_codes, 2u);
}

TEST(enroll_codes_file_rejects_an_oversized_file)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    const size_t limit = 256u * 1024u;
    char *at_limit = (char *)malloc(limit + 2u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    bool w1 = false, w2 = false, at_ok = false, over_ok = true;
    u32 codes_at = 0u, codes_over = 0u;
    if (at_limit != NULL && ring != NULL && enroll != NULL) {
        memset(at_limit, '#', limit);
        at_limit[limit - 1u] = '\n';
        test_code_hex(&a, at_limit, false);
        memcpy(at_limit + 32, " 1000\n", 6u);
        at_limit[limit] = '\0';
        at_ok = load_via_file(enroll, "at_limit", at_limit, &w1);
        codes_at = break_enroll_code_count(enroll);
        at_limit[limit] = '\n';
        at_limit[limit + 1u] = '\0';
        over_ok = load_via_file(enroll, "over_limit", at_limit, &w2);
        codes_over = break_enroll_code_count(enroll);
    }
    free(at_limit);
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(w1 && w2);
    ASSERT_TRUE(at_ok);
    ASSERT_EQ(codes_at, 1u);
    ASSERT_FALSE(over_ok);
    ASSERT_EQ(codes_over, 1u);
}

TEST(enroll_redeemed_state_survives_reload_past_list_growth)
{
    TestClock clock = {10u, 0u};
    const u32 n = 40u;
    const u32 probes[] = {1u, 16u, 17u, 40u};
    BreakKeyring *ring = break_keyring_create(64u);
    BreakEnroll *enroll = break_enroll_create(ring, 64u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    char *text = codes_text(n);
    bool w1 = false, w2 = false, l1 = false, l2 = false;
    u32 ok = 0u, rejected = 0u, codes_before = 0u, codes_after = 99u, i;
    memset(&stats, 0, sizeof(stats));
    if (ring != NULL && enroll != NULL && text != NULL) {
        l1 = load_via_file(enroll, "growth1", text, &w1);
        codes_before = break_enroll_code_count(enroll);
        for (i = 1u; i <= n; i++) {
            TestCode c = test_code(i);
            if (redeem(enroll, &c) == BREAK_ENROLL_OK) ok++;
        }
        l2 = load_via_file(enroll, "growth2", text, &w2);
        codes_after = break_enroll_code_count(enroll);
        for (i = 0u; i < sizeof(probes) / sizeof(probes[0]); i++) {
            TestCode c = test_code(probes[i]);
            if (redeem(enroll, &c) == BREAK_ENROLL_REJECTED) rejected++;
        }
        break_enroll_stats(enroll, &stats);
    }
    free(text);
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(w1 && w2);
    ASSERT_TRUE(l1 && l2);
    ASSERT_EQ(codes_before, n);
    ASSERT_EQ(ok, n);
    ASSERT_EQ(codes_after, 0u);
    ASSERT_EQ(rejected, 4u);
    ASSERT_EQ(stats.redeemed, (u64)n);
    ASSERT_EQ(stats.reused, 4u);
    ASSERT_EQ(stats.unknown, 0u);
}

TEST(enroll_reload_replaces_the_table_and_keeps_redeemed_codes_redeemed)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    TestCode added = test_code(3u);
    char ha[33] = {0}, hb[33] = {0};
    char both[256], only_b[256], empty[] = "# none left\n";
    BreakKeyring *ring = break_keyring_create(8u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    bool w = true, wi = false;
    bool l1 = false, l2 = false, l3 = false, l4 = false, l5 = false, add_ok = false;
    u32 c1 = 0u, c2 = 9u, c3 = 9u, c4 = 9u, c5 = 9u;
    BreakEnrollResult r_a = BREAK_ENROLL_REJECTED, r_a_again = BREAK_ENROLL_OK,
                      r_a_back = BREAK_ENROLL_OK, r_added_gone = BREAK_ENROLL_OK,
                      r_b = BREAK_ENROLL_REJECTED, r_b_added = BREAK_ENROLL_OK;
    memset(&stats, 0, sizeof(stats));
    test_code_hex(&a, ha, false);
    test_code_hex(&b, hb, false);
    snprintf(both, sizeof(both), "%s 1000\n%s 1000\n", ha, hb);
    snprintf(only_b, sizeof(only_b), "%s 1000\n", hb);
    if (ring != NULL && enroll != NULL) {
        add_ok = break_enroll_add_code(enroll, added.bytes, 1000u);
        l1 = load_via_file(enroll, "both1", both, &wi);
        w = w && wi;
        c1 = break_enroll_code_count(enroll);
        r_added_gone = redeem(enroll, &added);
        r_a = redeem(enroll, &a);
        l2 = load_via_file(enroll, "both2", both, &wi);
        w = w && wi;
        c2 = break_enroll_code_count(enroll);
        r_a_again = redeem(enroll, &a);
        l3 = load_via_file(enroll, "only_b", only_b, &wi);
        w = w && wi;
        c3 = break_enroll_code_count(enroll);
        l4 = load_via_file(enroll, "both3", both, &wi);
        w = w && wi;
        c4 = break_enroll_code_count(enroll);
        r_a_back = redeem(enroll, &a);
        r_b = redeem(enroll, &b);
        l5 = load_via_file(enroll, "empty", empty, &wi);
        w = w && wi;
        c5 = break_enroll_code_count(enroll);
        r_b_added = break_enroll_add_code(enroll, b.bytes, 1000u) ? redeem(enroll, &b)
                                                                  : BREAK_ENROLL_FULL;
        break_enroll_stats(enroll, &stats);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(w);
    ASSERT_TRUE(add_ok);
    ASSERT_TRUE(l1 && l2 && l3 && l4 && l5);
    ASSERT_EQ(c1, 2u);
    ASSERT_EQ(r_added_gone, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(r_a, BREAK_ENROLL_OK);
    ASSERT_EQ(c2, 1u);
    ASSERT_EQ(r_a_again, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(c3, 1u);
    ASSERT_EQ(c4, 1u);
    ASSERT_EQ(r_a_back, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(r_b, BREAK_ENROLL_OK);
    ASSERT_EQ(c5, 0u);
    ASSERT_EQ(r_b_added, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(stats.redeemed, 2u);
    ASSERT_EQ(stats.reused, 3u);
    ASSERT_EQ(stats.unknown, 1u);
}

TEST(enroll_cancel_returns_the_code_and_removes_the_key)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestCode b = test_code(2u);
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollStats stats;
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    u8 other_id[8] = {0};
    u8 other_psk[32] = {0};
    u8 wrong_id[8];
    BreakEnrollResult first = BREAK_ENROLL_REJECTED;
    BreakEnrollResult again = BREAK_ENROLL_REJECTED;
    bool cancel_null = true, cancel_unredeemed = true, cancel_wrong_key = true;
    bool cancelled = false, cancel_twice = true;
    bool held_after_wrong = false, held_after_cancel = true, other_held = false;
    u32 ring_after = 99u, codes_after = 0u;
    memset(&stats, 0xff, sizeof(stats));
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 1000u) &&
        break_enroll_add_code(enroll, b.bytes, 1000u)) {
        cancel_unredeemed = break_enroll_cancel(enroll, a.bytes, key_id);
        first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
        (void)break_enroll_redeem(enroll, b.bytes, other_id, other_psk);
        memcpy(wrong_id, key_id, 8u);
        wrong_id[0] ^= 0x01u;
        cancel_null = break_enroll_cancel(NULL, a.bytes, key_id) ||
                      break_enroll_cancel(enroll, NULL, key_id) ||
                      break_enroll_cancel(enroll, a.bytes, NULL);
        cancel_wrong_key = break_enroll_cancel(enroll, a.bytes, wrong_id) ||
                           break_enroll_cancel(enroll, a.bytes, other_id);
        held_after_wrong = ring_holds(ring, key_id, psk);
        cancelled = break_enroll_cancel(enroll, a.bytes, key_id);
        held_after_cancel = ring_holds(ring, key_id, psk);
        other_held = ring_holds(ring, other_id, other_psk);
        ring_after = break_keyring_count(ring);
        codes_after = break_enroll_code_count(enroll);
        cancel_twice = break_enroll_cancel(enroll, a.bytes, key_id);
        break_enroll_stats(enroll, &stats);
        again = redeem(enroll, &a);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_FALSE(cancel_unredeemed);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_FALSE(cancel_null);
    ASSERT_FALSE(cancel_wrong_key);
    ASSERT_TRUE(held_after_wrong);
    ASSERT_TRUE(cancelled);
    ASSERT_FALSE(held_after_cancel);
    ASSERT_TRUE(other_held);
    ASSERT_EQ(ring_after, 1u);
    ASSERT_EQ(codes_after, 1u);
    ASSERT_FALSE(cancel_twice);
    ASSERT_EQ(stats.redeemed, 2u);
    ASSERT_EQ(again, BREAK_ENROLL_OK);
}

TEST(enroll_cancel_survives_a_reload_that_keeps_the_code)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    char text[64];
    char hex[33];
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    BreakEnrollResult first = BREAK_ENROLL_REJECTED;
    BreakEnrollResult after = BREAK_ENROLL_REJECTED;
    bool written = false, loaded = false, cancelled = false;
    test_code_hex(&a, hex, false);
    hex[32] = '\0';
    snprintf(text, sizeof(text), "%s 1000\n", hex);
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 1000u)) {
        first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
        cancelled = break_enroll_cancel(enroll, a.bytes, key_id);
        loaded = load_via_file(enroll, "cancel_reload", text, &written);
        after = redeem(enroll, &a);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_TRUE(cancelled);
    ASSERT_TRUE(written);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(after, BREAK_ENROLL_OK);
}

typedef struct TestPersistence {
    BreakEnrollPersistResult append_result;
    BreakEnrollPersistResult rollback_result;
    u32 appends;
    u32 rollbacks;
    u8 key_id[8];
    u8 psk[32];
} TestPersistence;

static BreakEnrollPersistResult test_enroll_append(void *user, const u8 key_id[8],
                                                    const u8 psk[32])
{
    TestPersistence *p = (TestPersistence *)user;
    p->appends++;
    memcpy(p->key_id, key_id, 8u);
    memcpy(p->psk, psk, 32u);
    return p->append_result;
}

static BreakEnrollPersistResult test_enroll_rollback(void *user, const u8 key_id[8])
{
    TestPersistence *p = (TestPersistence *)user;
    p->rollbacks++;
    if (memcmp(p->key_id, key_id, 8u) != 0) return BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
    return p->rollback_result;
}

TEST(enroll_append_failure_leaves_the_code_and_ring_unchanged)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestPersistence persistence = {BREAK_ENROLL_PERSIST_FAILED_ROLLED_BACK,
                                   BREAK_ENROLL_PERSIST_OK, 0u, 0u, {0}, {0}};
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult result = BREAK_ENROLL_OK;
    u8 key_id[8] = {0xaau};
    u8 psk[32] = {0xbbu};
    u32 ring_after = 1u, codes_after = 0u;
    bool hooks_set = false;
    if (enroll != NULL) {
        hooks_set = break_enroll_set_persistence(enroll, test_enroll_append,
                                                 test_enroll_rollback, &persistence);
        if (hooks_set && break_enroll_add_code(enroll, a.bytes, 1000u)) {
            result = break_enroll_redeem(enroll, a.bytes, key_id, psk);
            ring_after = break_keyring_count(ring);
            codes_after = break_enroll_code_count(enroll);
        }
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(hooks_set);
    ASSERT_EQ(result, BREAK_ENROLL_FULL);
    ASSERT_EQ(persistence.appends, 1u);
    ASSERT_EQ(persistence.rollbacks, 0u);
    ASSERT_EQ(ring_after, 0u);
    ASSERT_EQ(codes_after, 1u);
    ASSERT_TRUE(all_zero(key_id, sizeof(key_id)));
    ASSERT_TRUE(all_zero(psk, sizeof(psk)));
}

TEST(enroll_unknown_append_keeps_the_issue_but_never_returns_success)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestPersistence persistence = {BREAK_ENROLL_PERSIST_FAILED_UNKNOWN,
                                   BREAK_ENROLL_PERSIST_OK, 0u, 0u, {0}, {0}};
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult first = BREAK_ENROLL_OK, again = BREAK_ENROLL_OK;
    BreakEnrollStats stats = {0};
    u8 key_id[8] = {0xaau};
    u8 psk[32] = {0xbbu};
    bool held = false, hooks_set = false;
    u32 codes_after = 1u;
    if (enroll != NULL) {
        hooks_set = break_enroll_set_persistence(enroll, test_enroll_append,
                                                 test_enroll_rollback, &persistence);
        if (hooks_set && break_enroll_add_code(enroll, a.bytes, 1000u)) {
            first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
            held = ring_holds(ring, persistence.key_id, persistence.psk);
            codes_after = break_enroll_code_count(enroll);
            break_enroll_stats(enroll, &stats);
            again = redeem(enroll, &a);
        }
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(hooks_set);
    ASSERT_EQ(first, BREAK_ENROLL_PERSISTENCE_UNKNOWN);
    ASSERT_TRUE(held);
    ASSERT_EQ(codes_after, 0u);
    ASSERT_EQ(stats.redeemed, 1u);
    ASSERT_EQ(stats.persistence_unknown, 1u);
    ASSERT_EQ(again, BREAK_ENROLL_REJECTED);
    ASSERT_TRUE(all_zero(key_id, sizeof(key_id)));
    ASSERT_TRUE(all_zero(psk, sizeof(psk)));
}

TEST(enroll_cancel_rolls_back_append_and_a_failed_rollback_keeps_the_issue)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestPersistence persistence = {BREAK_ENROLL_PERSIST_OK,
                                   BREAK_ENROLL_PERSIST_FAILED_UNKNOWN, 0u, 0u, {0}, {0}};
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult first = BREAK_ENROLL_REJECTED, reused = BREAK_ENROLL_OK;
    BreakEnrollResult final = BREAK_ENROLL_REJECTED;
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    bool held_after_failed = false, held_after_cancel = true;
    bool hooks_set = false, failed_cancel = true, cancelled = false;
    if (enroll != NULL) {
        hooks_set = break_enroll_set_persistence(enroll, test_enroll_append,
                                                 test_enroll_rollback, &persistence);
        if (hooks_set && break_enroll_add_code(enroll, a.bytes, 1000u)) {
            first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
            failed_cancel = break_enroll_cancel(enroll, a.bytes, key_id);
            held_after_failed = ring_holds(ring, key_id, psk);
            reused = redeem(enroll, &a);
            persistence.rollback_result = BREAK_ENROLL_PERSIST_OK;
            cancelled = break_enroll_cancel(enroll, a.bytes, key_id);
            held_after_cancel = ring_holds(ring, key_id, psk);
            final = redeem(enroll, &a);
        }
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(hooks_set);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_FALSE(failed_cancel);
    ASSERT_TRUE(held_after_failed);
    ASSERT_EQ(reused, BREAK_ENROLL_REJECTED);
    ASSERT_EQ(persistence.rollbacks, 2u);
    ASSERT_TRUE(cancelled);
    ASSERT_FALSE(held_after_cancel);
    ASSERT_EQ(final, BREAK_ENROLL_OK);
}

TEST(enroll_cancel_checks_the_issued_key_before_rollback)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestPersistence persistence = {BREAK_ENROLL_PERSIST_OK, BREAK_ENROLL_PERSIST_OK,
                                   0u, 0u, {0}, {0}};
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult first = BREAK_ENROLL_REJECTED, again = BREAK_ENROLL_OK;
    BreakEnrollStats stats = {0};
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    bool hooks_set = false, removed = false, cancelled = true;
    u32 codes_after = 1u, ring_after = 1u;
    if (enroll != NULL) {
        hooks_set = break_enroll_set_persistence(enroll, test_enroll_append,
                                                 test_enroll_rollback, &persistence);
        if (hooks_set && break_enroll_add_code(enroll, a.bytes, 1000u)) {
            first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
            removed = break_keyring_remove(ring, key_id);
            cancelled = break_enroll_cancel(enroll, a.bytes, key_id);
            codes_after = break_enroll_code_count(enroll);
            ring_after = break_keyring_count(ring);
            break_enroll_stats(enroll, &stats);
            again = redeem(enroll, &a);
        }
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(hooks_set);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_TRUE(removed);
    ASSERT_FALSE(cancelled);
    ASSERT_EQ(persistence.rollbacks, 0u);
    ASSERT_EQ(codes_after, 0u);
    ASSERT_EQ(ring_after, 0u);
    ASSERT_EQ(stats.redeemed, 1u);
    ASSERT_EQ(again, BREAK_ENROLL_REJECTED);
}

TEST(enroll_persistence_setter_rejects_changes_after_cancelled_redeem)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    TestPersistence persistence = {BREAK_ENROLL_PERSIST_OK, BREAK_ENROLL_PERSIST_OK,
                                   0u, 0u, {0}, {0}};
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    BreakEnrollResult first = BREAK_ENROLL_REJECTED;
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    bool hooks_set = false, cancelled = false, set_again = true, cleared = true;
    if (enroll != NULL) {
        hooks_set = break_enroll_set_persistence(enroll, test_enroll_append,
                                                 test_enroll_rollback, &persistence);
        if (hooks_set && break_enroll_add_code(enroll, a.bytes, 1000u)) {
            first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
            cancelled = break_enroll_cancel(enroll, a.bytes, key_id);
            set_again = break_enroll_set_persistence(enroll, test_enroll_append,
                                                     test_enroll_rollback, &persistence);
            cleared = break_enroll_set_persistence(enroll, NULL, NULL, NULL);
        }
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_TRUE(hooks_set);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_TRUE(cancelled);
    ASSERT_FALSE(set_again);
    ASSERT_FALSE(cleared);
}

TEST(enroll_cancel_after_reload_rejects_zero_issued_id)
{
    TestClock clock = {10u, 0u};
    TestCode a = test_code(1u);
    char text[64];
    char hex[33];
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = break_enroll_create(ring, 4u, test_clock_ms, &clock);
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    u8 zero_id[8] = {0};
    u8 zero_psk[32] = {0x5au};
    BreakEnrollResult first = BREAK_ENROLL_REJECTED;
    BreakEnrollResult reused = BREAK_ENROLL_OK;
    bool zero_added = false, written = false, loaded = false, cancelled = true;
    bool zero_held = false, issued_held = false;
    u32 codes_after = 1u, ring_after = 0u;
    test_code_hex(&a, hex, false);
    hex[32] = '\0';
    snprintf(text, sizeof(text), "%s 1000\n", hex);
    if (ring != NULL && enroll != NULL && break_enroll_add_code(enroll, a.bytes, 1000u)) {
        first = break_enroll_redeem(enroll, a.bytes, key_id, psk);
        zero_added = break_keyring_add(ring, zero_id, zero_psk);
        loaded = load_via_file(enroll, "cancel_zero_reload", text, &written);
        cancelled = break_enroll_cancel(enroll, a.bytes, zero_id);
        zero_held = ring_holds(ring, zero_id, zero_psk);
        issued_held = ring_holds(ring, key_id, psk);
        codes_after = break_enroll_code_count(enroll);
        ring_after = break_keyring_count(ring);
        reused = redeem(enroll, &a);
    }
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_EQ(first, BREAK_ENROLL_OK);
    ASSERT_TRUE(zero_added);
    ASSERT_TRUE(written);
    ASSERT_TRUE(loaded);
    ASSERT_FALSE(cancelled);
    ASSERT_TRUE(zero_held);
    ASSERT_TRUE(issued_held);
    ASSERT_EQ(codes_after, 0u);
    ASSERT_EQ(ring_after, 2u);
    ASSERT_EQ(reused, BREAK_ENROLL_REJECTED);
}

TEST_MAIN_BEGIN()
    RUN_TEST(enroll_create_checks_arguments);
    RUN_TEST(enroll_add_refuses_null_duplicate_and_full);
    RUN_TEST(enroll_redeem_issues_a_key_the_ring_resolves);
    RUN_TEST(enroll_two_codes_issue_distinct_keys);
    RUN_TEST(enroll_second_redeem_is_rejected_as_reused);
    RUN_TEST(enroll_unknown_code_is_rejected);
    RUN_TEST(enroll_expiry_boundary_uses_the_injected_clock);
    RUN_TEST(enroll_full_ring_keeps_the_code_unused);
    RUN_TEST(enroll_outputs_are_zeroed_on_reject);
    RUN_TEST(enroll_codes_file_accepts_comments_blank_lines_and_crlf);
    RUN_TEST(enroll_codes_file_rejects_each_malformed_shape_and_keeps_the_table);
    RUN_TEST(enroll_codes_file_rejects_more_codes_than_the_table_holds);
    RUN_TEST(enroll_codes_file_rejects_an_oversized_file);
    RUN_TEST(enroll_redeemed_state_survives_reload_past_list_growth);
    RUN_TEST(enroll_reload_replaces_the_table_and_keeps_redeemed_codes_redeemed);
    RUN_TEST(enroll_cancel_returns_the_code_and_removes_the_key);
    RUN_TEST(enroll_cancel_survives_a_reload_that_keeps_the_code);
    RUN_TEST(enroll_append_failure_leaves_the_code_and_ring_unchanged);
    RUN_TEST(enroll_unknown_append_keeps_the_issue_but_never_returns_success);
    RUN_TEST(enroll_cancel_rolls_back_append_and_a_failed_rollback_keeps_the_issue);
    RUN_TEST(enroll_cancel_checks_the_issued_key_before_rollback);
    RUN_TEST(enroll_persistence_setter_rejects_changes_after_cancelled_redeem);
    RUN_TEST(enroll_cancel_after_reload_rejects_zero_issued_id);
TEST_MAIN_END()
