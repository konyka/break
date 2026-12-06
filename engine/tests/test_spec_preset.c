#include "test_framework.h"
#include <renderer/spec_preset.h>
#include <string.h>

#define GIB (1024ull * 1024ull * 1024ull)

static SpecLevel detect(u32 threads, u64 memory, RHIDeviceType gpu)
{
    SpecHardware hw = { threads, memory, gpu };
    return spec_level_detect(&hw);
}

TEST(low_for_cpu_or_virtual_gpu)
{
    ASSERT_EQ(detect(32u, 64u * GIB, RHI_DEVICE_TYPE_CPU), SPEC_LEVEL_LOW);
    ASSERT_EQ(detect(32u, 64u * GIB, RHI_DEVICE_TYPE_VIRTUAL), SPEC_LEVEL_LOW);
}

TEST(low_below_4_gib_boundary)
{
    ASSERT_EQ(detect(16u, 4u * GIB - 1u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_LOW);
    ASSERT_EQ(detect(16u, 4u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(16u, 4u * GIB + 1u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_MEDIUM);
}

TEST(low_below_4_threads_boundary)
{
    ASSERT_EQ(detect(3u, 32u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_LOW);
    ASSERT_EQ(detect(4u, 32u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_HIGH);
    ASSERT_EQ(detect(1u, 32u * GIB, RHI_DEVICE_TYPE_INTEGRATED), SPEC_LEVEL_LOW);
}

TEST(medium_for_integrated_gpu)
{
    ASSERT_EQ(detect(32u, 64u * GIB, RHI_DEVICE_TYPE_INTEGRATED), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(4u, 4u * GIB, RHI_DEVICE_TYPE_INTEGRATED), SPEC_LEVEL_MEDIUM);
}

TEST(medium_below_8_gib_boundary)
{
    ASSERT_EQ(detect(16u, 8u * GIB - 1u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(16u, 8u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_HIGH);
    ASSERT_EQ(detect(16u, 8u * GIB + 1u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_HIGH);
}

TEST(ultra_needs_discrete_16_gib_and_8_threads)
{
    ASSERT_EQ(detect(8u, 16u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_ULTRA);
    ASSERT_EQ(detect(8u, 16u * GIB + 1u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_ULTRA);
    ASSERT_EQ(detect(8u, 16u * GIB - 1u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_HIGH);
    ASSERT_EQ(detect(7u, 16u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_HIGH);
    ASSERT_EQ(detect(64u, 128u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_ULTRA);
}

/* GL reports OTHER and D3D12/Metal report UNKNOWN even on integrated GPUs
 * and Apple silicon, so only a known discrete GPU may reach high or ultra. */
TEST(other_gpu_type_caps_at_medium)
{
    ASSERT_EQ(detect(16u, 32u * GIB, RHI_DEVICE_TYPE_OTHER), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(64u, 128u * GIB, RHI_DEVICE_TYPE_OTHER), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(16u, 6u * GIB, RHI_DEVICE_TYPE_OTHER), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(16u, 2u * GIB, RHI_DEVICE_TYPE_OTHER), SPEC_LEVEL_LOW);
}

TEST(unknown_gpu_type_caps_at_medium)
{
    ASSERT_EQ(detect(16u, 32u * GIB, RHI_DEVICE_TYPE_UNKNOWN), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(64u, 128u * GIB, RHI_DEVICE_TYPE_UNKNOWN), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(2u, 128u * GIB, RHI_DEVICE_TYPE_UNKNOWN), SPEC_LEVEL_LOW);
}

TEST(all_unknown_is_medium)
{
    ASSERT_EQ(detect(0u, 0u, RHI_DEVICE_TYPE_UNKNOWN), SPEC_LEVEL_MEDIUM);
}

TEST(unknown_gpu_and_memory_is_medium_even_with_many_threads)
{
    ASSERT_EQ(detect(64u, 0u, RHI_DEVICE_TYPE_UNKNOWN), SPEC_LEVEL_MEDIUM);
}

TEST(unknown_fields_do_not_trigger_low)
{
    /* threads unknown: not < 4, not >= 8 */
    ASSERT_EQ(detect(0u, 32u * GIB, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_HIGH);
    /* memory unknown: not < 4 GiB, but caps at medium even with a discrete GPU */
    ASSERT_EQ(detect(16u, 0u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(0u, 0u, RHI_DEVICE_TYPE_DISCRETE), SPEC_LEVEL_MEDIUM);
    ASSERT_EQ(detect(0u, 0u, RHI_DEVICE_TYPE_INTEGRATED), SPEC_LEVEL_MEDIUM);
}

TEST(rows_match_in_table_order)
{
    /* row 1 wins over row 2: integrated GPU but < 4 GiB */
    ASSERT_EQ(detect(16u, 2u * GIB, RHI_DEVICE_TYPE_INTEGRATED), SPEC_LEVEL_LOW);
    /* row 1 wins over row 3: CPU device with ultra-class memory and threads */
    ASSERT_EQ(detect(64u, 128u * GIB, RHI_DEVICE_TYPE_CPU), SPEC_LEVEL_LOW);
}

TEST(null_hardware_is_medium)
{
    ASSERT_EQ(spec_level_detect(NULL), SPEC_LEVEL_MEDIUM);
}

TEST(preset_table_values)
{
    SpecPreset p;
    memset(&p, 0xff, sizeof(p));
    ASSERT_TRUE(spec_preset_for_level(SPEC_LEVEL_LOW, &p));
    ASSERT_EQ(p.render_scale_index, 0u);
    ASSERT_EQ(p.fxaa_preset, 0u);
    ASSERT_EQ(p.bloom_preset, 0u);
    ASSERT_EQ(p.ssao_preset, 0u);
    ASSERT_FALSE(p.taa);

    ASSERT_TRUE(spec_preset_for_level(SPEC_LEVEL_HIGH, &p));
    ASSERT_EQ(p.render_scale_index, 2u);
    ASSERT_EQ(p.fxaa_preset, 1u);
    ASSERT_EQ(p.bloom_preset, 2u);
    ASSERT_EQ(p.ssao_preset, 2u);
    ASSERT_TRUE(p.taa);

    ASSERT_TRUE(spec_preset_for_level(SPEC_LEVEL_ULTRA, &p));
    ASSERT_EQ(p.render_scale_index, 3u);
    ASSERT_EQ(p.fxaa_preset, 2u);
    ASSERT_EQ(p.bloom_preset, 3u);
    ASSERT_EQ(p.ssao_preset, 3u);
    ASSERT_TRUE(p.taa);
}

/* engine_demo (src/main.c) starts with render_scale_idx = 1, fxaa_preset = 1,
 * bloom_preset = 2, ssao_preset = 2, taa_enabled = true. medium must stay
 * exactly that, so automatic detection never changes the medium picture. */
TEST(medium_equals_engine_demo_defaults)
{
    SpecPreset p;
    ASSERT_TRUE(spec_preset_for_level(SPEC_LEVEL_MEDIUM, &p));
    ASSERT_EQ(p.render_scale_index, 1u);
    ASSERT_EQ(p.fxaa_preset, 1u);
    ASSERT_EQ(p.bloom_preset, 2u);
    ASSERT_EQ(p.ssao_preset, 2u);
    ASSERT_TRUE(p.taa);
}

/* Index ranges of the engine_demo option tables: render scale {0.3, 0.5,
 * 0.75, 1.0}, FXAA thresholds (3), bloom strengths (4), SSAO radii (4). */
TEST(preset_indices_stay_in_option_ranges)
{
    for (int level = SPEC_LEVEL_LOW; level <= SPEC_LEVEL_ULTRA; ++level) {
        SpecPreset p;
        ASSERT_TRUE(spec_preset_for_level((SpecLevel)level, &p));
        ASSERT_TRUE(p.render_scale_index < 4u);
        ASSERT_TRUE(p.fxaa_preset < 3u);
        ASSERT_TRUE(p.bloom_preset < 4u);
        ASSERT_TRUE(p.ssao_preset < 4u);
    }
}

TEST(preset_rejects_invalid_level_and_null)
{
    SpecPreset p;
    ASSERT_FALSE(spec_preset_for_level((SpecLevel)4, &p));
    ASSERT_FALSE(spec_preset_for_level((SpecLevel)-1, &p));
    ASSERT_FALSE(spec_preset_for_level(SPEC_LEVEL_MEDIUM, NULL));
}

TEST(level_names)
{
    ASSERT_STR_EQ(spec_level_name(SPEC_LEVEL_LOW), "low");
    ASSERT_STR_EQ(spec_level_name(SPEC_LEVEL_MEDIUM), "medium");
    ASSERT_STR_EQ(spec_level_name(SPEC_LEVEL_HIGH), "high");
    ASSERT_STR_EQ(spec_level_name(SPEC_LEVEL_ULTRA), "ultra");
    ASSERT_STR_EQ(spec_level_name((SpecLevel)9), "unknown");
}

TEST(parse_name_round_trip)
{
    for (int level = SPEC_LEVEL_LOW; level <= SPEC_LEVEL_ULTRA; ++level) {
        SpecLevel parsed = SPEC_LEVEL_LOW;
        ASSERT_TRUE(spec_level_parse(spec_level_name((SpecLevel)level), &parsed));
        ASSERT_EQ((int)parsed, level);
    }
}

TEST(parse_is_case_insensitive)
{
    SpecLevel parsed = SPEC_LEVEL_LOW;
    ASSERT_TRUE(spec_level_parse("ULTRA", &parsed));
    ASSERT_EQ(parsed, SPEC_LEVEL_ULTRA);
    ASSERT_TRUE(spec_level_parse("Medium", &parsed));
    ASSERT_EQ(parsed, SPEC_LEVEL_MEDIUM);
    ASSERT_TRUE(spec_level_parse("hIgH", &parsed));
    ASSERT_EQ(parsed, SPEC_LEVEL_HIGH);
    ASSERT_TRUE(spec_level_parse("LOW", &parsed));
    ASSERT_EQ(parsed, SPEC_LEVEL_LOW);
}

TEST(parse_rejects_invalid_text_and_keeps_output)
{
    SpecLevel parsed = SPEC_LEVEL_HIGH;
    ASSERT_FALSE(spec_level_parse("", &parsed));
    ASSERT_FALSE(spec_level_parse("med", &parsed));
    ASSERT_FALSE(spec_level_parse("mediums", &parsed));
    ASSERT_FALSE(spec_level_parse(" low", &parsed));
    ASSERT_FALSE(spec_level_parse("2", &parsed));
    ASSERT_FALSE(spec_level_parse("unknown", &parsed));
    ASSERT_FALSE(spec_level_parse(NULL, &parsed));
    ASSERT_EQ(parsed, SPEC_LEVEL_HIGH);
    ASSERT_FALSE(spec_level_parse("low", NULL));
}

TEST_MAIN_BEGIN()
    RUN_TEST(low_for_cpu_or_virtual_gpu);
    RUN_TEST(low_below_4_gib_boundary);
    RUN_TEST(low_below_4_threads_boundary);
    RUN_TEST(medium_for_integrated_gpu);
    RUN_TEST(medium_below_8_gib_boundary);
    RUN_TEST(ultra_needs_discrete_16_gib_and_8_threads);
    RUN_TEST(other_gpu_type_caps_at_medium);
    RUN_TEST(unknown_gpu_type_caps_at_medium);
    RUN_TEST(all_unknown_is_medium);
    RUN_TEST(unknown_gpu_and_memory_is_medium_even_with_many_threads);
    RUN_TEST(unknown_fields_do_not_trigger_low);
    RUN_TEST(rows_match_in_table_order);
    RUN_TEST(null_hardware_is_medium);
    RUN_TEST(preset_table_values);
    RUN_TEST(medium_equals_engine_demo_defaults);
    RUN_TEST(preset_indices_stay_in_option_ranges);
    RUN_TEST(preset_rejects_invalid_level_and_null);
    RUN_TEST(level_names);
    RUN_TEST(parse_name_round_trip);
    RUN_TEST(parse_is_case_insensitive);
    RUN_TEST(parse_rejects_invalid_text_and_keeps_output);
TEST_MAIN_END()
