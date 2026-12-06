/* Binary fixtures for test_packer_roundtrip.cmake (CMake strings cannot hold
 * NUL bytes):
 *   pak_test_fixture flip <file> <offset_from_end>
 *       XOR 0x01 into the byte <offset_from_end> bytes before EOF (1 = last).
 *   pak_test_fixture write-v1 <out.pak> <name> <content>
 *       write a one-entry version-1 PAK (16-byte entries, no checksums).
 * Exit 0 on success, 1 on any error. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint32_t fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

static int flip(const char *path, long from_end) {
    FILE *fp = fopen(path, "r+b");
    if (!fp) return 1;
    int ok = from_end > 0 && fseek(fp, -from_end, SEEK_END) == 0;
    int c = ok ? fgetc(fp) : EOF;
    ok = c != EOF && fseek(fp, -from_end, SEEK_END) == 0 && fputc(c ^ 0x01, fp) != EOF;
    if (fclose(fp) != 0) ok = 0;
    return ok ? 0 : 1;
}

static int write_v1(const char *path, const char *name, const char *content) {
    uint32_t name_len = (uint32_t)strlen(name) + 1u;
    uint32_t size = (uint32_t)strlen(content);
    uint32_t header[4] = { 0x54415045u, 1u, 1u, name_len };
    uint32_t entry[4] = { fnv1a(name), 0u, 16u + 16u + name_len, size };
    FILE *fp = fopen(path, "wb");
    if (!fp) return 1;
    int ok = fwrite(header, sizeof header, 1, fp) == 1 &&
             fwrite(entry, sizeof entry, 1, fp) == 1 &&
             fwrite(name, 1, name_len, fp) == name_len &&
             fwrite(content, 1, size, fp) == size;
    if (fclose(fp) != 0) ok = 0;
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "flip") == 0) return flip(argv[2], atol(argv[3]));
    if (argc == 5 && strcmp(argv[1], "write-v1") == 0) return write_v1(argv[2], argv[3], argv[4]);
    fprintf(stderr, "usage: %s flip <file> <offset_from_end> | "
                    "write-v1 <out.pak> <name> <content>\n", argv[0]);
    return 1;
}
