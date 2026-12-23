foreach(var CORE_APP WORK_DIR TLS_CERT TLS_KEY SCENARIO ASSET_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SCENARIO}" --frames 180
            --network --bind 127.0.0.1:0 --world-replication --voice=fake --voice-relay
            --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
            --net-poll-ms 1 --trace "${WORK_DIR}/server.trace"
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/server.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/client.trace
            -DCLIENT_VOICE_RELAY=ON
            -DCLIENT_AUDIO=null
            -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 server_rc)
list(GET results 1 client_rc)
set(server_trace "")
set(client_trace "")
if(EXISTS "${WORK_DIR}/server.trace")
    file(READ "${WORK_DIR}/server.trace" server_trace)
endif()
if(EXISTS "${WORK_DIR}/client.trace")
    file(READ "${WORK_DIR}/client.trace" client_trace)
endif()
if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_server_null: server=${server_rc} client=${client_rc}\n${out}\n${err}\n${server_trace}\n${client_trace}")
endif()
if(EXISTS "${WORK_DIR}/server.port")
    message(FATAL_ERROR "voice_server_null: server left its port file")
endif()
string(REGEX MATCH "event=network_stats [^\n]*" server_stats "${server_trace}")
if(NOT server_stats MATCHES " voice_frames_sent=([0-9]+) " OR CMAKE_MATCH_1 LESS 20)
    message(FATAL_ERROR "voice_server_null: production server sent too few native frames\n${server_stats}")
endif()
string(REGEX MATCH "event=network_client_stats [^\n]*" stats "${client_trace}")
foreach(field "errors=0 " "voice_relays=0 " "voice_server_invalid=0 "
              "voice_playback_write_failures=0")
    string(FIND "${stats}" "${field}" at)
    if(at LESS 0)
        message(FATAL_ERROR "voice_server_null: missing ${field}\n${stats}")
    endif()
endforeach()
foreach(field voice_server_accepted voice_server_frames voice_server_concealed)
    if(NOT stats MATCHES " ${field}=([0-9]+) ")
        message(FATAL_ERROR "voice_server_null: missing ${field}\n${stats}")
    endif()
    set(${field} "${CMAKE_MATCH_1}")
endforeach()
if(voice_server_accepted LESS 20 OR voice_server_frames LESS 20)
    message(FATAL_ERROR "voice_server_null: insufficient native receive/output\n${stats}")
endif()
if(NOT stats MATCHES " voice_server_peak=([0-9]+)( |$)" OR CMAKE_MATCH_1 LESS 1000)
    message(FATAL_ERROR "voice_server_null: native voice is silent\n${stats}")
endif()
if(NOT stats MATCHES " voice_playback_frames=([0-9]+) ")
    message(FATAL_ERROR "voice_server_null: missing playback frames\n${stats}")
endif()
set(playback "${CMAKE_MATCH_1}")
math(EXPR expected "${voice_server_frames}+${voice_server_concealed}")
if(NOT playback EQUAL expected)
    message(FATAL_ERROR "voice_server_null: playback=${playback} expected=${expected}\n${stats}")
endif()
if(NOT stats MATCHES " voice_playback_samples=([0-9]+) ")
    message(FATAL_ERROR "voice_server_null: missing playback samples\n${stats}")
endif()
set(samples "${CMAKE_MATCH_1}")
math(EXPR expected_samples "${playback}*480")
if(NOT samples EQUAL expected_samples)
    message(FATAL_ERROR "voice_server_null: samples=${samples} expected=${expected_samples}\n${stats}")
endif()
message(STATUS "production server native voice reached the production remote null AudioSystem")
