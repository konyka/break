foreach(var ENGINE_CMAKE CORE_APP NETWORK_ENABLED CRASH_ENABLED CONTRACT_BUILD_ROOT
        NESTED_ENGINE_RHI_BACKEND NESTED_CMAKE_GENERATOR NESTED_CMAKE_C_COMPILER)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()

set_property(GLOBAL PROPERTY CORE_APP_CONTRACT_ERRORS "")

function(record_error text)
    get_property(errors GLOBAL PROPERTY CORE_APP_CONTRACT_ERRORS)
    string(APPEND errors "${text}\n")
    set_property(GLOBAL PROPERTY CORE_APP_CONTRACT_ERRORS "${errors}")
endfunction()

function(contract_skip reason)
    get_property(errors GLOBAL PROPERTY CORE_APP_CONTRACT_ERRORS)
    if(NOT errors STREQUAL "")
        message(FATAL_ERROR "core_app contract failed before skip:\n${errors}")
    endif()
    message(STATUS "UNVERIFIED: core_app symbol scan skipped: ${reason}")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
        cmake_language(EXIT 77)
    endif()
    message(FATAL_ERROR "UNVERIFIED: ${reason}; this CMake cannot emit skip code 77")
endfunction()

function(expect_exit name expected)
    set(working_directory_args)
    if(DEFINED contract_working_directory)
        set(working_directory_args WORKING_DIRECTORY "${contract_working_directory}")
    endif()
    execute_process(
        COMMAND "${CORE_APP}" ${ARGN}
        ${working_directory_args}
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err
        TIMEOUT 10)
    set_property(GLOBAL PROPERTY CORE_APP_LAST_RC "${rc}")
    set_property(GLOBAL PROPERTY CORE_APP_LAST_OUT "${out}")
    set_property(GLOBAL PROPERTY CORE_APP_LAST_ERR "${err}")
    if(NOT "${rc}" STREQUAL "${expected}")
        record_error("${name}: exit=${rc}, want=${expected}; stdout=${out}; stderr=${err}")
    endif()
endfunction()

function(expect_last_error name pattern)
    get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
    if(NOT "${err}" MATCHES "${pattern}")
        record_error("${name}: stderr did not match '${pattern}': ${err}")
    endif()
endfunction()

function(expect_runtime_failed name)
    expect_exit(${name} 2 ${ARGN})
    expect_last_error(${name}_failed "runtime returned FAILED")
    get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
    if("${err}" MATCHES "runtime returned INVALID|unknown or malformed argument|invalid --|requires |unavailable in this build")
        record_error("${name}: legal input took a CLI/INVALID path: ${err}")
    endif()
endfunction()

get_filename_component(engine_source_dir "${ENGINE_CMAKE}" DIRECTORY)
set(nested_toolchain_defs "-DCMAKE_C_COMPILER=${NESTED_CMAKE_C_COMPILER}")
foreach(cache_var Vulkan_LIBRARY Vulkan_INCLUDE_DIR SHADERC_LIB SHADERC_INCLUDE_DIR)
    if(DEFINED ${cache_var} AND NOT "${${cache_var}}" STREQUAL "")
        list(APPEND nested_toolchain_defs "-D${cache_var}=${${cache_var}}")
    endif()
endforeach()
file(READ "${ENGINE_CMAKE}" cmake_text)
if(NOT cmake_text MATCHES "engine_link_rhi_backend\\(core_app\\)")
    record_error("core_app does not use engine_link_rhi_backend")
endif()
file(REMOVE_RECURSE "${CONTRACT_BUILD_ROOT}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -G "${NESTED_CMAKE_GENERATOR}"
        -S "${engine_source_dir}" -B "${CONTRACT_BUILD_ROOT}"
        -DENGINE_BUILD_TESTS=OFF -DENGINE_ENABLE_IPO=OFF
        -DENGINE_RHI_BACKEND=${NESTED_ENGINE_RHI_BACKEND} -DBREAK_ENABLE_SNOWFLAKE=OFF
        -DBREAK_ENABLE_CRASH=${CRASH_ENABLED} -DCORE_APP_ENABLE_NETWORK=${NETWORK_ENABLED}
        ${nested_toolchain_defs}
    RESULT_VARIABLE configure_rc
    OUTPUT_VARIABLE configure_out
    ERROR_VARIABLE configure_err
    TIMEOUT 120)
if(NOT configure_rc EQUAL 0)
    record_error("no-tests target/scope configure failed: ${configure_out}${configure_err}")
else()
    file(STRINGS "${CONTRACT_BUILD_ROOT}/CMakeCache.txt" generator_line
        REGEX "^CMAKE_GENERATOR:INTERNAL=")
    if(NOT "${generator_line}" STREQUAL "CMAKE_GENERATOR:INTERNAL=${NESTED_CMAKE_GENERATOR}")
        record_error("nested generator '${generator_line}' did not follow parent '${NESTED_CMAKE_GENERATOR}'")
    endif()
    file(STRINGS "${CONTRACT_BUILD_ROOT}/CMakeCache.txt" c_compiler_line
        REGEX "^CMAKE_C_COMPILER:[^=]*=")
    list(LENGTH c_compiler_line c_compiler_count)
    if(NOT c_compiler_count EQUAL 1)
        record_error("nested C compiler cache entries=${c_compiler_count}, expected exactly one")
    else()
        string(REGEX REPLACE "^[^=]*=" "" actual_c_compiler "${c_compiler_line}")
        get_filename_component(actual_c_compiler_real "${actual_c_compiler}" REALPATH)
        get_filename_component(expected_c_compiler_real "${NESTED_CMAKE_C_COMPILER}" REALPATH)
        if(NOT actual_c_compiler_real STREQUAL expected_c_compiler_real)
            record_error("nested C compiler '${actual_c_compiler_real}' did not follow real parent '${expected_c_compiler_real}'")
        endif()
    endif()
endif()

expect_exit(help 0 --help)
get_property(help_out GLOBAL PROPERTY CORE_APP_LAST_OUT)
if(NOT help_out MATCHES "--combat-projectile")
    record_error("help does not list --combat-projectile: ${help_out}")
endif()
if(NOT help_out MATCHES "--combat-projectile-damage-drop-per-meter")
    record_error("help does not list --combat-projectile-damage-drop-per-meter: ${help_out}")
endif()
if(NOT help_out MATCHES "--combat-projectile-damage-drop-min-distance")
    record_error("help does not list --combat-projectile-damage-drop-min-distance: ${help_out}")
endif()
if(NOT help_out MATCHES "--combat-weapon-spread")
    record_error("help does not list --combat-weapon-spread: ${help_out}")
endif()
if(NOT help_out MATCHES "--combat-weapon-spread-seed")
    record_error("help does not list --combat-weapon-spread-seed: ${help_out}")
endif()
if(NOT help_out MATCHES "--combat-auto-revive")
    record_error("help does not list --combat-auto-revive: ${help_out}")
endif()
if(NETWORK_TRANSPORT)
    if(NOT help_out MATCHES "--world-identity")
        record_error("help does not list --world-identity: ${help_out}")
    endif()
endif()
if(NOT help_out MATCHES "--movie PATH")
    record_error("help does not list --movie: ${help_out}")
endif()
if(NOT help_out MATCHES "--ai-occupancy-steering")
    record_error("help does not list --ai-occupancy-steering: ${help_out}")
endif()
if(NOT help_out MATCHES "--environment-shake X,Y,Z")
    record_error("help does not list --environment-shake: ${help_out}")
endif()
if(NOT help_out MATCHES "--environment-shake-radius R")
    record_error("help does not list --environment-shake-radius: ${help_out}")
endif()
if(NOT help_out MATCHES "--environment-shake-amount A")
    record_error("help does not list --environment-shake-amount: ${help_out}")
endif()
set(shake_scenario "${CONTRACT_BUILD_ROOT}/environment-shake-order.scenario")
file(WRITE "${shake_scenario}" "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 key w 1\n12 quit\n")
set(shake_common
    --assets "${engine_source_dir}/assets/core_app" --scenario "${shake_scenario}"
    --render record --audio record --fixed-step)
expect_exit(environment_shake_script_default 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-script-default.trace"
    --environment-shake 0,0,0)
expect_exit(environment_shake_before 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-before.trace"
    --environment-shake-radius 15 --environment-shake 0,0,0)
expect_exit(environment_shake_after 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-after.trace"
    --environment-shake 0,0,0 --environment-shake-radius 15)
expect_exit(environment_shake_standalone 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-standalone.trace"
    --environment-shake-radius 15)
expect_exit(environment_shake_amount 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-amount.trace"
    --environment-shake 0,0,0 --environment-shake-amount 0.2)
expect_exit(environment_shake_zero_radius 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-zero-radius.trace"
    --environment-shake 0,0,0 --environment-shake-radius 0)
expect_exit(environment_shake_zero_amount 0 ${shake_common}
    --trace "${CONTRACT_BUILD_ROOT}/shake-zero-amount.trace"
    --environment-shake 0,0,0 --environment-shake-amount 0)
if(EXISTS "${CONTRACT_BUILD_ROOT}/shake-script-default.trace" AND
   EXISTS "${CONTRACT_BUILD_ROOT}/shake-before.trace" AND
   EXISTS "${CONTRACT_BUILD_ROOT}/shake-after.trace" AND
   EXISTS "${CONTRACT_BUILD_ROOT}/shake-standalone.trace" AND
   EXISTS "${CONTRACT_BUILD_ROOT}/shake-amount.trace" AND
   EXISTS "${CONTRACT_BUILD_ROOT}/shake-zero-radius.trace" AND
   EXISTS "${CONTRACT_BUILD_ROOT}/shake-zero-amount.trace")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-script-default.trace" shake_default_views REGEX "event=view ")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-before.trace" shake_before_views REGEX "event=view ")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-after.trace" shake_after_views REGEX "event=view ")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-standalone.trace" shake_standalone_views REGEX "event=view ")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-amount.trace" shake_amount_views REGEX "event=view ")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-zero-radius.trace" shake_zero_radius_views REGEX "event=view ")
    file(STRINGS "${CONTRACT_BUILD_ROOT}/shake-zero-amount.trace" shake_zero_amount_views REGEX "event=view ")
    foreach(shake_views IN ITEMS
            shake_default_views shake_before_views shake_after_views
            shake_standalone_views shake_amount_views shake_zero_radius_views
            shake_zero_amount_views)
        list(LENGTH ${shake_views} shake_view_count)
        if(NOT shake_view_count EQUAL 11)
            record_error("${shake_views} did not contain 11 view records: ${shake_view_count}")
        endif()
    endforeach()
    if(NOT "${shake_before_views}" STREQUAL "${shake_after_views}")
        record_error("environment shake radius depends on option order")
    endif()
    if(NOT "${shake_before_views}" STREQUAL "${shake_standalone_views}")
        record_error("environment shake standalone radius does not use the origin")
    endif()
    if("${shake_before_views}" STREQUAL "${shake_default_views}")
        record_error("environment shake CLI radius 15 was overwritten by the script default")
    endif()
    if("${shake_amount_views}" STREQUAL "${shake_default_views}")
        record_error("environment shake CLI amount 0.2 was overwritten by the script default")
    endif()
    if("${shake_zero_radius_views}" STREQUAL "${shake_default_views}")
        record_error("environment shake explicit zero radius was overwritten by the script default")
    endif()
    if("${shake_zero_amount_views}" STREQUAL "${shake_default_views}")
        record_error("environment shake explicit zero amount was overwritten by the script default")
    endif()
    if(NOT "${shake_zero_radius_views}" STREQUAL "${shake_zero_amount_views}")
        record_error("environment shake zero radius does not match the zero-amount trajectory")
    endif()
else()
    record_error("environment shake traces were not created")
endif()


if(NETWORK_TRANSPORT)
    expect_exit(spread_without_combat 2 --combat-weapon-spread)
    expect_last_error(spread_without_combat "--combat-weapon-spread requires --combat")
    expect_exit(spread_seed_without_spread 2 --combat-weapon-spread-seed 3)
    expect_last_error(spread_seed_without_spread
        "--combat-weapon-spread-seed requires --combat-weapon-spread")
    expect_exit(spread_seed_rejects_tail 2 --combat-weapon-spread-seed 3x)
    expect_last_error(spread_seed_rejects_tail "invalid --combat-weapon-spread-seed value")
    expect_exit(spread_seed_rejects_negative 2 --combat-weapon-spread-seed=-1)
    expect_last_error(spread_seed_rejects_negative "invalid --combat-weapon-spread-seed value")
    expect_exit(spread_seed_rejects_overflow 2 --combat-weapon-spread-seed=18446744073709551616)
    expect_last_error(spread_seed_rejects_overflow "invalid --combat-weapon-spread-seed value")
    expect_exit(spread_seed_rejects_plus 2 --combat-weapon-spread-seed=+3)
    expect_last_error(spread_seed_rejects_plus "invalid --combat-weapon-spread-seed value")
    expect_exit(spread_seed_missing_value 2 --combat-weapon-spread-seed)
    expect_last_error(spread_seed_missing_value "invalid --combat-weapon-spread-seed value")
    expect_exit(combat_projectile_without_combat 2 --combat-projectile)
    expect_last_error(combat_projectile_without_combat "--combat-projectile requires --combat")
    expect_exit(combat_projectile_without_aspect 2 --network --combat --combat-projectile)
    expect_last_error(combat_projectile_without_aspect "--combat requires --network --aspect-replication")
    expect_exit(drop_requires_projectile 2 --combat-projectile-damage-drop-per-meter 1)
    expect_last_error(drop_requires_projectile
        "--combat-projectile-damage-drop requires --combat-projectile")
    expect_exit(drop_rejects_nan 2 --combat-projectile-damage-drop-per-meter NaN)
    expect_last_error(drop_rejects_nan
        "invalid --combat-projectile-damage-drop-per-meter value")
    expect_exit(drop_rejects_inf 2 --combat-projectile-damage-drop-min-distance=inf)
    expect_last_error(drop_rejects_inf
        "invalid --combat-projectile-damage-drop-min-distance value")
    expect_exit(drop_rejects_tail 2 --combat-projectile-damage-drop-per-meter 1x)
    expect_last_error(drop_rejects_tail
        "invalid --combat-projectile-damage-drop-per-meter value")
    expect_exit(drop_rejects_overflow 2 --combat-projectile-damage-drop-min-distance 1e30)
    expect_last_error(drop_rejects_overflow
        "invalid --combat-projectile-damage-drop-min-distance value")
    expect_exit(drop_missing_value 2 --combat-projectile-damage-drop-min-distance)
    expect_last_error(drop_missing_value
        "invalid --combat-projectile-damage-drop-min-distance value")
else()
    expect_exit(spread_unavailable 2 --combat-weapon-spread)
    expect_last_error(spread_unavailable "--combat-weapon-spread is unavailable in this build")
    expect_exit(combat_projectile_unavailable 2 --combat-projectile)
    expect_last_error(combat_projectile_unavailable "--combat-projectile is unavailable in this build")
    expect_exit(drop_unavailable 2 --combat-projectile-damage-drop-per-meter=1)
    expect_last_error(drop_unavailable
        "--combat-projectile-damage-drop is unavailable in this build")
endif()
if(NOT help_out MATCHES "Usage: core_app")
    record_error("help did not describe the real executable: ${help_out}")
endif()
if(NOT help_out MATCHES "--crash-context DIR")
    record_error("help does not list --crash-context DIR: ${help_out}")
endif()

set(crash_cli_work "${CONTRACT_BUILD_ROOT}/crash-cli")
set(crash_scenario "${crash_cli_work}/valid.scenario")
file(MAKE_DIRECTORY "${crash_cli_work}")
file(WRITE "${crash_scenario}"
    "core-app-scenario 1\n"
    "seed 12648430\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "1 key w 1\n"
    "3 quit\n")
expect_exit(crash_context_missing_value 2 --crash-context)
expect_last_error(crash_context_missing_value "--crash-context requires a nonempty directory")
expect_exit(crash_context_empty_value 2 --crash-context=)
expect_last_error(crash_context_empty_value "--crash-context requires a nonempty directory")
set(crash_validation_root "${crash_cli_work}/validation-spool")
if(CRASH_ENABLED)
    expect_exit(crash_context_after_other_validation 2
        --crash-context "${crash_validation_root}" --frames 0)
    expect_last_error(crash_context_after_other_validation "--frames requires a positive 32-bit integer")
    if(EXISTS "${crash_validation_root}")
        record_error("argument validation created a crash spool before rejecting --frames")
    endif()
    set(crash_invalid_root "${crash_cli_work}/not-a-directory")
    file(WRITE "${crash_invalid_root}" "not a directory\n")
    set(crash_invalid_trace "${crash_cli_work}/invalid.trace")
    expect_exit(crash_context_invalid_root 2
        --render=record --audio=record --fixed-step
        --assets "${engine_source_dir}/assets/core_app" --scenario "${crash_scenario}"
        --trace "${crash_invalid_trace}" --crash-context "${crash_invalid_root}")
    expect_last_error(crash_context_invalid_root "could not start --crash-context")
    if(EXISTS "${crash_invalid_trace}")
        record_error("an invalid crash root reached core_app_run and created a trace")
    endif()
else()
    expect_exit(crash_context_unavailable 2 --crash-context "${crash_cli_work}/off-spool")
    expect_last_error(crash_context_unavailable "--crash-context is unavailable in this build")
    if(EXISTS "${crash_cli_work}/off-spool")
        record_error("CRASH_ENABLED=OFF created a crash spool")
    endif()
endif()

set(crash_default_work "${crash_cli_work}/default")
file(MAKE_DIRECTORY "${crash_default_work}")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${engine_source_dir}/assets/core_app" --scenario "${crash_scenario}"
        --trace "${crash_default_work}/default.trace"
    WORKING_DIRECTORY "${crash_default_work}"
    RESULT_VARIABLE default_rc
    OUTPUT_VARIABLE default_out
    ERROR_VARIABLE default_err
    TIMEOUT 30)
if(NOT default_rc EQUAL 0)
    record_error("default record run without --crash-context failed: exit=${default_rc}; stdout=${default_out}; stderr=${default_err}")
endif()
foreach(spool_artifact pending sent discarded crash.inbox)
    if(EXISTS "${crash_default_work}/${spool_artifact}")
        record_error("default run created crash spool artifact ${spool_artifact}")
    endif()
endforeach()

expect_runtime_failed(default_reaches_runtime)
expect_runtime_failed(valid_record_options_reach_runtime
    --render=record --audio=record --assets . --scenario scenario.txt
    --checkpoint checkpoint --trace trace.txt --screenshot shot.ppm
    --fixed-step --frames 1 --require-device)

expect_exit(unknown_option 2 --definitely-unknown)
expect_last_error(unknown_option "unknown or malformed argument")
expect_exit(unknown_render 2 --render=headless)
expect_last_error(unknown_render "invalid --render value")
expect_exit(missing_value 2 --scenario)
expect_last_error(missing_value "--scenario requires a nonempty path")
expect_exit(help_rejects_extra_arguments 2 --help --definitely-unknown)
expect_last_error(help_rejects_extra_arguments "unknown or malformed argument")
expect_exit(trace_json_missing_value 2 --trace-json)
expect_last_error(trace_json_missing_value "--trace-json requires a nonempty path")
expect_exit(trace_json_requires_trace 2 --trace-json trace.json)
expect_last_error(trace_json_requires_trace "--trace-json requires --trace")
if(NOT help_out MATCHES "--trace-json PATH")
    record_error("help does not list --trace-json PATH: ${help_out}")
endif()
expect_exit(trace_timestamps_requires_trace 2 --trace-timestamps)
expect_last_error(trace_timestamps_requires_trace "--trace-timestamps requires --trace")
if(NOT help_out MATCHES "--trace-timestamps")
    record_error("help does not list --trace-timestamps: ${help_out}")
endif()

if(NOT DEFINED NETWORK_TRANSPORT)
    set(NETWORK_TRANSPORT OFF)
endif()
if(NETWORK_ENABLED AND NETWORK_TRANSPORT)
    expect_exit(network_requires_transport_options 2 --network)
    expect_last_error(network_requires_transport_options
        "--network requires --bind, --tls-cert, --tls-key, --port-file and exactly one of --psk-env and --keyring-file")
    expect_exit(network_requires_one_key_source 2 --network --bind 127.0.0.1:0
        --tls-cert c.pem --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK
        --keyring-file ring.txt --port-file port.txt)
    expect_last_error(network_requires_one_key_source
        "exactly one of --psk-env and --keyring-file")
    expect_exit(keyring_file_without_network 2 --keyring-file ring.txt)
    expect_last_error(keyring_file_without_network "network options require --network")
    expect_exit(keyring_file_missing_value 2 --network --keyring-file)
    expect_last_error(keyring_file_missing_value "--keyring-file requires a nonempty path")
    if(NOT help_out MATCHES "--keyring-file PATH")
        record_error("help does not list --keyring-file PATH: ${help_out}")
    endif()
    expect_runtime_failed(keyring_file_reaches_runtime
        --network --bind 127.0.0.1:0 --tls-cert c.pem --tls-key k.pem
        --keyring-file ring.txt --port-file port.txt)
    expect_exit(network_options_without_network 2 --bind 127.0.0.1:0)
    expect_last_error(network_options_without_network "network options require --network")
    expect_exit(voice_relay_without_network 2 --voice-relay)
    expect_last_error(voice_relay_without_network "network options require --network")
    if(NOT help_out MATCHES "--voice-relay")
        record_error("help does not list --voice-relay: ${help_out}")
    endif()
    expect_exit(aspect_replication_without_network 2 --aspect-replication)
    expect_last_error(aspect_replication_without_network "network options require --network")
    if(NOT help_out MATCHES "--aspect-replication")
        record_error("help does not list --aspect-replication: ${help_out}")
    endif()
    expect_exit(world_replication_without_network 2 --world-replication)
    expect_last_error(world_replication_without_network "network options require --network")
    if(NOT help_out MATCHES "--world-replication")
        record_error("help does not list --world-replication: ${help_out}")
    endif()
    expect_exit(world_reliable_without_network 2 --world-reliable)
    expect_last_error(world_reliable_without_network "network options require --network")
    expect_exit(world_reliable_without_world_replication 2 --network --world-reliable
        --bind 127.0.0.1:0 --tls-cert c.pem --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK
        --port-file port.txt)
    expect_last_error(world_reliable_without_world_replication
        "--world-reliable requires --world-replication")
    if(NOT help_out MATCHES "--world-reliable")
        record_error("help does not list --world-reliable: ${help_out}")
    endif()
    expect_exit(prediction_without_network 2 --prediction)
    expect_last_error(prediction_without_network "network options require --network")
    if(NOT help_out MATCHES "--prediction")
        record_error("help does not list --prediction: ${help_out}")
    endif()
    if(NOT help_out MATCHES "--prediction-interest-radius N")
        record_error("help does not list --prediction-interest-radius N: ${help_out}")
    endif()
    set(interest_network --network --bind 127.0.0.1:0 --tls-cert c.pem --tls-key k.pem
        --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt)
    expect_exit(interest_radius_without_network 2 --prediction-interest-radius 5)
    expect_last_error(interest_radius_without_network "network options require --network")
    expect_exit(interest_radius_without_options 2 ${interest_network}
        --prediction-interest-radius 5)
    expect_last_error(interest_radius_without_options
        "--prediction-interest-radius requires --world-replication and --prediction")
    expect_exit(interest_radius_without_prediction 2 ${interest_network} --world-replication
        --prediction-interest-radius 5)
    expect_last_error(interest_radius_without_prediction
        "--prediction-interest-radius requires --world-replication and --prediction")
    expect_exit(interest_radius_without_world_replication 2 ${interest_network} --prediction
        --prediction-interest-radius 5)
    expect_last_error(interest_radius_without_world_replication
        "--prediction-interest-radius requires --world-replication and --prediction")
    expect_runtime_failed(interest_radius_with_world_reliable_reaches_runtime
        ${interest_network} --world-replication --prediction --world-reliable
        --prediction-interest-radius 5)
    foreach(bad_radius IN ITEMS 0 1000001 4294967296 -1 +1 " 1" 1x nope)
        string(MAKE_C_IDENTIFIER "${bad_radius}" bad_radius_name)
        expect_exit(interest_radius_bad_${bad_radius_name} 2 ${interest_network}
            --world-replication --prediction --prediction-interest-radius "${bad_radius}")
        expect_last_error(interest_radius_bad_${bad_radius_name}
            "--prediction-interest-radius requires 1..1000000")
    endforeach()
    expect_exit(interest_radius_empty 2 ${interest_network} --world-replication --prediction
        --prediction-interest-radius=)
    expect_last_error(interest_radius_empty "--prediction-interest-radius requires 1..1000000")
    expect_exit(interest_radius_missing 2 ${interest_network} --world-replication --prediction
        --prediction-interest-radius)
    expect_last_error(interest_radius_missing "--prediction-interest-radius requires 1..1000000")
    expect_runtime_failed(interest_radius_min_reaches_runtime ${interest_network}
        --world-replication --prediction --prediction-interest-radius 1)
    expect_runtime_failed(interest_radius_max_reaches_runtime ${interest_network}
        --world-replication --prediction --prediction-interest-radius=1000000)
    expect_exit(level_users_without_network 2 --level-users)
    expect_last_error(level_users_without_network "network options require --network")
    expect_exit(level_users_without_options 2 ${interest_network} --level-users)
    expect_last_error(level_users_without_options
        "--level-users requires --world-replication and --prediction")
    expect_exit(level_users_without_prediction 2 ${interest_network} --world-replication
        --level-users)
    expect_last_error(level_users_without_prediction
        "--level-users requires --world-replication and --prediction")
    expect_exit(level_users_without_world_replication 2 ${interest_network} --prediction
        --level-users)
    expect_last_error(level_users_without_world_replication
        "--level-users requires --world-replication and --prediction")
    if(NOT help_out MATCHES "--level-users")
        record_error("help does not list --level-users: ${help_out}")
    endif()
    expect_exit(prediction_anonymous_without_network 2 --prediction-anonymous)
    expect_last_error(prediction_anonymous_without_network "network options require --network")
    expect_exit(prediction_anonymous_without_options 2 ${interest_network}
        --prediction-anonymous)
    expect_last_error(prediction_anonymous_without_options
        "--prediction-anonymous requires --world-replication and --prediction")
    expect_exit(prediction_anonymous_without_prediction 2 ${interest_network}
        --world-replication --prediction-anonymous)
    expect_last_error(prediction_anonymous_without_prediction
        "--prediction-anonymous requires --world-replication and --prediction")
    if(NOT help_out MATCHES "--prediction-anonymous")
        record_error("help does not list --prediction-anonymous: ${help_out}")
    endif()
    expect_exit(identity_self_only_without_network 2 --prediction-identity-self-only)
    expect_last_error(identity_self_only_without_network "network options require --network")
    expect_exit(identity_self_only_without_options 2 ${interest_network}
        --prediction-identity-self-only)
    expect_last_error(identity_self_only_without_options
        "--prediction-identity-self-only requires --world-replication and --prediction")
    expect_exit(identity_self_only_without_prediction 2 ${interest_network}
        --world-replication --prediction-identity-self-only)
    expect_last_error(identity_self_only_without_prediction
        "--prediction-identity-self-only requires --world-replication and --prediction")
    expect_exit(identity_self_only_with_anonymous 2 ${interest_network}
        --world-replication --prediction --prediction-anonymous
        --prediction-identity-self-only)
    expect_last_error(identity_self_only_with_anonymous
        "--prediction-identity-self-only conflicts with --prediction-anonymous")
    if(NOT help_out MATCHES "--prediction-identity-self-only")
        record_error("help does not list --prediction-identity-self-only: ${help_out}")
    endif()
    expect_exit(world_client_view_without_network 2 --world-client-view)
    expect_last_error(world_client_view_without_network "network options require --network")
    expect_exit(world_client_view_without_options 2 ${interest_network}
        --world-client-view)
    expect_last_error(world_client_view_without_options
        "--world-client-view requires --world-replication and --prediction")
    expect_exit(world_client_view_without_prediction 2 ${interest_network}
        --world-replication --world-client-view)
    expect_last_error(world_client_view_without_prediction
        "--world-client-view requires --world-replication and --prediction")
    if(NOT help_out MATCHES "--world-client-view")
        record_error("help does not list --world-client-view: ${help_out}")
    endif()
    expect_exit(level_user_interest_without_network 2 --level-user-interest-radius 5)
    expect_last_error(level_user_interest_without_network "network options require --network")
    expect_exit(level_user_interest_without_level_users 2 ${interest_network}
        --world-replication --prediction --level-user-interest-radius 5)
    expect_last_error(level_user_interest_without_level_users
        "--level-user-interest-radius requires --level-users")
    expect_exit(level_user_interest_bad_radius 2 ${interest_network} --world-replication
        --prediction --level-users --level-user-interest-radius 0)
    expect_last_error(level_user_interest_bad_radius
        "--level-user-interest-radius requires 1..1000000")
    if(NOT help_out MATCHES "--level-user-interest-radius N")
        record_error("help does not list --level-user-interest-radius N: ${help_out}")
    endif()
    expect_exit(interest_cull_fixed_without_radius 2 ${interest_network} --world-replication
        --prediction --level-users --interest-cull-fixed-objects)
    expect_last_error(interest_cull_fixed_without_radius
        "--interest-cull-fixed-objects requires --level-user-interest-radius")
    if(NOT help_out MATCHES "--interest-cull-fixed-objects")
        record_error("help does not list --interest-cull-fixed-objects: ${help_out}")
    endif()
    expect_exit(prediction_interest_group_without_options 2 ${interest_network}
        --prediction-interest-same-group)
    expect_last_error(prediction_interest_group_without_options
        "--prediction-interest-same-group requires --world-replication and --prediction")
    expect_exit(prediction_interest_group_with_anonymous 2 ${interest_network}
        --world-replication --prediction --prediction-anonymous
        --prediction-interest-same-group)
    expect_last_error(prediction_interest_group_with_anonymous
        "--prediction-interest-same-group conflicts with --prediction-anonymous")
    if(NOT help_out MATCHES "--prediction-interest-same-group")
        record_error("help does not list --prediction-interest-same-group: ${help_out}")
    endif()
    expect_exit(identity_directory_without_network 2 --identity-directory-file dir.txt)
    expect_last_error(identity_directory_without_network "network options require --network")
    expect_exit(identity_directory_empty 2 --identity-directory-file=)
    expect_last_error(identity_directory_empty
        "--identity-directory-file requires a nonempty path")
    if(NOT help_out MATCHES "--identity-directory-file PATH")
        record_error("help does not list --identity-directory-file PATH: ${help_out}")
    endif()
    expect_exit(shared_identity_empty 2 --identity-directory-shared-file=)
    expect_last_error(shared_identity_empty
        "--identity-directory-shared-file requires a nonempty path")
    expect_exit(shared_identity_requires_keyring 2 ${interest_network}
        --identity-directory-shared-file shared.dir)
    expect_last_error(shared_identity_requires_keyring
        "--identity-directory-shared-file requires --keyring-file")
    expect_exit(shared_identity_conflicts_local 2 ${interest_network}
        --identity-directory-file local.dir --identity-directory-shared-file shared.dir)
    expect_last_error(shared_identity_conflicts_local
        "--identity-directory-shared-file conflicts with --identity-directory-file")
    set(shared_keyring_network --network --bind 127.0.0.1:0 --tls-cert c.pem --tls-key k.pem
        --keyring-file shared.keyring --port-file port.txt)
    set(remote_keyring_network ${shared_keyring_network}
        --identity-directory-address 127.0.0.1 --identity-directory-port 7443
        --identity-directory-ca ca.pem --identity-directory-cert client.pem
        --identity-directory-key client.key)
    expect_exit(remote_address_without_network 2 --identity-directory-address 127.0.0.1)
    expect_last_error(remote_address_without_network "network options require --network")
    expect_exit(remote_incomplete 2 ${shared_keyring_network}
        --identity-directory-address 127.0.0.1)
    expect_last_error(remote_incomplete
        "remote identity directory requires --identity-directory-address, --identity-directory-port, --identity-directory-ca, --identity-directory-cert and --identity-directory-key")
    expect_exit(remote_requires_keyring 2 ${interest_network}
        --identity-directory-address 127.0.0.1 --identity-directory-port 7443
        --identity-directory-ca ca.pem --identity-directory-cert client.pem
        --identity-directory-key client.key)
    expect_last_error(remote_requires_keyring "remote identity directory requires --keyring-file")
    expect_exit(remote_conflicts_local 2 ${remote_keyring_network}
        --identity-directory-file local.dir)
    expect_last_error(remote_conflicts_local
        "remote identity directory conflicts with --identity-directory-file and --identity-directory-shared-file")
    expect_exit(remote_conflicts_shared 2 ${remote_keyring_network}
        --identity-directory-shared-file shared.dir)
    expect_last_error(remote_conflicts_shared
        "remote identity directory conflicts with --identity-directory-file and --identity-directory-shared-file")
    expect_runtime_failed(remote_reaches_runtime ${remote_keyring_network})
    expect_runtime_failed(remote_server_name_reaches_runtime ${remote_keyring_network}
        --identity-directory-server-name localhost)
    foreach(option IN ITEMS address ca cert key server-name)
        expect_exit(remote_${option}_missing 2 --identity-directory-${option})
        expect_last_error(remote_${option}_missing
            "--identity-directory-${option} requires a nonempty value")
        expect_exit(remote_${option}_empty 2 --identity-directory-${option}=)
        expect_last_error(remote_${option}_empty
            "--identity-directory-${option} requires a nonempty value")
        if(NOT help_out MATCHES "--identity-directory-${option}")
            record_error("help does not list --identity-directory-${option}: ${help_out}")
        endif()
    endforeach()
    if(NOT help_out MATCHES "--identity-directory-port PORT")
        record_error("help does not list --identity-directory-port PORT: ${help_out}")
    endif()
    foreach(bad_port IN ITEMS 0 65536 4294967296 -1 +1 " 1" 1x nope)
        string(MAKE_C_IDENTIFIER "${bad_port}" bad_port_name)
        expect_exit(remote_port_bad_${bad_port_name} 2 ${shared_keyring_network}
            --identity-directory-address 127.0.0.1 --identity-directory-port "${bad_port}"
            --identity-directory-ca ca.pem --identity-directory-cert client.pem
            --identity-directory-key client.key)
        expect_last_error(remote_port_bad_${bad_port_name}
            "--identity-directory-port requires 1..65535")
    endforeach()
    expect_exit(remote_port_zero_alone 2 --identity-directory-port 0)
    expect_last_error(remote_port_zero_alone "--identity-directory-port requires 1..65535")
    expect_exit(remote_port_empty 2 ${shared_keyring_network} --identity-directory-port=)
    expect_last_error(remote_port_empty "--identity-directory-port requires 1..65535")
    expect_exit(remote_port_missing 2 ${shared_keyring_network} --identity-directory-port)
    expect_last_error(remote_port_missing "--identity-directory-port requires 1..65535")
    expect_runtime_failed(remote_port_min_reaches_runtime ${shared_keyring_network}
        --identity-directory-address 127.0.0.1 --identity-directory-port 1
        --identity-directory-ca ca.pem --identity-directory-cert client.pem
        --identity-directory-key client.key)
    expect_runtime_failed(remote_port_max_reaches_runtime ${shared_keyring_network}
        --identity-directory-address 127.0.0.1 --identity-directory-port 65535
        --identity-directory-ca ca.pem --identity-directory-cert client.pem
        --identity-directory-key client.key)
    expect_runtime_failed(shared_identity_reaches_runtime ${shared_keyring_network}
        --identity-directory-shared-file shared.dir)
    if(NOT help_out MATCHES "--identity-directory-shared-file PATH")
        record_error("help does not list --identity-directory-shared-file PATH: ${help_out}")
    endif()
    expect_exit(level_users_replay_with_network 2 --network --level-users-replay users.log)
    expect_last_error(level_users_replay_with_network
        "--level-users-replay conflicts with --network")
    expect_exit(level_users_record_without_network 2 --level-users-record users.log)
    expect_last_error(level_users_record_without_network "network options require --network")
    expect_exit(level_users_replay_empty 2 --level-users-replay=)
    expect_last_error(level_users_replay_empty "--level-users-replay requires a nonempty path")
    expect_exit(level_users_record_empty 2 --level-users-record=)
    expect_last_error(level_users_record_empty "--level-users-record requires a nonempty path")
    if(NOT help_out MATCHES "--level-users-replay PATH")
        record_error("help does not list --level-users-replay PATH: ${help_out}")
    endif()
    if(NOT help_out MATCHES "--level-users-record PATH")
        record_error("help does not list --level-users-record PATH: ${help_out}")
    endif()
    set(remote_cli_valid
        --network --connect 127.0.0.1:1 --world-replication
        --client-ca ca.pem --psk-env CORE_APP_CONTRACT_PSK
        --trace "${CONTRACT_BUILD_ROOT}/remote.trace")
    expect_exit(remote_connect_without_network 2 --connect 127.0.0.1:1)
    expect_last_error(remote_connect_without_network
        "--connect requires --network --world-replication")
    expect_exit(remote_connect_without_world 2 --network --connect 127.0.0.1:1)
    expect_last_error(remote_connect_without_world
        "--connect requires --network --world-replication")
    foreach(remote_missing IN ITEMS client_ca psk trace)
        set(remote_args ${remote_cli_valid})
        if(remote_missing STREQUAL "client_ca")
            list(REMOVE_ITEM remote_args --client-ca ca.pem)
        elseif(remote_missing STREQUAL "psk")
            list(REMOVE_ITEM remote_args --psk-env CORE_APP_CONTRACT_PSK)
        else()
            list(REMOVE_ITEM remote_args --trace "${CONTRACT_BUILD_ROOT}/remote.trace")
        endif()
        expect_exit(remote_missing_${remote_missing} 2 ${remote_args})
        expect_last_error(remote_missing_${remote_missing}
            "--connect requires --client-ca, --psk-env and --trace")
    endforeach()
    expect_exit(remote_cert_without_key 2 ${remote_cli_valid} --client-cert client.pem)
    expect_last_error(remote_cert_without_key
        "--client-cert and --client-key must be provided together")
    expect_exit(remote_key_without_cert 2 ${remote_cli_valid} --client-key client.key)
    expect_last_error(remote_key_without_cert
        "--client-cert and --client-key must be provided together")
    expect_exit(remote_bad_key_id 2 ${remote_cli_valid} --client-key-id-hex 00)
    expect_last_error(remote_bad_key_id
        "--client-key-id-hex requires exactly 16 hexadecimal digits")
    expect_exit(remote_level_users_with_prediction 2 ${remote_cli_valid} --level-users
        --prediction)
    expect_last_error(remote_level_users_with_prediction
        "--connect conflicts with server-only options")
    expect_exit(remote_identity_self_only 2 ${remote_cli_valid}
        --prediction-identity-self-only)
    expect_last_error(remote_identity_self_only
        "--connect conflicts with server-only options")
    foreach(remote_conflict IN ITEMS bind port prediction combat)
        set(remote_args ${remote_cli_valid})
        if(remote_conflict STREQUAL "bind")
            list(APPEND remote_args --bind 127.0.0.1:1)
        elseif(remote_conflict STREQUAL "port")
            list(APPEND remote_args --port-file server.port)
        elseif(remote_conflict STREQUAL "prediction")
            list(APPEND remote_args --prediction)
        else()
            list(APPEND remote_args --combat)
        endif()
        expect_exit(remote_conflict_${remote_conflict} 2 ${remote_args})
        expect_last_error(remote_conflict_${remote_conflict}
            "--connect conflicts with server-only options")
    endforeach()
    # --world-client-view is accepted by the client too: it writes its own
    # slot's view. Parsing passes; only the connection to port 1 fails.
    set(ENV{CORE_APP_CONTRACT_PSK}
        "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
    expect_runtime_failed(remote_client_view ${remote_cli_valid} --level-users
        --world-client-view)
    unset(ENV{CORE_APP_CONTRACT_PSK})
    file(REMOVE "${CONTRACT_BUILD_ROOT}/remote.trace")
    set(ENV{CORE_APP_CONTRACT_PSK}
        "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
    expect_runtime_failed(remote_world_identity ${remote_cli_valid} --world-identity)
    unset(ENV{CORE_APP_CONTRACT_PSK})
    file(REMOVE "${CONTRACT_BUILD_ROOT}/remote.trace")
    foreach(remote_poll_ms IN ITEMS 0 2)
        expect_exit(remote_conflict_poll_${remote_poll_ms} 2 ${remote_cli_valid}
            --net-poll-ms ${remote_poll_ms})
        expect_last_error(remote_conflict_poll_${remote_poll_ms}
            "--connect conflicts with server-only options")
    endforeach()
    if(EXISTS "${CONTRACT_BUILD_ROOT}/remote.trace")
        record_error("remote CLI validation created a trace before opening a client")
    endif()
    set(ENV{CORE_APP_CONTRACT_PSK}
        "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
    file(WRITE "${CONTRACT_BUILD_ROOT}/remote_level.scenario"
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n1 level\n2 quit\n")
    file(WRITE "${CONTRACT_BUILD_ROOT}/remote_dt.scenario"
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1000000\n2 quit\n")
    file(WRITE "${CONTRACT_BUILD_ROOT}/remote_unknown.bindings" "version 1\nfrowrad key w 0 1\n")
    foreach(remote_input IN ITEMS missing level dt unknown)
        if(remote_input STREQUAL "missing")
            set(remote_input_args --scenario "${CONTRACT_BUILD_ROOT}/remote_missing.scenario")
            set(remote_input_error "--scenario [^\n]*remote_missing.scenario: cannot read scenario file")
        elseif(remote_input STREQUAL "level")
            set(remote_input_args --scenario "${CONTRACT_BUILD_ROOT}/remote_level.scenario")
            set(remote_input_error "--scenario [^\n]*remote_level.scenario: tick 1 uses a command --connect does not support")
        elseif(remote_input STREQUAL "dt")
            set(remote_input_args --scenario "${CONTRACT_BUILD_ROOT}/remote_dt.scenario")
            set(remote_input_error "--scenario [^\n]*remote_dt.scenario: fixed-dt-ns 1000000 must be 16666667")
        else()
            set(remote_input_args --input-bindings "${CONTRACT_BUILD_ROOT}/remote_unknown.bindings")
            set(remote_input_error "--input-bindings [^\n]*remote_unknown.bindings: unknown action 'frowrad'")
        endif()
        expect_exit(remote_input_${remote_input} 2 ${remote_cli_valid} ${remote_input_args})
        expect_last_error(remote_input_${remote_input} "${remote_input_error}")
        expect_last_error(remote_input_${remote_input}_result "runtime returned INVALID")
    endforeach()
    unset(ENV{CORE_APP_CONTRACT_PSK})
    file(REMOVE "${CONTRACT_BUILD_ROOT}/remote_level.scenario"
        "${CONTRACT_BUILD_ROOT}/remote_dt.scenario"
        "${CONTRACT_BUILD_ROOT}/remote_unknown.bindings")
    if(EXISTS "${CONTRACT_BUILD_ROOT}/remote.trace")
        record_error("remote input validation created a trace before opening a client")
    endif()
    foreach(remote_help IN ITEMS "--connect HOST:PORT" "--client-ca PATH"
            "--client-cert PATH" "--client-key PATH" "--client-key-id-hex")
        if(NOT help_out MATCHES "${remote_help}")
            record_error("help does not list ${remote_help}")
        endif()
    endforeach()

    expect_exit(aspect_identity_without_aspect 2 ${interest_network} --aspect-identity)
    expect_last_error(aspect_identity_without_aspect
        "--aspect-identity requires --aspect-replication")
    expect_runtime_failed(aspect_identity_reaches_runtime
        ${interest_network} --aspect-replication --aspect-identity)
    if(NOT help_out MATCHES "--aspect-identity")
        record_error("help does not list --aspect-identity: ${help_out}")
    endif()
    string(FIND "${help_out}"
        "--aspect-identity (server: requires --aspect-replication; --connect: independent)"
        aspect_identity_help_at)
    if(aspect_identity_help_at LESS 0)
        record_error("help does not qualify the server-only Aspect replication prerequisite: ${help_out}")
    endif()
    expect_exit(world_identity_without_world 2 ${interest_network} --world-identity)
    expect_last_error(world_identity_without_world "--world-identity requires --world-replication")
    expect_runtime_failed(world_identity_reaches_runtime
        ${interest_network} --world-replication --world-identity)
    expect_runtime_failed(world_replication_reaches_runtime
        --network --world-replication --bind 127.0.0.1:0 --tls-cert c.pem
        --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt)
    expect_runtime_failed(world_and_aspect_replication_reach_runtime
        --network --world-replication --aspect-replication --bind 127.0.0.1:0
        --tls-cert c.pem --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt)
    if(NOT help_out MATCHES "--combat")
        record_error("help does not list --combat: ${help_out}")
    endif()
    expect_exit(combat_without_network 2 --combat)
    expect_last_error(combat_without_network "--combat requires --network --aspect-replication")
    expect_exit(combat_without_aspects 2 ${interest_network} --combat)
    expect_last_error(combat_without_aspects "--combat requires --network --aspect-replication")
    expect_runtime_failed(combat_reaches_runtime ${interest_network} --aspect-replication --combat)
    expect_exit(network_bad_bind 2 --network --bind localhost:0 --tls-cert c.pem
        --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt)
    expect_last_error(network_bad_bind "invalid --bind value")
    expect_exit(network_bad_port 2 --network --bind 127.0.0.1:65536 --tls-cert c.pem
        --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt)
    expect_last_error(network_bad_port "invalid --bind value")
    expect_exit(network_bad_poll_ms 2 --network --bind 127.0.0.1:0 --tls-cert c.pem
        --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt
        --net-poll-ms 101)
    expect_last_error(network_bad_poll_ms "--net-poll-ms requires 0..100")
    expect_exit(network_long_poll_ms 2 --network --bind 127.0.0.1:0 --tls-cert c.pem
        --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt
        --net-poll-ms 0001)
    expect_last_error(network_long_poll_ms "--net-poll-ms requires 0..100")
    # "00" is a valid zero. The run then exits 2 at the config stage (no
    # --scenario or --fixed-step), after option parsing accepted it.
    expect_exit(network_zero_padded_poll_ms 2 --network --bind 127.0.0.1:0 --tls-cert c.pem
        --tls-key k.pem --psk-env CORE_APP_CONTRACT_PSK --port-file port.txt
        --net-poll-ms 00)
    get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
    if("${err}" MATCHES "--net-poll-ms requires|unknown or malformed argument")
        record_error("network_zero_padded_poll_ms: 00 was rejected as a CLI error: ${err}")
    endif()
    # net.poll_ms set through the console obeys the --net-poll-ms rule; the
    # default value (0) is not a network option.
    expect_exit(console_net_poll_ms_without_network 2 +net.poll_ms=5)
    expect_last_error(console_net_poll_ms_without_network "network options require --network")
    expect_exit(console_net_poll_ms_space_without_network 2 +net.poll_ms 5)
    expect_last_error(console_net_poll_ms_space_without_network "network options require --network")
    file(WRITE "${CONTRACT_BUILD_ROOT}/net_poll.cfg" "net.poll_ms 7\n")
    expect_exit(config_net_poll_ms_without_network 2 --config "${CONTRACT_BUILD_ROOT}/net_poll.cfg")
    expect_last_error(config_net_poll_ms_without_network "network options require --network")
    expect_runtime_failed(console_net_poll_ms_default_is_not_network +net.poll_ms=0)
    file(REMOVE "${CONTRACT_BUILD_ROOT}/net_poll.cfg")
elseif(NETWORK_ENABLED)
    expect_runtime_failed(network_enabled_but_unimplemented --network)
    expect_exit(remote_connect_transport_unavailable 2 --network --connect 127.0.0.1:1)
    expect_last_error(remote_connect_transport_unavailable "--connect is unavailable in this build")
    expect_exit(network_transport_options_absent 2 --bind 127.0.0.1:0)
    expect_last_error(network_transport_options_absent "unknown or malformed argument")
else()
    expect_exit(network_disabled 2 --network)
    expect_last_error(network_disabled "--network is unavailable in this build")
endif()

expect_exit(frames_zero 2 --frames 0)
expect_last_error(frames_zero "--frames requires a positive 32-bit integer")
expect_exit(frames_negative 2 --frames -1)
expect_last_error(frames_negative "--frames requires a positive 32-bit integer")
expect_exit(frames_nonnumeric 2 --frames nope)
expect_last_error(frames_nonnumeric "--frames requires a positive 32-bit integer")
expect_exit(frames_empty 2 --frames=)
expect_last_error(frames_empty "--frames requires a positive 32-bit integer")
expect_exit(frames_missing 2 --frames)
expect_last_error(frames_missing "--frames requires a positive 32-bit integer")
expect_runtime_failed(frames_u32_max --frames 4294967295)
expect_exit(frames_u32_overflow 2 --frames 4294967296)
expect_last_error(frames_u32_overflow "--frames requires a positive 32-bit integer")
expect_exit(frames_conversion_overflow 2 --frames 999999999999999999999999999)
expect_last_error(frames_conversion_overflow "--frames requires a positive 32-bit integer")
expect_exit(frames_leading_space 2 --frames " 1")
expect_last_error(frames_leading_space "--frames requires a positive 32-bit integer")
expect_exit(frames_plus 2 --frames +1)
expect_last_error(frames_plus "--frames requires a positive 32-bit integer")

# System console: cfg file and +cvar arguments (docs/superpowers/specs/2026-12-06-system-console-design.md).
if(NOT help_out MATCHES "--config PATH")
    record_error("help does not list --config PATH: ${help_out}")
endif()
if(NOT help_out MATCHES "\\+name=value")
    record_error("help does not list +name=value: ${help_out}")
endif()
set(console_work "${CONTRACT_BUILD_ROOT}/console")
file(MAKE_DIRECTORY "${console_work}")
set(console_scenario "${console_work}/long.scenario")
file(WRITE "${console_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "500 quit\n")
set(console_common --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${console_scenario}")
if(NETWORK_TRANSPORT)
    set(console_cvar_count 6)
else()
    set(console_cvar_count 4)
endif()

function(expect_console_run name expected_ticks)
    set(trace "${console_work}/${name}.trace")
    file(REMOVE "${trace}")
    expect_exit(${name} 0 ${console_common} --trace "${trace}" ${ARGN})
    get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
    if(NOT err MATCHES "core_app: event=console cvars=${console_cvar_count} commands=6 config=")
        record_error("${name}: missing event=console line: ${err}")
    endif()
    string(REGEX MATCHALL "event=console " console_lines "${err}")
    list(LENGTH console_lines console_line_count)
    if(NOT console_line_count EQUAL 1)
        record_error("${name}: ${console_line_count} event=console lines, want 1: ${err}")
    endif()
    if(NOT EXISTS "${trace}")
        record_error("${name}: no trace written")
        return()
    endif()
    file(READ "${trace}" trace_text)
    string(REGEX MATCHALL "event=actors tick=[0-9]+" ticks "${trace_text}")
    if(ticks STREQUAL "")
        record_error("${name}: trace has no event=actors line")
        return()
    endif()
    list(GET ticks -1 last)
    if(NOT last STREQUAL "event=actors tick=${expected_ticks}")
        record_error("${name}: last tick '${last}', want ${expected_ticks}")
    endif()
endfunction()

expect_console_run(console_plus_frames 3 +app.max_frames=3)
expect_last_error(console_plus_frames_config "event=console [^\n]* config=none\n")
expect_console_run(console_plus_space_frames 4 +app.max_frames 4)
file(WRITE "${console_work}/frames.cfg" "app.max_frames 5 // from cfg\n")
expect_console_run(console_config_file 5 --config "${console_work}/frames.cfg")
expect_last_error(console_config_file_path "event=console [^\n]* config=[^\n]*frames\\.cfg\n")
expect_console_run(console_config_equals 5 "--config=${console_work}/frames.cfg")
expect_console_run(console_exec_arg 5 +exec "${console_work}/frames.cfg")
expect_console_run(console_flag_then_plus 6 --frames 2 +app.max_frames=6)
expect_console_run(console_plus_then_flag 2 +app.max_frames=6 --frames 2)
expect_console_run(console_cfg_then_plus 7 --config "${console_work}/frames.cfg" +app.max_frames=7)
expect_console_run(console_config_applies_first 7 +app.max_frames=7 --config "${console_work}/frames.cfg")
expect_console_run(console_zero_is_unlimited 499 --frames 2 +app.max_frames=0)
if(NETWORK_TRANSPORT)
    # cl.invert_mouse is registered for every build that can run the remote
    # client; the reference cl_invertMouse.
    expect_console_run(console_invert_mouse 3 +app.max_frames=3 +cl.invert_mouse=1)
endif()

# VFS access log: --vfs-access-log writes the deduplicated list of files the
# run opened (first-open order) and the trace gains one event=vfs_access line
# right before runtime_stopped; without the option there is no such line.
set(access_log "${console_work}/access.txt")
set(access_trace "${console_work}/access.trace")
file(REMOVE "${access_log}" "${access_trace}")
expect_exit(vfs_access_log_run 0 ${console_common} --trace "${access_trace}" +app.max_frames=3
    --vfs-access-log "${access_log}")
if(NOT EXISTS "${access_log}")
    record_error("vfs_access_log: no list written")
else()
    file(READ "${access_log}" access_text)
    if(NOT access_text MATCHES "^break-vfs-access 1\n")
        record_error("vfs_access_log: missing header: ${access_text}")
    endif()
    foreach(access_file level.bscn level.fg actors.sidecar)
        if(NOT access_text MATCHES "\n[1-9][0-9]* [0-9]+ dir ${access_file}\n")
            record_error("vfs_access_log: ${access_file} not listed: ${access_text}")
        endif()
    endforeach()
    string(REGEX MATCHALL "\n[0-9]+ [0-9]+ (dir|pak) [^\n]+" access_rows "${access_text}")
    list(LENGTH access_rows access_files)
    if(EXISTS "${access_trace}")
        file(READ "${access_trace}" access_trace_text)
        if(NOT access_trace_text MATCHES "event=vfs_access files=${access_files} opens=([0-9]+) dropped=0\nCOREAPPTRACE version=1 event=runtime_stopped\n")
            record_error("vfs_access_log: trace line missing or not before runtime_stopped (files=${access_files}): ${access_trace_text}")
        endif()
    endif()
endif()
file(REMOVE "${access_trace}")
expect_exit(vfs_access_log_absent 0 ${console_common} --trace "${access_trace}" +app.max_frames=3)
if(EXISTS "${access_trace}")
    file(READ "${access_trace}" access_trace_text)
    if(access_trace_text MATCHES "event=vfs_access")
        record_error("vfs_access_log_absent: event=vfs_access without the option")
    endif()
endif()
# --input-bindings: a valid asset is accepted (the run behaves as before) and
# a bad one stops the run before it starts, naming the line or the action.
set(bindings_asset "${console_work}/action.binds")
file(WRITE "${bindings_asset}" "version 1\nfire key f 0 1\n")
expect_exit(input_bindings_ok 0 ${console_common} --trace "${console_work}/ib.trace"
    +app.max_frames=2 --input-bindings "${bindings_asset}")
set(bindings_bad "${console_work}/action_bad.binds")
file(WRITE "${bindings_bad}" "version 1\nfire key f 0 1\nfire bogus 1 0 1\n")
expect_exit(input_bindings_malformed 2 ${console_common} --trace "${console_work}/ib2.trace"
    +app.max_frames=2 --input-bindings "${bindings_bad}")
expect_last_error(input_bindings_malformed "--input-bindings .*line 3")
expect_exit(input_bindings_missing_value 2 --input-bindings)
expect_last_error(input_bindings_missing_value "--input-bindings requires a nonempty path")
expect_exit(input_bindings_unreadable 2 ${console_common} --trace "${console_work}/ib3.trace"
    +app.max_frames=2 --input-bindings "${console_work}/no-such.binds")
expect_last_error(input_bindings_unreadable "--input-bindings .*cannot read bindings file")
# A misspelt action would otherwise be dropped and the default kept silently.
set(bindings_unknown "${console_work}/action_unknown.binds")
file(WRITE "${bindings_unknown}" "version 1\nfire key f 0 1\nfrowrad key w 0 1\n")
expect_exit(input_bindings_unknown_action 2 ${console_common} --trace "${console_work}/ib4.trace"
    +app.max_frames=2 --input-bindings "${bindings_unknown}")
expect_last_error(input_bindings_unknown_action "--input-bindings .*unknown action 'frowrad'")
file(REMOVE "${bindings_asset}" "${bindings_bad}" "${bindings_unknown}"
    "${console_work}/ib.trace" "${console_work}/ib2.trace" "${console_work}/ib3.trace"
    "${console_work}/ib4.trace")

expect_exit(vfs_access_log_missing 2 --vfs-access-log)
expect_last_error(vfs_access_log_missing "--vfs-access-log requires a nonempty path")
file(REMOVE "${access_log}")
expect_exit(vfs_access_log_unwritable 0 ${console_common} --trace "${access_trace}"
    +app.max_frames=3 --vfs-access-log "${console_work}/no-such-dir/access.txt")
expect_last_error(vfs_access_log_unwritable "could not write --vfs-access-log ")

# A checkpoint level mounts its own directory as the level root; its
# scene_N.bscn belongs to the checkpoint, so the access list must hold only
# the files the level asset root served.
set(ckpt_access_scenario "${console_work}/access_ckpt.scenario")
file(WRITE "${ckpt_access_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "3 save\n"
    "4 load\n"
    "6 quit\n")
set(ckpt_access_log "${console_work}/access_ckpt.txt")
file(REMOVE "${ckpt_access_log}")
file(REMOVE_RECURSE "${console_work}/access_ckpt")
expect_exit(vfs_access_log_checkpoint 0 --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${ckpt_access_scenario}"
    --checkpoint "${console_work}/access_ckpt" --trace "${console_work}/access_ckpt.trace"
    --vfs-access-log "${ckpt_access_log}")
if(NOT EXISTS "${ckpt_access_log}")
    record_error("vfs_access_log_checkpoint: no list written")
else()
    file(READ "${ckpt_access_log}" ckpt_access_text)
    if(ckpt_access_text MATCHES "(^|\n)[0-9]+ [0-9]+ dir scene_")
        record_error("vfs_access_log_checkpoint: checkpoint scene listed: ${ckpt_access_text}")
    endif()
    foreach(access_file level.bscn level.fg actors.sidecar)
        if(NOT ckpt_access_text MATCHES "\n[1-9][0-9]* [0-9]+ dir ${access_file}\n")
            record_error("vfs_access_log_checkpoint: ${access_file} not listed: ${ckpt_access_text}")
        endif()
    endforeach()
endif()
# A run that starts from the checkpoint must still list what the level root
# served through vfs_note_access; only the checkpoint scene is excluded.
set(ckpt_load_scenario "${console_work}/access_ckpt_load.scenario")
file(WRITE "${ckpt_load_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 load\n"
    "3 quit\n")
set(ckpt_load_log "${console_work}/access_ckpt_load.txt")
file(REMOVE "${ckpt_load_log}")
expect_exit(vfs_access_log_checkpoint_load 0 --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${ckpt_load_scenario}"
    --checkpoint "${console_work}/access_ckpt" --trace "${console_work}/access_ckpt_load.trace"
    --vfs-access-log "${ckpt_load_log}")
if(NOT EXISTS "${ckpt_load_log}")
    record_error("vfs_access_log_checkpoint_load: no list written")
else()
    file(READ "${ckpt_load_log}" ckpt_load_text)
    foreach(access_file director.lua level.banm)
        if(NOT ckpt_load_text MATCHES "\n[1-9][0-9]* [0-9]+ dir ${access_file}\n")
            record_error("vfs_access_log_checkpoint_load: ${access_file} not listed: ${ckpt_load_text}")
        endif()
    endforeach()
    if(ckpt_load_text MATCHES "(^|\n)[0-9]+ [0-9]+ dir scene_")
        record_error("vfs_access_log_checkpoint_load: checkpoint scene listed: ${ckpt_load_text}")
    endif()
endif()
file(REMOVE_RECURSE "${console_work}/access_ckpt")

# Process memory: one event=memory line right after runtime_running and one
# right before runtime_stopped. Linux has a /proc backend, so its numbers are
# required there; other hosts may report result=unavailable.
set(memory_trace "${console_work}/memory.trace")
file(REMOVE "${memory_trace}")
expect_exit(memory_trace_run 0 ${console_common} --trace "${memory_trace}" +app.max_frames=3)
if(NOT EXISTS "${memory_trace}")
    record_error("memory_trace: no trace written")
else()
    file(READ "${memory_trace}" memory_text)
    foreach(memory_stage start stop)
        string(REGEX MATCHALL "COREAPPTRACE version=1 event=memory stage=${memory_stage} [^\n]*\n"
            memory_lines "${memory_text}")
        list(LENGTH memory_lines memory_count)
        if(NOT memory_count EQUAL 1)
            record_error("memory_trace: ${memory_count} stage=${memory_stage} lines, want 1: ${memory_text}")
            continue()
        endif()
        if(memory_lines MATCHES "^COREAPPTRACE version=1 event=memory stage=${memory_stage} rss=([1-9][0-9]*) peak=([0-9]+) virtual=([0-9]+)\n$")
            set(memory_rss "${CMAKE_MATCH_1}")
            set(memory_peak "${CMAKE_MATCH_2}")
            if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND memory_peak LESS memory_rss)
                record_error("memory_trace: stage=${memory_stage} peak=${memory_peak} < rss=${memory_rss}")
            endif()
        elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" OR
               NOT memory_lines MATCHES "^COREAPPTRACE version=1 event=memory stage=${memory_stage} result=unavailable\n$")
            record_error("memory_trace: malformed stage=${memory_stage} line: ${memory_lines}")
        endif()
    endforeach()
    if(NOT memory_text MATCHES "event=runtime_running\nCOREAPPTRACE version=1 event=memory stage=start ")
        record_error("memory_trace: stage=start does not follow runtime_running: ${memory_text}")
    endif()
    if(NOT memory_text MATCHES "event=memory stage=stop [^\n]*\nCOREAPPTRACE version=1 event=runtime_stopped\n")
        record_error("memory_trace: stage=stop does not precede runtime_stopped: ${memory_text}")
    endif()
endif()

expect_exit(console_unknown_cvar 2 ${console_common} --trace "${console_work}/u.trace" +no.such=1)
expect_last_error(console_unknown_cvar "console argument [0-9]+ \\(\\+no.such=1\\) failed: NOT_FOUND")
expect_exit(console_out_of_range 2 ${console_common} --trace "${console_work}/r.trace" +app.max_frames=-1)
expect_last_error(console_out_of_range "failed: OVERLOAD")
expect_exit(console_bad_value 2 ${console_common} --trace "${console_work}/b.trace" +app.max_frames=abc)
expect_last_error(console_bad_value "failed: INVALID")
expect_exit(console_missing_value 2 ${console_common} --trace "${console_work}/m.trace" +app.max_frames)
expect_last_error(console_missing_value "failed: INVALID")
expect_exit(console_missing_config 2 --config "${console_work}/missing.cfg")
expect_last_error(console_missing_config "could not apply --config")
expect_exit(console_config_no_value 2 --config)
expect_last_error(console_config_no_value "--config requires a nonempty path")
expect_exit(console_config_empty_value 2 --config=)
expect_last_error(console_config_empty_value "--config requires a nonempty path")
# A --config token that is the value of another option is not --config.
expect_exit(console_config_as_scenario_value 2 --scenario --config "${console_work}/missing.cfg")
expect_last_error(console_config_as_scenario_value "unknown or malformed argument")
expect_exit(console_config_as_last_scenario_value 2 --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --trace "${console_work}/s.trace"
    --scenario --config)
expect_last_error(console_config_as_last_scenario_value
    "event=console [^\n]* config=none\n[^\n]*stage=scenario")
file(REMOVE "${console_work}/s.trace")
expect_exit(console_config_as_plus_value 2 +app.max_frames --config "${console_work}/missing.cfg")
expect_last_error(console_config_as_plus_value "console argument [0-9]+ \\(\\+app.max_frames\\) failed: INVALID")
get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
if("${err}" MATCHES "could not apply --config|--config requires")
    record_error("console_config_as_plus_value: the +name value was read as --config: ${err}")
endif()
# The pre-pass skips the value of every option main() reads with take_value.
# Read next to this script: fixture ENGINE_CMAKE trees carry no main.c.
get_filename_component(core_app_main "${CMAKE_CURRENT_LIST_DIR}/../apps/core_app/main.c" ABSOLUTE)
set(core_app_main_text "")
if(EXISTS "${core_app_main}")
    file(READ "${core_app_main}" core_app_main_text)
else()
    record_error("core_app main.c not found next to the contract: ${core_app_main}")
endif()
string(REGEX MATCHALL "take_value\\(argc, argv, &i, \"--[a-z-]+\"" taken "${core_app_main_text}")
string(REGEX REPLACE "take_value\\(argc, argv, &i, \"(--[a-z-]+)\"" "\\1" taken "${taken}")
list(REMOVE_DUPLICATES taken)
string(REGEX MATCH "kValueOptions\\[\\] = {[^}]*}" value_table "${core_app_main_text}")
string(REGEX MATCHALL "\"--[a-z-]+\"" listed "${value_table}")
string(REPLACE "\"" "" listed "${listed}")
list(SORT taken)
list(SORT listed)
if(NOT taken STREQUAL listed)
    record_error("core_app kValueOptions (${listed}) differs from take_value options (${taken})")
endif()
foreach(console_bad_trace u r b m)
    if(EXISTS "${console_work}/${console_bad_trace}.trace")
        record_error("console argument failure reached core_app_run (${console_bad_trace}.trace)")
    endif()
endforeach()

# Log sinks (docs/superpowers/specs/2026-12-06-log-sinks-design.md §4.3). The one
# record every short record run logs, in every build, is the vfs.c INFO mount line.
if(NOT help_out MATCHES "--log-level LEVEL")
    record_error("help does not list --log-level LEVEL: ${help_out}")
endif()
if(NOT help_out MATCHES "--log-file PATH")
    record_error("help does not list --log-file PATH: ${help_out}")
endif()
set(log_work "${CONTRACT_BUILD_ROOT}/log")
file(REMOVE_RECURSE "${log_work}")
file(MAKE_DIRECTORY "${log_work}")
set(log_file "${log_work}/run.log")
# log.file is a string CVar (< 128 bytes), so the runs use a path relative to
# log_work: nested contract roots are too deep for an absolute one.
set(contract_working_directory "${log_work}")
string(ASCII 27 log_escape)

function(read_log_file name out_var)
    set(${out_var} "" PARENT_SCOPE)
    if(NOT EXISTS "${log_file}")
        record_error("${name}: --log-file did not create ${log_file}")
        return()
    endif()
    file(READ "${log_file}" text)
    set(${out_var} "${text}" PARENT_SCOPE)
endfunction()

expect_exit(log_file_written 0 ${console_common} --trace "${log_work}/a.trace" +app.max_frames=2
    --log-file run.log)
read_log_file(log_file_written log_text)
if(NOT log_text MATCHES "[0-9]+\\.[0-9][0-9][0-9][0-9][0-9][0-9] \\[INFO \\] vfs\\.c:[0-9]+ VFS: mounted")
    record_error("log_file_written: no INFO record in ${log_file}: ${log_text}")
endif()
if(log_text MATCHES "${log_escape}")
    record_error("log_file_written: color codes in the log file")
endif()
expect_exit(log_file_appends 0 ${console_common} --trace "${log_work}/a.trace" +app.max_frames=2
    --log-file=run.log)
read_log_file(log_file_appends log_text)
string(REGEX MATCHALL "VFS: mounted" log_mounts "${log_text}")
list(LENGTH log_mounts log_mount_count)
if(NOT log_mount_count EQUAL 2)
    record_error("log_file_appends: ${log_mount_count} mount records, want 2: ${log_text}")
endif()

file(REMOVE "${log_file}")
expect_exit(log_level_warn 0 ${console_common} --trace "${log_work}/b.trace" +app.max_frames=2
    --log-level WARN --log-file run.log)
get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
if(err MATCHES "\\[INFO \\]")
    record_error("log_level_warn: INFO reached stderr: ${err}")
endif()
read_log_file(log_level_warn log_text)
if(log_text MATCHES "\\[INFO \\]")
    record_error("log_level_warn: INFO records were written: ${log_text}")
endif()

file(REMOVE "${log_file}")
expect_exit(log_level_order 0 ${console_common} --trace "${log_work}/d.trace" +app.max_frames=2
    --log-level error +log.level=info --log-file run.log)
read_log_file(log_level_order log_text)
if(NOT log_text MATCHES "\\[INFO \\]")
    record_error("log_level_order: later +log.level=info did not win: ${log_text}")
endif()
file(REMOVE "${log_file}")
expect_exit(log_level_order_flag 0 ${console_common} --trace "${log_work}/d.trace" +app.max_frames=2
    +log.level=debug --log-level error +log.file run.log)
read_log_file(log_level_order_flag log_text)
if(log_text MATCHES "\\[INFO \\]")
    record_error("log_level_order_flag: later --log-level error did not win: ${log_text}")
endif()
file(REMOVE "${log_file}")

# System events: core_app dispatches level and shutdown events through
# break_system_event; a DEBUG listener logs each one. INFO hides them.
set(event_scenario "${log_work}/events.scenario")
file(WRITE "${event_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "3 level\n"
    "5 unload\n"
    "7 quit\n")
set(event_common --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${event_scenario}")
expect_exit(system_events_debug 0 ${event_common} --trace "${log_work}/ev.trace"
    --log-level DEBUG --log-file run.log)
read_log_file(system_events_debug log_text)
string(REGEX MATCHALL "system event: [a-z_]+ a=[0-9]+ b=[0-9]+" event_lines "${log_text}")
string(REPLACE ";" "\n" event_lines "${event_lines}")
set(event_expected
    "system event: level_load_start a=1 b=0"
    "system event: level_load_end a=1 b=1"
    "system event: level_load_start a=2 b=0"
    "system event: level_unload a=1 b=0"
    "system event: level_post_unload a=1 b=0"
    "system event: level_load_end a=2 b=1"
    "system event: level_unload a=2 b=0"
    "system event: level_post_unload a=2 b=0"
    "system event: shutdown a=0 b=0")
string(REPLACE ";" "\n" event_expected "${event_expected}")
if(NOT event_lines STREQUAL event_expected)
    record_error("system_events_debug: event sequence\n${event_lines}\nwant\n${event_expected}")
endif()
file(REMOVE "${log_file}")
expect_exit(system_events_info 0 ${event_common} --trace "${log_work}/ev2.trace"
    --log-file run.log)
read_log_file(system_events_info log_text)
if(log_text MATCHES "system event:")
    record_error("system_events_info: DEBUG events reached an INFO log: ${log_text}")
endif()
file(REMOVE "${log_file}")
# A checkpoint load is bracketed like a scenario load; a level still live at
# the end is destroyed by the coordinator stop, after SHUTDOWN.
set(event_ckpt_scenario "${log_work}/events_ckpt.scenario")
file(WRITE "${event_ckpt_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "3 save\n"
    "4 load\n"
    "6 quit\n")
file(REMOVE_RECURSE "${log_work}/events_ckpt")
expect_exit(system_events_checkpoint 0 --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${event_ckpt_scenario}"
    --checkpoint events_ckpt --trace "${log_work}/ev4.trace" --log-level DEBUG
    --log-file run.log)
read_log_file(system_events_checkpoint log_text)
string(REGEX MATCHALL "system event: [a-z_]+ a=[0-9]+ b=[0-9]+" event_lines "${log_text}")
string(REPLACE ";" "\n" event_lines "${event_lines}")
set(event_expected
    "system event: level_load_start a=1 b=0"
    "system event: level_load_end a=1 b=1"
    "system event: level_load_start a=2 b=0"
    "system event: level_unload a=1 b=0"
    "system event: level_post_unload a=1 b=0"
    "system event: level_load_end a=2 b=1"
    "system event: shutdown a=0 b=0"
    "system event: level_unload a=2 b=0"
    "system event: level_post_unload a=2 b=0")
string(REPLACE ";" "\n" event_expected "${event_expected}")
if(NOT event_lines STREQUAL event_expected)
    record_error("system_events_checkpoint: event sequence\n${event_lines}\nwant\n${event_expected}")
endif()
file(REMOVE "${log_file}")
# A checkpoint whose flow graph no longer parses is rejected after staging
# started: level_load_end b=0 and the old level stays.
if(DEFINED Python3_EXECUTABLE AND NOT Python3_EXECUTABLE STREQUAL "")
    set(event_bad_ckpt "${log_work}/events_ckpt_bad")
    file(REMOVE_RECURSE "${event_bad_ckpt}")
    file(COPY "${log_work}/events_ckpt/" DESTINATION "${event_bad_ckpt}")
    set(event_patch [=[
import struct
import sys
directory, name = sys.argv[1], sys.argv[2]
data = b"BFLW definitely-not-a-flow-graph\n"
with open(directory + "/" + name, "wb") as output:
    output.write(data)
digest = 14695981039346656037
for byte in data:
    digest ^= byte
    digest = (digest * 1099511628211) & 0xFFFFFFFFFFFFFFFF
with open(directory + "/manifest.core", "rb") as source:
    manifest = bytearray(source.read())
for index in range(struct.unpack_from("<I", manifest, 32)[0]):
    offset = 40 + index * 88
    length = struct.unpack_from("<I", manifest, offset + 4)[0]
    if bytes(manifest[offset + 24:offset + 24 + length]).decode() == name:
        struct.pack_into("<QQ", manifest, offset + 8, len(data), digest)
        break
else:
    raise SystemExit("manifest has no record for " + name)
with open(directory + "/manifest.core", "wb") as output:
    output.write(manifest)
]=])
    execute_process(COMMAND "${Python3_EXECUTABLE}" -c "${event_patch}" "${event_bad_ckpt}"
        flow_1.fg RESULT_VARIABLE event_patch_rc ERROR_VARIABLE event_patch_err)
    if(NOT event_patch_rc EQUAL 0)
        record_error("system_events_checkpoint_rejected: fixture: ${event_patch_err}")
    else()
        set(event_bad_ckpt_scenario "${log_work}/events_ckpt_bad.scenario")
        file(WRITE "${event_bad_ckpt_scenario}"
            "core-app-scenario 1\n"
            "seed 1\n"
            "fixed-dt-ns 16666667\n"
            "1 level\n"
            "4 load\n"
            "6 quit\n")
        expect_exit(system_events_checkpoint_rejected 0 --render=record --audio=record
            --fixed-step --assets "${engine_source_dir}/assets/core_app"
            --scenario "${event_bad_ckpt_scenario}" --checkpoint events_ckpt_bad
            --trace "${log_work}/ev6.trace" --log-level DEBUG --log-file run.log)
        read_log_file(system_events_checkpoint_rejected log_text)
        string(REGEX MATCHALL "system event: [a-z_]+ a=[0-9]+ b=[0-9]+" event_lines "${log_text}")
        string(REPLACE ";" "\n" event_lines "${event_lines}")
        set(event_expected
            "system event: level_load_start a=1 b=0"
            "system event: level_load_end a=1 b=1"
            "system event: level_load_start a=2 b=0"
            "system event: level_load_end a=2 b=0"
            "system event: shutdown a=0 b=0"
            "system event: level_unload a=1 b=0"
            "system event: level_post_unload a=1 b=0")
        string(REPLACE ";" "\n" event_expected "${event_expected}")
        if(NOT event_lines STREQUAL event_expected)
            record_error("system_events_checkpoint_rejected: event sequence\n${event_lines}\nwant\n${event_expected}")
        endif()
        file(REMOVE "${log_file}")
    endif()
endif()
# A first load that fails rolls back: no SHUTDOWN and no unload events.
set(event_first_bad "${log_work}/events_first_bad.scenario")
file(WRITE "${event_first_bad}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level ${log_work}/no-such-root\n"
    "3 quit\n")
expect_exit(system_events_rollback 2 --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${event_first_bad}"
    --trace "${log_work}/ev5.trace" --log-level DEBUG --log-file run.log)
read_log_file(system_events_rollback log_text)
string(REGEX MATCHALL "system event: [a-z_]+ a=[0-9]+ b=[0-9]+" event_lines "${log_text}")
string(REPLACE ";" "\n" event_lines "${event_lines}")
set(event_expected
    "system event: level_load_start a=1 b=0"
    "system event: level_load_end a=1 b=0")
string(REPLACE ";" "\n" event_expected "${event_expected}")
if(NOT event_lines STREQUAL event_expected)
    record_error("system_events_rollback: event sequence\n${event_lines}\nwant\n${event_expected}")
endif()
file(REMOVE "${log_file}")
# A rejected load still ends with level_load_end b=0.
set(event_bad_scenario "${log_work}/events_bad.scenario")
file(WRITE "${event_bad_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "2 level ${log_work}/no-such-root\n"
    "4 quit\n")
expect_exit(system_events_rejected 0 --render=record --audio=record --fixed-step
    --assets "${engine_source_dir}/assets/core_app" --scenario "${event_bad_scenario}"
    --trace "${log_work}/ev3.trace" --log-level DEBUG --log-file run.log)
read_log_file(system_events_rejected log_text)
if(NOT log_text MATCHES "system event: level_load_start a=2 b=0[^\n]*\n([^\n]*\n)*[^\n]*system event: level_load_end a=2 b=0")
    record_error("system_events_rejected: no failed level_load_end: ${log_text}")
endif()
file(REMOVE "${log_file}")

expect_exit(log_level_invalid 2 ${console_common} --trace "${log_work}/c.trace" +log.level=nope)
expect_last_error(log_level_invalid "core_app: invalid log.level 'nope'\n")
expect_exit(log_level_flag_invalid 2 --log-level loud)
expect_last_error(log_level_flag_invalid "core_app: invalid log.level 'loud'\n")
# --log-level is checked where it appears, not only after later overrides.
expect_exit(log_level_flag_invalid_overridden 2 ${console_common} --trace "${log_work}/i.trace"
    --log-level loud +log.level=info)
expect_last_error(log_level_flag_invalid_overridden "core_app: invalid log.level 'loud'\n")
expect_exit(log_level_missing 2 --log-level)
expect_last_error(log_level_missing "--log-level requires a nonempty value")
expect_exit(log_file_missing 2 --log-file=)
expect_last_error(log_file_missing "--log-file requires a nonempty path")
expect_exit(log_file_unwritable 2 ${console_common} --trace "${log_work}/e.trace"
    --log-file missing-dir/x.log)
expect_last_error(log_file_unwritable "could not open --log-file missing-dir/x\\.log\n")
# --log-file is not limited by the 127-byte CVar string capacity. The name
# is 150 bytes, but on Windows the full path must stay under MAX_PATH (260),
# so the name shrinks to what the work directory leaves (still > 127 bytes
# whenever that is possible, otherwise the case is skipped there).
string(LENGTH "${log_work}/" log_work_length)
set(log_long_length 150)
if(CMAKE_HOST_WIN32)
    math(EXPR log_long_length "259 - ${log_work_length} - 4")
    if(log_long_length GREATER 150)
        set(log_long_length 150)
    endif()
endif()
if(log_long_length GREATER 127)
    string(REPEAT "x" ${log_long_length} log_long_name)
    file(REMOVE "${log_work}/${log_long_name}.log")
    expect_exit(log_file_long_path 0 ${console_common} --trace "${log_work}/f.trace"
        +app.max_frames=2 --log-file "${log_long_name}.log")
    if(NOT EXISTS "${log_work}/${log_long_name}.log")
        record_error("log_file_long_path: a ${log_long_length}-byte --log-file name was not written")
    endif()
    file(REMOVE "${log_work}/${log_long_name}.log")
else()
    message(STATUS "log_file_long_path: NOT RUN (work directory leaves only ${log_long_length} bytes under MAX_PATH)")
endif()
# +log.file after --log-file wins, and vice versa.
file(REMOVE "${log_work}/first.log" "${log_work}/second.log")
expect_exit(log_file_order_plus_wins 0 ${console_common} --trace "${log_work}/g.trace"
    +app.max_frames=2 --log-file first.log +log.file=second.log)
if(EXISTS "${log_work}/first.log" OR NOT EXISTS "${log_work}/second.log")
    record_error("log_file_order_plus_wins: later +log.file did not win")
endif()
file(REMOVE "${log_work}/first.log" "${log_work}/second.log")
expect_exit(log_file_order_flag_wins 0 ${console_common} --trace "${log_work}/h.trace"
    +app.max_frames=2 +log.file=first.log --log-file second.log)
if(EXISTS "${log_work}/first.log" OR NOT EXISTS "${log_work}/second.log")
    record_error("log_file_order_flag_wins: later --log-file did not win")
endif()
file(REMOVE "${log_work}/first.log" "${log_work}/second.log")
# A log.file set by +exec counts at its argv position too; --config runs
# before argv, so a --log-file always beats it.
file(WRITE "${log_work}/first.cfg" "log.file first.log\n")
file(WRITE "${log_work}/second.cfg" "log.file second.log\n")
expect_exit(log_file_order_exec_wins 0 ${console_common} --trace "${log_work}/j.trace"
    +app.max_frames=2 --log-file first.log +exec "${log_work}/second.cfg")
if(EXISTS "${log_work}/first.log" OR NOT EXISTS "${log_work}/second.log")
    record_error("log_file_order_exec_wins: later +exec log.file did not win")
endif()
file(REMOVE "${log_work}/first.log" "${log_work}/second.log")
expect_exit(log_file_order_flag_after_exec_wins 0 ${console_common} --trace "${log_work}/k.trace"
    +app.max_frames=2 +exec "${log_work}/first.cfg" --log-file second.log)
if(EXISTS "${log_work}/first.log" OR NOT EXISTS "${log_work}/second.log")
    record_error("log_file_order_flag_after_exec_wins: later --log-file did not win")
endif()
file(REMOVE "${log_work}/first.log" "${log_work}/second.log")
expect_exit(log_file_order_flag_beats_config 0 ${console_common} --trace "${log_work}/l.trace"
    +app.max_frames=2 --log-file second.log --config "${log_work}/first.cfg")
if(EXISTS "${log_work}/first.log" OR NOT EXISTS "${log_work}/second.log")
    record_error("log_file_order_flag_beats_config: --config log.file beat --log-file")
endif()
file(REMOVE "${log_work}/first.log" "${log_work}/second.log"
    "${log_work}/first.cfg" "${log_work}/second.cfg")
foreach(log_bad_trace c e i)
    if(EXISTS "${log_work}/${log_bad_trace}.trace")
        record_error("log option failure reached core_app_run (${log_bad_trace}.trace)")
    endif()
endforeach()
unset(contract_working_directory)

if(NOT DEFINED NM OR "${NM}" STREQUAL "")
    contract_skip("NM was not provided")
endif()
if(NOT NM_CAPABLE)
    contract_skip("the selected toolchain/binary format has no supported nm scan")
endif()

if(DEFINED NM_WRAPPER AND NOT "${NM_WRAPPER}" STREQUAL "")
    if(NOT DEFINED NM_OUTPUT_FILE OR "${NM_OUTPUT_FILE}" STREQUAL "")
        message(FATAL_ERROR "NM_OUTPUT_FILE is required with NM_WRAPPER")
    endif()
    file(REMOVE "${NM_OUTPUT_FILE}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -DREAL_NM=${NM}
            -DBINARY=${CORE_APP}
            -DOUTPUT_FILE=${NM_OUTPUT_FILE}
            -DFILTER_SYMBOL=core_app_run
            -P ${NM_WRAPPER}
        RESULT_VARIABLE nm_rc
        OUTPUT_VARIABLE nm_out
        ERROR_VARIABLE nm_err
        TIMEOUT 20)
    if(EXISTS "${NM_OUTPUT_FILE}")
        file(READ "${NM_OUTPUT_FILE}" nm_out)
    endif()
else()
    execute_process(
        COMMAND "${NM}" --defined-only "${CORE_APP}"
        RESULT_VARIABLE nm_rc
        OUTPUT_VARIABLE nm_out
        ERROR_VARIABLE nm_err
        TIMEOUT 20)
endif()
if(NOT nm_rc EQUAL 0)
    contract_skip("nm does not support --defined-only for this binary: ${nm_err}")
endif()
if(NOT nm_out MATCHES "core_app_run")
    record_error("nm output did not expose required core_app_run symbol")
endif()
if(nm_out MATCHES "_for_test|test_hook")
    record_error("production core_app contains a test hook")
endif()
set(all_symbols "${nm_out}")
if(NOT DEFINED NM_WRAPPER OR "${NM_WRAPPER}" STREQUAL "")
    execute_process(
        COMMAND "${NM}" "${CORE_APP}"
        RESULT_VARIABLE all_nm_rc
        OUTPUT_VARIABLE all_symbols
        ERROR_VARIABLE all_nm_err
        TIMEOUT 20)
    if(NOT all_nm_rc EQUAL 0)
        record_error("full core_app symbol scan failed: ${all_nm_err}")
    endif()
endif()
if(all_symbols MATCHES "break_crash_upload_http")
    record_error("production core_app contains a break_crash_upload_http symbol")
endif()
if(NETWORK_TRANSPORT)
    if(NOT all_symbols MATCHES "break_runtime_world_session_register_subsystem")
        record_error("network World transport does not link runtime_world_session registration")
    endif()
    if(NOT all_symbols MATCHES "core_app_net_transport_world_adapter_register")
        record_error("network World transport does not expose adapter registration to core_app")
    endif()
else()
    if(all_symbols MATCHES "break_runtime_world_session_")
        record_error("offline core_app unexpectedly links runtime_world_session")
    endif()
endif()

file(REMOVE_RECURSE "${crash_validation_root}" "${crash_cli_work}/off-spool"
    "${crash_default_work}/pending" "${crash_default_work}/sent"
    "${crash_default_work}/discarded")
file(REMOVE "${crash_default_work}/crash.inbox")
get_property(errors GLOBAL PROPERTY CORE_APP_CONTRACT_ERRORS)
if(NOT errors STREQUAL "")
    if(errors STREQUAL "nm output did not expose required core_app_run symbol\n")
        message(STATUS "CORE_APP_NM_ONLY_MISSING_SYMBOL")
    endif()
    message(FATAL_ERROR "core_app target/CLI contract failed:\n${errors}")
endif()
message(STATUS "core_app target, real-process CLI, and symbol-scan contract passed")
