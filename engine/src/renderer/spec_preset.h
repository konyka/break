#pragma once
#include <core/types.h>
#include <rhi/rhi.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hardware spec level (sys_spec style low..ultra) and the engine_demo
 * quality preset each level maps to. Pure CPU: no device or OS calls. */
typedef enum SpecLevel {
    SPEC_LEVEL_LOW = 0,
    SPEC_LEVEL_MEDIUM,
    SPEC_LEVEL_HIGH,
    SPEC_LEVEL_ULTRA
} SpecLevel;

typedef struct SpecHardware {
    u32 cpu_threads;          /* 0 = unknown */
    u64 system_memory_bytes;  /* 0 = unknown */
    RHIDeviceType gpu_type;   /* RHI_DEVICE_TYPE_UNKNOWN if not known */
} SpecHardware;

typedef struct SpecPreset {
    u32 render_scale_index;   /* index into {0.3, 0.5, 0.75, 1.0} */
    u32 fxaa_preset;          /* 0..2 */
    u32 bloom_preset;         /* 0..3 */
    u32 ssao_preset;          /* 0..3 */
    bool taa;
} SpecPreset;

/* Rows are matched in order, first hit wins; unknown fields (0 / UNKNOWN)
 * never trigger a low downgrade and never satisfy high or ultra:
 *   low:    CPU or virtual GPU, or memory < 4 GiB, or threads < 4
 *   medium: GPU not known to be discrete (integrated, other, unknown), or
 *           memory < 8 GiB, or memory unknown
 *   ultra:  discrete GPU, memory >= 16 GiB and threads >= 8
 *   high:   everything else (discrete GPU, memory >= 8 GiB)
 * NULL hw is treated as all-unknown (medium). */
SpecLevel spec_level_detect(const SpecHardware *hw);

/* false (out untouched) for an out-of-range level or NULL out. */
bool spec_preset_for_level(SpecLevel level, SpecPreset *out);

/* "low" / "medium" / "high" / "ultra"; "unknown" for out-of-range values. */
const char *spec_level_name(SpecLevel level);

/* Case-insensitive exact match of a spec_level_name; false (out untouched)
 * otherwise. */
bool spec_level_parse(const char *text, SpecLevel *out);

#ifdef __cplusplus
}
#endif
