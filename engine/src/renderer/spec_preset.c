#include <renderer/spec_preset.h>

#define SPEC_GIB (1024ull * 1024ull * 1024ull)

/* medium is engine_demo's pre-spec default quality; keep it that way. */
static const SpecPreset k_spec_presets[] = {
    [SPEC_LEVEL_LOW]    = { 0u, 0u, 0u, 0u, false },
    [SPEC_LEVEL_MEDIUM] = { 1u, 1u, 2u, 2u, true },
    [SPEC_LEVEL_HIGH]   = { 2u, 1u, 2u, 2u, true },
    [SPEC_LEVEL_ULTRA]  = { 3u, 2u, 3u, 3u, true },
};

static const char *const k_spec_names[] = {
    [SPEC_LEVEL_LOW]    = "low",
    [SPEC_LEVEL_MEDIUM] = "medium",
    [SPEC_LEVEL_HIGH]   = "high",
    [SPEC_LEVEL_ULTRA]  = "ultra",
};

#define SPEC_LEVEL_COUNT (sizeof(k_spec_names) / sizeof(k_spec_names[0]))

static bool spec_level_valid(SpecLevel level) {
    return (int)level >= 0 && (unsigned)level < SPEC_LEVEL_COUNT;
}

SpecLevel spec_level_detect(const SpecHardware *hw) {
    if (!hw) return SPEC_LEVEL_MEDIUM;
    const u32 threads = hw->cpu_threads;
    const u64 memory = hw->system_memory_bytes;
    const RHIDeviceType gpu = hw->gpu_type;
    const bool threads_known = threads != 0u;
    const bool memory_known = memory != 0u;
    const bool gpu_known = gpu != RHI_DEVICE_TYPE_UNKNOWN;

    if (gpu == RHI_DEVICE_TYPE_CPU || gpu == RHI_DEVICE_TYPE_VIRTUAL ||
        (memory_known && memory < 4u * SPEC_GIB) ||
        (threads_known && threads < 4u))
        return SPEC_LEVEL_LOW;
    if (gpu == RHI_DEVICE_TYPE_INTEGRATED ||
        (memory_known && memory < 8u * SPEC_GIB) ||
        (!gpu_known && !memory_known))
        return SPEC_LEVEL_MEDIUM;
    if (gpu == RHI_DEVICE_TYPE_DISCRETE &&
        memory_known && memory >= 16u * SPEC_GIB &&
        threads_known && threads >= 8u)
        return SPEC_LEVEL_ULTRA;
    return SPEC_LEVEL_HIGH;
}

bool spec_preset_for_level(SpecLevel level, SpecPreset *out) {
    if (!out || !spec_level_valid(level)) return false;
    *out = k_spec_presets[level];
    return true;
}

const char *spec_level_name(SpecLevel level) {
    return spec_level_valid(level) ? k_spec_names[level] : "unknown";
}

static char spec_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

bool spec_level_parse(const char *text, SpecLevel *out) {
    if (!text || !out) return false;
    for (unsigned i = 0u; i < SPEC_LEVEL_COUNT; ++i) {
        const char *name = k_spec_names[i];
        unsigned j = 0u;
        while (name[j] != '\0' && spec_ascii_lower(text[j]) == name[j]) ++j;
        if (name[j] == '\0' && text[j] == '\0') {
            *out = (SpecLevel)i;
            return true;
        }
    }
    return false;
}
