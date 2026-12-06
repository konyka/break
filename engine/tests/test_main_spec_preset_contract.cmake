# Source contract: engine_demo picks its startup quality from the hardware
# spec preset (renderer/spec_preset.h), and the scripted kill-switches still
# win over it.
#   1. main.c includes renderer/spec_preset.h and reads BREAK_SPEC,
#   2. the preset is selected after render_init (the device exists) and
#      before render_scale_idx sizes rw/rh,
#   3. render_scale_idx, fxaa_preset, bloom_preset, ssao_preset and
#      taa_enabled are each initialised from the preset exactly once, before
#      the BREAK_TAA getenv line, and no demo_spec field is read after it,
#   4. engine_demo_sync_quality syncs the bloom strength (except the medium
#      slot, which keeps post_process_init's value), then applies
#      BREAK_BLOOM=0, then syncs the SSAO radius and the FXAA threshold,
#   5. it runs at startup after post_process_init/ssao_init/fxaa_init (which
#      reset those values) and again after the FS3 resize fallback re-runs
#      them, and one "spec: effective" line logs the values after the
#      startup sync,
#   6. the F6/F7/F8 keys and the imui Quality panel read the shared demo_*
#      option tables, never a local copy.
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

# Semicolons are masked so a match containing one stays a single list item;
# regexes passed here must not contain a literal ';'.
function(count_matches out_var haystack_var regex)
    string(REPLACE ";" "<semicolon>" haystack "${${haystack_var}}")
    string(REGEX MATCHALL "${regex}" matches "${haystack}")
    list(LENGTH matches count)
    set(${out_var} ${count} PARENT_SCOPE)
endfunction()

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
find_required(pp_init_at "post_process_init(&postfx, render.device, rw, rh);" "post_process_init")
find_required(ssao_init_at "ssao_init(&ssao, render.device, rw, rh);" "ssao_init")
find_required(fxaa_init_at "fxaa_init(&fxaa_sys, render.device, rw, rh);" "fxaa_init")
find_required(startup_sync_at
    "engine_demo_sync_quality(&postfx, &ssao, &fxaa_sys, bloom_preset, ssao_preset, fxaa_preset);"
    "startup quality sync")

require_before(render_init_at select_at "the spec preset is selected before the RHI device exists")
require_before(select_at scale_idx_at "render_scale_idx is initialised before the spec preset is selected")
require_before(scale_idx_at scale_use_at "render_scale is looked up before render_scale_idx comes from the preset")
require_before(scale_idx_at rw_at "rw/rh are sized before render_scale_idx comes from the preset")
foreach(preset_at fxaa_at bloom_at ssao_at taa_at)
    require_before(select_at ${preset_at} "a quality value is initialised before the spec preset is selected")
    require_before(${preset_at} taa_env_at "a quality value comes from the preset after the BREAK_TAA switch")
    require_before(${preset_at} startup_sync_at "a quality value comes from the preset after the startup sync")
endforeach()

string(FIND "${text}" "= demo_spec." last_spec_read_at REVERSE)
string(FIND "${text}" "= (i32)demo_spec." last_spec_cast_read_at REVERSE)
if(last_spec_cast_read_at GREATER last_spec_read_at)
    set(last_spec_read_at ${last_spec_cast_read_at})
endif()
require_before(last_spec_read_at taa_env_at "a demo_spec field is assigned after the BREAK_TAA switch, overriding it")
foreach(field render_scale_index fxaa_preset bloom_preset ssao_preset taa)
    count_matches(field_count text "= (\\(i32\\))?demo_spec\\.${field}[^A-Za-z0-9_]")
    if(NOT field_count EQUAL 1)
        string(APPEND errors "main.c: demo_spec.${field} is assigned ${field_count} times, expected exactly once\n")
    endif()
endforeach()

find_required(effective_log_at "LOG_INFO(\"spec: effective " "startup log of the synced quality values")
require_before(startup_sync_at effective_log_at "the effective quality values are logged before the startup sync")
require_before(taa_env_at effective_log_at "the effective quality values are logged before the BREAK_TAA switch")
count_matches(effective_log_count text "spec: effective ")
if(NOT effective_log_count EQUAL 1)
    string(APPEND errors "main.c: expected one 'spec: effective' log line, found ${effective_log_count}\n")
endif()
require_before(pp_init_at startup_sync_at "post_process_init resets bloom_strength after the startup sync")
require_before(ssao_init_at startup_sync_at "ssao_init resets the radius after the startup sync")
require_before(fxaa_init_at startup_sync_at "fxaa_init resets the threshold after the startup sync")

string(FIND "${text}" "static void engine_demo_sync_quality(" helper_at)
if(helper_at EQUAL -1)
    string(APPEND errors "main.c: missing static helper engine_demo_sync_quality\n")
    set(helper "")
else()
    string(SUBSTRING "${text}" ${helper_at} -1 helper_tail)
    string(FIND "${helper_tail}" "\n}\n" helper_end)
    string(SUBSTRING "${helper_tail}" 0 ${helper_end} helper)
endif()
macro(find_in_helper var needle what)
    string(FIND "${helper}" "${needle}" ${var})
    if(${var} EQUAL -1)
        string(APPEND errors "engine_demo_sync_quality: missing ${what}: ${needle}\n")
    endif()
endmacro()
find_in_helper(guard_at "if (bloom_preset != DEMO_BLOOM_DEFAULT_PRESET)" "medium bloom guard")
find_in_helper(bloom_sync_at "pp->bloom_strength = demo_bloom_strengths[bloom_preset];" "bloom strength sync")
find_in_helper(bloom_env_at "getenv(\"BREAK_BLOOM\")" "BREAK_BLOOM switch")
find_in_helper(bloom_off_at "pp->bloom_strength = 0.0f;" "BREAK_BLOOM=0 effect")
find_in_helper(ssao_sync_at "ssao->radius = demo_ssao_radii[ssao_preset];" "SSAO radius sync")
find_in_helper(fxaa_sync_at "fxaa->threshold = demo_fxaa_thresholds[fxaa_preset];" "FXAA threshold sync")
if(NOT helper MATCHES "if \\(bloom_preset != DEMO_BLOOM_DEFAULT_PRESET\\)[ \t\r\n]+pp->bloom_strength = demo_bloom_strengths\\[bloom_preset\\]")
    string(APPEND errors "engine_demo_sync_quality: the bloom sync is not guarded by the medium-slot check\n")
endif()
require_before(bloom_sync_at bloom_env_at "the bloom preset sync overrides BREAK_BLOOM=0")
require_before(bloom_env_at bloom_off_at "BREAK_BLOOM=0 is not what zeroes the bloom strength")
string(FIND "${text}" "getenv(\"BREAK_BLOOM\")" first_bloom_env_at)
string(FIND "${text}" "getenv(\"BREAK_BLOOM\")" last_bloom_env_at REVERSE)
if(NOT first_bloom_env_at EQUAL last_bloom_env_at)
    string(APPEND errors "main.c: BREAK_BLOOM is read outside engine_demo_sync_quality\n")
endif()

find_required(fs3_pp_at "post_process_init(&postfx, render.device, rw, rh); pp_reinit = true;" "post_process fallback flag")
find_required(fs3_ssao_at "ssao_init(&ssao, render.device, rw, rh); ssao_reinit = true;" "ssao fallback flag")
find_required(fs3_fxaa_at "fxaa_init(&fxaa_sys, render.device, rw, rh); fxaa_reinit = true;" "fxaa fallback flag")
find_required(fs3_sync_at
    "engine_demo_sync_quality(pp_reinit ? &postfx : NULL, ssao_reinit ? &ssao : NULL,"
    "quality sync after the resize fallback")
foreach(fs3_at fs3_pp_at fs3_ssao_at fs3_fxaa_at)
    require_before(${fs3_at} fs3_sync_at "a resize fallback re-init runs after the quality re-sync")
endforeach()
require_before(startup_sync_at fs3_sync_at "the resize fallback sync precedes the startup sync")

count_matches(f6_count text "fxaa_sys\\.threshold = demo_fxaa_thresholds\\[fxaa_preset\\]")
count_matches(f7_count text "postfx\\.bloom_strength = demo_bloom_strengths\\[bloom_preset\\]")
count_matches(f8_count text "ssao\\.radius = demo_ssao_radii\\[ssao_preset\\]")
if(f6_count LESS 2)
    string(APPEND errors "main.c: F6 and the imui FXAA radio must both read demo_fxaa_thresholds (found ${f6_count})\n")
endif()
if(f7_count LESS 1)
    string(APPEND errors "main.c: F7 must read demo_bloom_strengths\n")
endif()
if(f8_count LESS 2)
    string(APPEND errors "main.c: F8 and the imui SSAO slider must both read demo_ssao_radii (found ${f8_count})\n")
endif()
string(REGEX MATCHALL "(fxaa_sys\\.threshold|postfx\\.bloom_strength|ssao\\.radius) = [A-Za-z_][A-Za-z0-9_]*\\["
       table_reads "${text}")
string(REPLACE "[" "" table_reads "${table_reads}")
foreach(read IN LISTS table_reads)
    if(NOT read MATCHES "= demo_(fxaa_thresholds|bloom_strengths|ssao_radii)$")
        string(APPEND errors "main.c: option value read from a local table instead of the shared demo_* one: ${read}\n")
    endif()
endforeach()

if(NOT errors STREQUAL "")
    message(FATAL_ERROR "main spec preset contract failed:\n${errors}")
endif()
message(STATUS "main spec preset contract passed")
