# Source contract: engine_demo picks its startup quality from the hardware
# spec preset (renderer/spec_preset.h), and the scripted kill-switches still
# win over it.
#   1. main.c includes renderer/spec_preset.h and reads BREAK_SPEC,
#   2. the preset is selected after render_init (the device exists) and
#      before render_scale_idx sizes rw/rh,
#   3. render_scale_idx, fxaa_preset, bloom_preset, ssao_preset and
#      taa_enabled are initialised from the preset, before the BREAK_TAA and
#      BREAK_BLOOM getenv lines,
#   4. fxaa_sys.threshold, ssao.radius and postfx.bloom_strength are synced
#      after fxaa_init/ssao_init/post_process_init (which reset them), and
#      BREAK_BLOOM=0 is applied after post_process_init and the bloom sync,
#      so neither resets it.
# The medium preset == old defaults check lives in test_spec_preset.
if(NOT DEFINED ENGINE_SOURCE_DIR)
    message(FATAL_ERROR "ENGINE_SOURCE_DIR is required")
endif()

file(READ "${ENGINE_SOURCE_DIR}/src/main.c" text)
set(errors "")

macro(find_required var needle what)
    string(FIND "${text}" "${needle}" ${var})
    if(${var} EQUAL -1)
        string(APPEND errors "main.c: missing ${what}: ${needle}\n")
    endif()
endmacro()

macro(require_before a_var b_var message_text)
    if(NOT ${a_var} EQUAL -1 AND NOT ${b_var} EQUAL -1 AND NOT ${a_var} LESS ${b_var})
        string(APPEND errors "main.c: ${message_text}\n")
    endif()
endmacro()

find_required(include_at "#include <renderer/spec_preset.h>" "spec preset include")
find_required(env_at "getenv(\"BREAK_SPEC\")" "BREAK_SPEC override")
find_required(render_init_at "if (!render_init(&render, engine.platform))" "render_init call")
find_required(select_at "SpecPreset demo_spec = engine_demo_select_spec(render.device);" "spec selection")
find_required(scale_idx_at "i32 render_scale_idx = (i32)demo_spec.render_scale_index;" "render scale from preset")
find_required(scale_use_at "f32 render_scale = render_scale_options[render_scale_idx];" "render scale lookup")
find_required(rw_at "u32 rw = (u32)(w * render_scale);" "render width from render scale")
find_required(fxaa_at "i32 fxaa_preset = (i32)demo_spec.fxaa_preset;" "FXAA preset from spec")
find_required(bloom_at "i32 bloom_preset = (i32)demo_spec.bloom_preset;" "bloom preset from spec")
find_required(ssao_at "i32 ssao_preset = (i32)demo_spec.ssao_preset;" "SSAO preset from spec")
find_required(taa_at "bool taa_enabled = demo_spec.taa;" "TAA from spec")
find_required(taa_env_at "getenv(\"BREAK_TAA\")" "BREAK_TAA switch")
find_required(bloom_env_at "getenv(\"BREAK_BLOOM\")" "BREAK_BLOOM switch")
find_required(pp_init_at "post_process_init(&postfx, render.device, rw, rh);" "post_process_init")
find_required(ssao_init_at "ssao_init(&ssao, render.device, rw, rh);" "ssao_init")
find_required(fxaa_init_at "fxaa_init(&fxaa_sys, render.device, rw, rh);" "fxaa_init")
find_required(fxaa_sync_at "fxaa_sys.threshold = demo_fxaa_thresholds[fxaa_preset];" "FXAA threshold sync")
find_required(ssao_sync_at "ssao.radius = demo_ssao_radii[ssao_preset];" "SSAO radius sync")
find_required(bloom_sync_at "postfx.bloom_strength = demo_bloom_strengths[bloom_preset];" "bloom strength sync")

require_before(render_init_at select_at "the spec preset is selected before the RHI device exists")
require_before(select_at scale_idx_at "render_scale_idx is initialised before the spec preset is selected")
require_before(scale_idx_at scale_use_at "render_scale is looked up before render_scale_idx comes from the preset")
require_before(scale_idx_at rw_at "rw/rh are sized before render_scale_idx comes from the preset")
foreach(preset_at fxaa_at bloom_at ssao_at taa_at)
    require_before(select_at ${preset_at} "a quality value is initialised before the spec preset is selected")
    require_before(${preset_at} taa_env_at "a quality value comes from the preset after the BREAK_TAA switch")
    require_before(${preset_at} bloom_env_at "a quality value comes from the preset after the BREAK_BLOOM switch")
endforeach()
require_before(fxaa_init_at fxaa_sync_at "fxaa_init resets the threshold after the FXAA preset sync")
require_before(ssao_init_at ssao_sync_at "ssao_init resets the radius after the SSAO preset sync")
require_before(pp_init_at bloom_sync_at "post_process_init resets bloom_strength after the bloom preset sync")
require_before(bloom_sync_at bloom_env_at "the bloom preset sync overrides BREAK_BLOOM=0")
require_before(pp_init_at bloom_env_at "post_process_init resets bloom_strength after BREAK_BLOOM=0")

if(NOT errors STREQUAL "")
    message(FATAL_ERROR "main spec preset contract failed:\n${errors}")
endif()
message(STATUS "main spec preset contract passed")
