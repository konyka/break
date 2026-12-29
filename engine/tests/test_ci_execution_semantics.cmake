if(POLICY CMP0054)
    cmake_policy(SET CMP0054 NEW)
endif()
if(NOT DEFINED REPO_ROOT)
    message(FATAL_ERROR "REPO_ROOT is required")
endif()
if(NOT DEFINED CI_YML)
    set(CI_YML "${REPO_ROOT}/.github/workflows/ci.yml")
endif()
if(NOT DEFINED ROLLBACK_YML)
    set(ROLLBACK_YML "${REPO_ROOT}/.github/workflows/rollback-drill.yml")
endif()
file(READ "${CI_YML}" ci)
file(READ "${ROLLBACK_YML}" rollback)

function(fail text)
    set_property(GLOBAL APPEND PROPERTY CI_EXECUTION_CONTRACT_FAILURES "${text}")
endfunction()

function(extract_job job out_var)
    set(marker "\n  ${job}:\n")
    string(FIND "${ci}" "${marker}" start)
    if(start EQUAL -1)
        fail("missing job ${job}")
        set(${out_var} "" PARENT_SCOPE)
        return()
    endif()
    string(LENGTH "${marker}" marker_length)
    math(EXPR body_start "${start} + ${marker_length}")
    string(SUBSTRING "${ci}" ${body_start} -1 remainder)
    string(REGEX MATCH "\n  [A-Za-z0-9_-]+:\n" next "${remainder}")
    if(next)
        string(FIND "${remainder}" "${next}" length)
    else()
        set(length -1)
    endif()
    string(SUBSTRING "${remainder}" 0 ${length} body)
    set(${out_var} "${body}" PARENT_SCOPE)
endfunction()

function(extract_step block marker out_var)
    string(FIND "${block}" "\n      ${marker}" start)
    if(start EQUAL -1)
        fail("missing step ${marker}")
        set(${out_var} "" PARENT_SCOPE)
        return()
    endif()
    string(LENGTH "\n      ${marker}" marker_length)
    math(EXPR body_start "${start} + ${marker_length}")
    string(SUBSTRING "${block}" ${body_start} -1 remainder)
    string(REGEX MATCH "\n      - (name|uses):" next "${remainder}")
    if(next)
        string(FIND "${remainder}" "${next}" length)
    else()
        set(length -1)
    endif()
    string(SUBSTRING "${remainder}" 0 ${length} body)
    set(${out_var} "${body}" PARENT_SCOPE)
endfunction()

function(extract_if_block source marker out_var)
    string(FIND "${source}" "${marker}" start)
    if(start EQUAL -1)
        fail("missing conditional ${marker}")
        set(${out_var} "" PARENT_SCOPE)
        return()
    endif()
    string(LENGTH "${marker}" marker_length)
    math(EXPR body_start "${start} + ${marker_length}")
    string(SUBSTRING "${source}" ${body_start} -1 remainder)
    set(scan "${remainder}")
    set(consumed 0)
    set(depth 1)
    while(depth GREATER 0)
        string(REGEX MATCH "(^|\n)[ \t]*(if|endif)[ \t]*\\([^\n]*" directive "${scan}")
        if(directive STREQUAL "")
            fail("unterminated conditional ${marker}")
            set(${out_var} "" PARENT_SCOPE)
            return()
        endif()
        string(FIND "${scan}" "${directive}" directive_start)
        string(LENGTH "${directive}" directive_length)
        math(EXPR directive_end "${directive_start} + ${directive_length}")
        math(EXPR consumed "${consumed} + ${directive_end}")
        if(directive MATCHES "(^|\n)[ \t]*if[ \t]*\\(")
            math(EXPR depth "${depth} + 1")
        else()
            math(EXPR depth "${depth} - 1")
        endif()
        if(depth EQUAL 0)
            math(EXPR body_length "${consumed} - ${directive_length}")
            string(SUBSTRING "${remainder}" 0 ${body_length} body)
            set(${out_var} "${body}" PARENT_SCOPE)
            return()
        endif()
        string(SUBSTRING "${scan}" ${directive_end} -1 scan)
    endwhile()
endfunction()

function(require_order block first second)
    string(FIND "${block}" "${first}" a)
    string(FIND "${block}" "${second}" b)
    if(a EQUAL -1 OR b EQUAL -1 OR a GREATER b)
        fail("step order required: ${first} -> ${second}")
    endif()
endfunction()

function(require_always block marker)
    extract_step("${block}" "${marker}" step)
    string(FIND "${step}" "if: always()" found)
    if(found EQUAL -1)
        fail("${marker} must use if: always()")
    endif()
endfunction()

function(require_lane_semantics job execution_marker emit_marker require_marker)
    extract_job("${job}" block)
    set(upload_marker "- uses: actions/upload-artifact@")
    if(job STREQUAL "lane-benchmark-steam-deck-vk")
        set(upload_marker "- name: Upload receipt")
    endif()
    require_order("${block}" "${execution_marker}" "${emit_marker}")
    require_order("${block}" "${emit_marker}" "${upload_marker}")
    require_order("${block}" "${upload_marker}" "${require_marker}")
    require_always("${block}" "${emit_marker}")
    require_always("${block}" "${upload_marker}")
    require_always("${block}" "${require_marker}")
    extract_step("${block}" "${execution_marker}" execution)
    foreach(required IN ITEMS
            "id: graphics"
            "continue-on-error: true"
            "echo \"rc=\$rc\" >> \"\$GITHUB_OUTPUT\""
            "echo \"skipped=\$skipped\" >> \"\$GITHUB_OUTPUT\""
            "echo \"passed=\$passed\" >> \"\$GITHUB_OUTPUT\"")
        string(FIND "${execution}" "${required}" found)
        if(found EQUAL -1)
            fail("${job}: execution step missing ${required}")
        endif()
    endforeach()
endfunction()

require_lane_semantics(lane-gpu-runtime-linux-gl
    "- name: Test Wayland/OpenGL runtime"
    "- name: Emit evidence receipt"
    "- name: Require executed graphics tests")
require_lane_semantics(lane-gpu-runtime-linux-vk
    "- name: Test Wayland/Vulkan graphics"
    "- name: Emit evidence receipt"
    "- name: Require executed graphics tests")
require_lane_semantics(lane-validation-linux-vk
    "- name: Run Wayland graphics under validation layers"
    "- name: Emit evidence receipt"
    "- name: Require executed graphics tests")
require_lane_semantics(lane-benchmark-linux-vk
    "- name: Run Wayland benchmark"
    "- name: Emit benchmark receipt"
    "- name: Require executed benchmark")
require_lane_semantics(lane-benchmark-steam-deck-vk
    "- name: Run Wayland GPU suite and benchmark"
    "- name: Emit benchmark receipt"
    "- name: Require executed real-GPU benchmark")

extract_job(lane-benchmark-linux-vk benchmark)
foreach(required IN ITEMS
        "CMAKE_C_COMPILER=clang-18"
        "CMAKE_CXX_COMPILER=clang++-18"
        "CMAKE_AR=/usr/bin/llvm-ar-18"
        "CMAKE_RANLIB=/usr/bin/llvm-ranlib-18"
        "CMAKE_EXE_LINKER_FLAGS=\"-fuse-ld=lld-18\""
        "CMAKE_BUILD_TYPE=Release")
    string(FIND "${benchmark}" "${required}" found)
    if(found EQUAL -1)
        fail("benchmark Clang/LLD pair is incomplete: ${required}")
    endif()
endforeach()
file(READ "${REPO_ROOT}/engine/toolchain-clang-linux.cmake" clang_toolchain)
foreach(required IN ITEMS "set(CMAKE_C_COMPILER clang)" "set(CMAKE_CXX_COMPILER clang++)"
        "set(CMAKE_LINKER lld)" "set(CMAKE_EXE_LINKER_FLAGS_INIT \"-fuse-ld=lld\")")
    string(FIND "${clang_toolchain}" "${required}" found)
    if(found EQUAL -1)
        fail("Clang/LLD toolchain is incomplete: ${required}")
    endif()
endforeach()

extract_job(lane-headless-windows-asan windows_asan)
foreach(required IN ITEMS
        "CMAKE_C_FLAGS=\"-fsanitize=address -fno-omit-frame-pointer\""
        "CMAKE_CXX_FLAGS=\"-fsanitize=address -fno-omit-frame-pointer\""
        "Copy the ASan runtime DLLs next to the tests")
    string(FIND "${windows_asan}" "${required}" found)
    if(found EQUAL -1)
        fail("Windows ASan lane missing ${required}")
    endif()
endforeach()

extract_job(lane-headless-windows-msvc windows_msvc)
foreach(required IN ITEMS "error C[0-9]+" "fatal error" "error LNK[0-9]+")
    string(FIND "${windows_msvc}" "${required}" found)
    if(found EQUAL -1)
        fail("Windows MSVC diagnostics must expose ${required}")
    endif()
endforeach()

foreach(macos_job IN ITEMS lane-native-surface-cocoa lane-gpu-runtime-macos-metal ios-metal-build)
    extract_job("${macos_job}" macos_block)
    string(FIND "${macos_block}" "runs-on: macos-15" found)
    if(found EQUAL -1)
        fail("${macos_job} must use the supported arm64 macos-15 runner")
    endif()
    if(macos_block MATCHES "macos-14|macos-15-intel")
        fail("${macos_job} changed its retired label or arm64 architecture")
    endif()
endforeach()
string(FIND "${ci}" "runs-on: macos-14" retired_label)
if(NOT retired_label EQUAL -1)
    fail("workflow retains unsupported macos-14 runner")
endif()
foreach(xcode_job IN ITEMS lane-gpu-runtime-macos-metal ios-metal-build)
    extract_job("${xcode_job}" xcode_block)
    string(FIND "${xcode_block}" "sudo xcode-select -s /Applications/Xcode_16.4.app/Contents/Developer && xcodebuild -version" found)
    if(found EQUAL -1)
        fail("${xcode_job} must select official macos-15 Xcode 16.4 and print its version")
    endif()
    if(xcode_block MATCHES "Xcode_15\\.4\\.app")
        fail("${xcode_job} retains Xcode 15.4, which is absent from macos-15")
    endif()
endforeach()
file(READ "${REPO_ROOT}/engine/external/locked_dependencies.json" locked_dependencies)
foreach(required_pin IN ITEMS "CI pin 16.4" "/Applications/Xcode_16.4.app")
    string(FIND "${locked_dependencies}" "${required_pin}" found)
    if(found EQUAL -1)
        fail("locked_dependencies.json is not synchronized with the CI Xcode pin: ${required_pin}")
    endif()
endforeach()

extract_job(lane-benchmark-steam-deck-vk deck)
foreach(marker IN ITEMS "- name: Emit benchmark receipt" "- name: Require executed real-GPU benchmark")
    extract_step("${deck}" "${marker}" step)
    foreach(required IN ITEMS
            "source hardware.env"
            "check_steam_deck_hardware.cmake"
            "DECK_EXPECTED_VENDOR_ID"
            "DECK_EXPECTED_DEVICE_ID")
        string(FIND "${step}" "${required}" found)
        if(found EQUAL -1)
            fail("Steam Deck ${marker} missing ${required}")
        endif()
    endforeach()
    if(marker STREQUAL "- name: Require executed real-GPU benchmark")
        set(hardware_test "test \"\$hardware_ok\" = \"true\"")
    else()
        set(hardware_test "[ \"\$hardware_ok\" = \"true\" ]")
    endif()
    string(FIND "${step}" "${hardware_test}" hardware_found)
    if(hardware_found EQUAL -1)
        fail("Steam Deck ${marker} does not enforce hardware_ok")
    endif()
endforeach()

extract_job(lane-proton proton)
foreach(required IN ITEMS
        "exit 77"
        "id: steamrt"
        "continue-on-error: true"
        "if [ \"\${{ steps.steamrt.outcome }}\" = \"success\" ]; then lvl=HEADLESS; else lvl=UNAVAILABLE; fi")
    string(FIND "${proton}" "${required}" found)
    if(found EQUAL -1)
        fail("Proton missing ${required}")
    endif()
endforeach()

foreach(required IN ITEMS
        "TAG: \${{ inputs.tag }}"
        "ref: \${{ env.TAG }}"
        "git tag -v \"\$TAG\""
        "supported tag \$TAG")
    string(FIND "${rollback}" "${required}" found)
    if(found EQUAL -1)
        fail("rollback missing safe env usage ${required}")
    endif()
endforeach()
foreach(forbidden IN ITEMS
        "tag=\"\${{ inputs.tag }}\""
        "git tag -v \"\${{ inputs.tag }}\""
        "supported tag \${{ inputs.tag }}")
    string(FIND "${rollback}" "${forbidden}" found)
    if(NOT found EQUAL -1)
        fail("rollback retains direct expression in shell: ${forbidden}")
    endif()
endforeach()
string(FIND "${rollback}" "- name: Validate supported rollback tag" validate)
string(FIND "${rollback}" "- uses: actions/checkout" checkout)
if(validate EQUAL -1 OR checkout EQUAL -1 OR validate GREATER checkout)
    fail("rollback validation must precede checkout")
endif()

# The arm64 lane installs arm64 graphics development packages on a runner that
# already carries amd64 mesa. The image's amd64 libelf1t64 can be an older point
# release than the one the ports archive still serves, and multiarch then refuses
# mesa-libgallium:arm64. Pinning arm64 to the image's amd64 version fails once
# ports drops that version (2026-11-26: image 0.190-1.1ubuntu0.1, ports only
# ...0.2). The lane must take the version from the arm64 candidate, install both
# architectures at that version, and do so before libgl-dev:arm64 et al.
extract_job("lane-cross-aarch64-linux" aarch64_block)
string(FIND "${aarch64_block}" "apt-cache policy libelf1t64:arm64" aarch64_candidate)
string(FIND "${aarch64_block}" "\"libelf1t64=\${elf_version}\"" aarch64_pin_amd64)
string(FIND "${aarch64_block}" "\"libelf1t64:arm64=\${elf_version}\"" aarch64_pin_arm64)
string(FIND "${aarch64_block}" "libgl-dev:arm64" aarch64_graphics)
string(FIND "${aarch64_block}" "dpkg-query -W -f='\${Version}' libelf1t64" aarch64_image_pin)
if(aarch64_candidate EQUAL -1)
    fail("arm64 lane must take the libelf1t64 version from the arm64 candidate")
endif()
if(aarch64_pin_amd64 EQUAL -1 OR aarch64_pin_arm64 EQUAL -1)
    fail("arm64 lane must install libelf1t64 on both architectures at the candidate version")
endif()
if(NOT aarch64_image_pin EQUAL -1)
    fail("arm64 lane must not pin libelf1t64 to the image's installed amd64 version")
endif()
if(aarch64_graphics EQUAL -1)
    fail("arm64 lane must still install libgl-dev:arm64")
endif()
if(aarch64_candidate GREATER aarch64_pin_arm64 OR aarch64_pin_arm64 GREATER aarch64_graphics)
    fail("arm64 libelf1t64 alignment must precede the graphics development install")
endif()

file(READ "${REPO_ROOT}/engine/CMakeLists.txt" engine_cmake)
extract_if_block("${engine_cmake}" "if(ENGINE_BUILD_FUZZ_SMOKE)" fuzz_smoke_block)
string(FIND "${fuzz_smoke_block}" "add_test(NAME fuzz_core_app_identity_shared_smoke" identity_smoke_add)
string(FIND "${fuzz_smoke_block}" "set_tests_properties(fuzz_core_app_identity_shared_smoke" identity_smoke_properties)
if(identity_smoke_add EQUAL -1)
    fail("fuzz_core_app_identity_shared_smoke add_test must be inside ENGINE_BUILD_FUZZ_SMOKE")
endif()
if(identity_smoke_properties EQUAL -1)
    fail("fuzz_core_app_identity_shared_smoke properties must be inside ENGINE_BUILD_FUZZ_SMOKE")
endif()
string(REGEX MATCHALL "add_test\\(NAME fuzz_core_app_identity_shared_smoke" identity_smoke_add_all "${engine_cmake}")
string(REGEX MATCHALL "set_tests_properties\\(fuzz_core_app_identity_shared_smoke" identity_smoke_properties_all "${engine_cmake}")
list(LENGTH identity_smoke_add_all identity_smoke_add_count)
list(LENGTH identity_smoke_properties_all identity_smoke_properties_count)
if(NOT identity_smoke_add_count EQUAL 1)
    fail("fuzz_core_app_identity_shared_smoke must have exactly one add_test registration")
endif()
if(NOT identity_smoke_properties_count EQUAL 1)
    fail("fuzz_core_app_identity_shared_smoke must have exactly one set_tests_properties registration")
endif()

foreach(job IN ITEMS lane-headless-linux-gcc-asan lane-headless-windows-msvc lane-headless-windows-mingw)
    extract_job("${job}" fuzz_job)
    if(job STREQUAL "lane-headless-linux-gcc-asan")
        set(fuzz_step_marker "- name: Fuzz smoke (ASan/UBSan)")
    else()
        set(fuzz_step_marker "- name: Build fuzz targets")
    endif()
    extract_step("${fuzz_job}" "${fuzz_step_marker}" fuzz_step)
    foreach(fuzz_target IN ITEMS fuzz_core_app_identity_shared fuzz_physics_replay_context
            fuzz_core_app_character_prediction fuzz_projectile_replica fuzz_break_xml)
        string(FIND "${fuzz_step}" "${fuzz_target}" fuzz_target_offset)
        if(fuzz_target_offset EQUAL -1)
            fail("${job}: explicit fuzz build list must include ${fuzz_target}")
        endif()
    endforeach()
endforeach()

string(REGEX MATCHALL "add_test\\(NAME fuzz_projectile_replica_smoke" replica_smoke_registration "${engine_cmake}")
list(LENGTH replica_smoke_registration replica_smoke_count)
if(NOT replica_smoke_count EQUAL 1)
    fail("fuzz_projectile_replica_smoke must have exactly one registration")
endif()
if(NOT engine_cmake MATCHES "set_tests_properties\\(fuzz_projectile_replica_smoke[^)]*fuzz;network;combat")
    fail("fuzz_projectile_replica_smoke must retain fuzz;network;combat labels")
endif()

extract_job("snowflake-replication-macos" snowflake_job)
extract_step("${snowflake_job}" "- name: Test Snowflake replication and real socket loopback" snowflake_step)
string(FIND "${snowflake_step}" "test_core_app_network_combat" snowflake_combat)
if(snowflake_combat EQUAL -1)
    fail("snowflake-replication-macos must execute the real combat client/server scenario")
endif()
string(FIND "${snowflake_step}" "test_core_app_network_combat_projectile" snowflake_projectile)
if(snowflake_projectile EQUAL -1)
    fail("snowflake-replication-macos must execute the real delayed projectile scenario")
endif()
string(FIND "${snowflake_step}" "test_core_app_network_combat_projectile_drop" snowflake_projectile_drop)
if(snowflake_projectile_drop EQUAL -1)
    fail("snowflake-replication-macos must execute the real projectile damage drop scenario")
endif()
string(FIND "${snowflake_step}" "test_core_app_network_combat_projectile_lifecycle" snowflake_projectile_lifecycle)
if(snowflake_projectile_lifecycle EQUAL -1)
    fail("snowflake-replication-macos must execute the real projectile receiver lifecycle scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_combat_origin_tamper|" snowflake_origin_tamper)
if(snowflake_origin_tamper EQUAL -1)
    fail("snowflake-replication-macos must execute the real hitscan server firing origin scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_combat_projectile_origin_tamper|"
    snowflake_projectile_origin_tamper)
if(snowflake_projectile_origin_tamper EQUAL -1)
    fail("snowflake-replication-macos must execute the real projectile server firing origin scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_combat_spread|" snowflake_combat_spread)
if(snowflake_combat_spread EQUAL -1)
    fail("snowflake-replication-macos must execute the real hitscan weapon spread scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_combat_projectile_spread|"
    snowflake_projectile_spread)
if(snowflake_projectile_spread EQUAL -1)
    fail("snowflake-replication-macos must execute the real projectile weapon spread scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_combat_projectile_spread_tamper|"
    snowflake_projectile_spread_tamper)
if(snowflake_projectile_spread_tamper EQUAL -1)
    fail("snowflake-replication-macos must execute the real projectile spread server-direction scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_input_fire_spread|"
    snowflake_remote_fire_spread)
if(snowflake_remote_fire_spread EQUAL -1)
    fail("snowflake-replication-macos must execute the production remote fire spread scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_input_fire_spread_jump|"
    snowflake_remote_fire_spread_jump)
if(snowflake_remote_fire_spread_jump EQUAL -1)
    fail("snowflake-replication-macos must execute the production remote fire in-air spread scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_input_fire_vehicle|"
    snowflake_remote_fire_vehicle)
if(snowflake_remote_fire_vehicle EQUAL -1)
    fail("snowflake-replication-macos must execute the production occupant fire scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_input_revive|"
    snowflake_remote_revive)
if(snowflake_remote_revive EQUAL -1)
    fail("snowflake-replication-macos must execute the production remote revive scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_input_fire_sequence|"
    snowflake_remote_fire_sequence)
if(snowflake_remote_fire_sequence EQUAL -1)
    fail("snowflake-replication-macos must execute the production remote spread sequence")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_input_fire_crouch|"
    snowflake_remote_fire_crouch)
if(snowflake_remote_fire_crouch EQUAL -1)
    fail("snowflake-replication-macos must execute the production crouch spread scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_combat_revive|" snowflake_combat_revive)
if(snowflake_combat_revive EQUAL -1)
    fail("snowflake-replication-macos must execute the real server revive scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_level_user_move|"
    snowflake_remote_level_user_move)
if(snowflake_remote_level_user_move EQUAL -1)
    fail("snowflake-replication-macos must execute the production level-user movement scenario")
endif()
string(FIND "${snowflake_step}" "|test_core_app_network_remote_level_user_item|"
    snowflake_remote_level_user_item)
if(snowflake_remote_level_user_item EQUAL -1)
    fail("snowflake-replication-macos must execute the production level-user item scenario")
endif()
string(FIND "${snowflake_step}" "test_core_app_network_prediction_context" snowflake_prediction_context)
if(snowflake_prediction_context EQUAL -1)
    fail("snowflake-replication-macos must execute the real replay collision context scenario")
endif()
string(FIND "${snowflake_step}" "test_core_app_network_character_prediction" snowflake_character_prediction)
if(snowflake_character_prediction EQUAL -1)
    fail("snowflake-replication-macos must execute real character correction and replay")
endif()
foreach(voice_test IN ITEMS test_core_app_network_remote_voice_mix
        test_core_app_network_remote_voice_upload test_core_app_network_remote_voice_uplink
        test_core_app_network_remote_voice_server test_core_app_network_remote_voice_server_playback
        test_core_app_network_remote_voice_server_null
        test_core_app_network_remote_voice_playback test_core_app_network_remote_voice_playback_null
        test_core_app_remote_voice_playback_unit test_core_app_remote_voice_options)
    string(FIND "${snowflake_step}" "|${voice_test}|" voice_offset)
    if(voice_offset EQUAL -1)
        fail("snowflake-replication-macos must execute ${voice_test}")
    endif()
endforeach()
foreach(identity_test IN ITEMS test_core_app_network_world_prediction_identity_self_only
        test_core_app_network_world_reliable_prediction_identity_self_only
        test_core_app_network_world_identity test_core_app_network_world_identity_reliable
        test_core_app_network_aspect_identity test_core_app_network_remote_combat_aspect_identity
        test_core_app_network_remote_projectile_production_aspect_identity)
    string(FIND "${snowflake_step}" "|${identity_test}|" identity_offset)
    if(identity_offset EQUAL -1)
        fail("snowflake-replication-macos must execute ${identity_test}")
    endif()
endforeach()
foreach(remote_test IN ITEMS test_core_app_network_remote_auth test_core_app_network_remote_world
        test_core_app_network_remote_projectile test_core_app_network_remote_combat
        test_core_app_remote_aspect test_core_app_network_remote_combat_aspect
        test_core_app_network_remote_projectile_production
        test_core_app_network_remote_projectile_production_reload
        test_core_app_network_remote_projectile_production_inflight
        test_core_app_network_remote_projectile_production_lethal
        test_core_app_remote_input
        test_core_app_network_remote_input_fire
        test_core_app_network_remote_input_fire_peer
        test_core_app_network_remote_input_fire_reload
        test_core_app_network_remote_input_fire_timeout
        test_core_app_network_remote_input_fire_eof
        test_core_app_network_remote_input_fire_trace_sent
        test_core_app_network_remote_input_fire_stale
        test_core_app_network_remote_input_fire_zero_frame
        test_core_app_network_remote_aspect_level
        test_core_app_network_remote_auto_fire
        test_core_app_network_remote_vehicle_view
        test_core_app_network_remote_client_view
        test_core_app_network_remote_client_view_shared_psk)
    string(FIND "${snowflake_step}" "${remote_test}" remote_offset)
    if(remote_offset EQUAL -1)
        fail("snowflake-replication-macos must execute ${remote_test}")
    endif()
endforeach()
foreach(remote_count IN ITEMS "Total Tests: 85" "0 tests failed out of 85")
    string(FIND "${snowflake_step}" "${remote_count}" remote_count_offset)
    if(remote_count_offset EQUAL -1)
        fail("snowflake-replication-macos registration/execution count must be 85")
    endif()
endforeach()

foreach(macos_job IN ITEMS lane-native-surface-cocoa lane-gpu-runtime-macos-metal
        snowflake-replication-macos)
    extract_job("${macos_job}" macos_block)
    string(FIND "${macos_block}" "\n    env:\n      TMPDIR: /tmp\n" macos_tmpdir)
    if(macos_tmpdir EQUAL -1)
        fail("${macos_job} must set TMPDIR=/tmp for bounded test paths")
    endif()
endforeach()

get_property(failure_lines GLOBAL PROPERTY CI_EXECUTION_CONTRACT_FAILURES)
if(failure_lines)
    string(REPLACE ";" "\n" failures "${failure_lines}")
    message(FATAL_ERROR "CI execution semantics contract failed:\n${failures}\n")
endif()
message(STATUS "CI execution semantics contract OK")
