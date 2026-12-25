/* Mutation fuzzer for the BSCN / JSON scene loaders.
 *
 * Builds a valid scene, saves it, then repeatedly applies random byte mutations
 * and feeds the result back through scene_load_binary / scene_load_json under
 * ASan+UBSan. Loaders are allowed to reject anything; they are not allowed to
 * crash, read out of bounds, or leak. */

#include <ecs/ecs.h>
#include <scene/scene_serial.h>
#include <core/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define fuzz_getpid _getpid
#else
#include <unistd.h>
#define fuzz_getpid getpid
#endif

/* R630: pid-unique scratch paths (parallel trees/runs never collide;
 * R444's test_tmp pattern for the manual fuzzers). */
#define FUZZ_TMP_PATH_CAP 512
static void fuzz_tmp_path(char *out, size_t cap, const char *name) {
    const char *dir = getenv("TMPDIR");
    int written;
#ifdef _WIN32
    if (!dir || !*dir)
        written = snprintf(out, cap, "fuzz_%d_%s", (int)fuzz_getpid(), name);
    else
        written = snprintf(out, cap, "%s/fuzz_%d_%s", dir, (int)fuzz_getpid(), name);
#else
    if (!dir || !*dir) dir = "/tmp";
    written = snprintf(out, cap, "%s/fuzz_%d_%s", dir, (int)fuzz_getpid(), name);
#endif
    if (written < 0 || (size_t)written >= cap) {
        fputs("FUZZ PATH TRUNCATED\n", stderr);
        abort();
    }
}

enum { COMP_A = 1, COMP_B = 2 };
typedef struct { float x, y, z; } CompA;
typedef struct { unsigned id; float w; } CompB;

static unsigned long long rng_state = 0x12345678u; /* 64-bit on LLP64 too */
static unsigned rnd(void) {
    rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(rng_state >> 33);
}

static unsigned char *read_file(const char *p, long *out_len) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)n);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f);
    *out_len = n;
    return b;
}

static int write_file(const char *p, const unsigned char *b, long n) {
    FILE *f = fopen(p, "wb");
    if (!f) return 0;
    int ok = fwrite(b, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    return ok;
}

static int fuzz_tmp_probe(void) {
    char seed[FUZZ_TMP_PATH_CAP], mut[FUZZ_TMP_PATH_CAP];
    int seed_ok, mut_ok;
    fuzz_tmp_path(seed, sizeof(seed), "probe_seed");
    fuzz_tmp_path(mut, sizeof(mut), "probe_mut");
    if (strcmp(seed, mut) == 0) return 0;
    seed_ok = write_file(seed, (const unsigned char *)"s", 1);
    mut_ok = write_file(mut, (const unsigned char *)"m", 1);
    printf("TMP PROBE seed=%s\nTMP PROBE mut=%s\n", seed, mut);
    if (!seed_ok || !mut_ok) {
        remove(seed);
        remove(mut);
        return 0;
    }
    if (remove(seed) != 0 || remove(mut) != 0) return 0;
    printf("TMP PROBE OK\n");
    return 1;
}

static void register_components(World *w) {
    world_register_component(w, COMP_A, sizeof(CompA));
    world_register_component(w, COMP_B, sizeof(CompB));
}

static void make_seed_scene(World *w, Scene *s) {
    memset(s, 0, sizeof(*s));
    for (int i = 0; i < 6; i++) {
        Entity e = world_create_entity(w);
        CompA *a = (CompA *)world_add_component(w, e, COMP_A);
        if (a) { a->x = (float)i; a->y = 1.0f; a->z = 2.0f; }
        if (i % 2) {
            CompB *b = (CompB *)world_add_component(w, e, COMP_B);
            if (b) { b->id = (unsigned)i; b->w = 0.5f; }
        }
    }
    s->node_count = 4;
    s->nodes = (SceneNode *)calloc(4, sizeof(SceneNode));
    for (unsigned i = 0; i < 4; i++) {
        s->nodes[i].parent_index = i ? i - 1u : 0xFFFFFFFFu;
        s->nodes[i].mesh_index = i;
        s->nodes[i].has_mesh = true;
    }
    s->mesh_count = 2;
    s->meshes = (Mesh *)calloc(2, sizeof(Mesh));
    s->material_count = 2;
    s->materials = (Material *)calloc(2, sizeof(Material));
}

/* R388: boundary values for the u32 count/offset/size fields. Byte-level flips
 * essentially never produce these, yet wraparound and overflow bugs live exactly
 * there — this is how the PAK name-table overflow surfaced. */
static const unsigned interesting_u32[] = {
    0u, 1u, 2u,
    0x7FFFFFFFu, 0x80000000u,
    0xFFFFFFFDu, 0xFFFFFFFEu, 0xFFFFFFFFu,
    0x40000000u, 0x00010000u, 0x0000FFFFu,
};

/* Random byte flips / splices, biased toward the header+table region where
 * offsets and counts live, mixed with word-level writes of boundary values. */
static void mutate(unsigned char *buf, long n, unsigned nmut) {
    for (unsigned m = 0; m < nmut; m++) {
        /* Word-level boundary write into the header+chunk-table region. */
        if (n > 128 && rnd() % 2 == 0) {
            unsigned v = interesting_u32[rnd() % (sizeof(interesting_u32) / sizeof(interesting_u32[0]))];
            memcpy(buf + (size_t)(rnd() % 32u) * 4u, &v, sizeof(v));
            continue;
        }
        long pos;
        if (rnd() % 3 == 0 && n > 64) pos = (long)(rnd() % 64);
        else pos = (long)(rnd() % (unsigned)n);
        switch (rnd() % 4) {
        case 0: buf[pos] = (unsigned char)(rnd() & 0xFF); break;
        case 1: buf[pos] ^= (unsigned char)(1u << (rnd() % 8)); break;
        case 2: buf[pos] = 0xFF; break;
        default: buf[pos] = 0x00; break;
        }
    }
}

int main(int argc, char **argv) {
    unsigned iters = argc > 1 ? (unsigned)atoi(argv[1]) : 20000;
    if (argc > 2) rng_state = (unsigned long long)atoi(argv[2]);
    log_set_level(LOG_FATAL);
    if (argc > 1 && strcmp(argv[1], "--tmp-probe") == 0)
        return fuzz_tmp_probe() ? 0 : 2;

    char bscn[FUZZ_TMP_PATH_CAP], json[FUZZ_TMP_PATH_CAP];
    char mut_b[FUZZ_TMP_PATH_CAP], mut_j[FUZZ_TMP_PATH_CAP];
    fuzz_tmp_path(bscn, sizeof(bscn), "seed.bscn");
    fuzz_tmp_path(json, sizeof(json), "seed.json");
    fuzz_tmp_path(mut_b, sizeof(mut_b), "mut.bscn");
    fuzz_tmp_path(mut_j, sizeof(mut_j), "mut.json");

    /* Seed corpus. */
    {
        World *w = world_create();
        register_components(w);
        Scene s;
        make_seed_scene(w, &s);
        SerializeOptions opts = { .include_resources = true, .pretty_json = false };
        if (!scene_save_binary(w, &s, bscn, &opts)) { fprintf(stderr, "seed bscn failed\n"); return 2; }
        if (!scene_save_json(w, &s, json, &opts))   { fprintf(stderr, "seed json failed\n"); return 2; }
        free(s.meshes); free(s.materials);
        scene_serial_free(&s); /* owns nodes + resources */
        world_destroy(w);
    }

    long blen = 0, jlen = 0;
    unsigned char *bbase = read_file(bscn, &blen);
    unsigned char *jbase = read_file(json, &jlen);
    if (!bbase || !jbase) { fprintf(stderr, "read seed failed\n"); return 2; }

    unsigned char *scratch = (unsigned char *)malloc((size_t)(blen > jlen ? blen : jlen));
    unsigned b_ok = 0, j_ok = 0;

    for (unsigned it = 0; it < iters; it++) {
        /* --- BSCN --- */
        memcpy(scratch, bbase, (size_t)blen);
        mutate(scratch, blen, 1 + rnd() % 8);
        if (write_file(mut_b, scratch, blen)) {
            World *w = world_create();
            register_components(w);
            Scene s; memset(&s, 0, sizeof(s));
            if (scene_load_binary(w, &s, mut_b)) b_ok++;
            scene_serial_free(&s);
            world_destroy(w);
            (void)scene_probe_binary(mut_b);
        }

        /* --- JSON --- */
        memcpy(scratch, jbase, (size_t)jlen);
        mutate(scratch, jlen, 1 + rnd() % 8);
        if (write_file(mut_j, scratch, jlen)) {
            World *w = world_create();
            register_components(w);
            Scene s; memset(&s, 0, sizeof(s));
            if (scene_load_json(w, &s, mut_j)) j_ok++;
            scene_serial_free(&s);
            world_destroy(w);
        }
    }

    printf("fuzz done: %u iters, bscn accepted %u, json accepted %u\n",
           iters, b_ok, j_ok);
    free(bbase); free(jbase); free(scratch);
    remove(bscn); remove(json); remove(mut_b); remove(mut_j);
    return 0;
}
