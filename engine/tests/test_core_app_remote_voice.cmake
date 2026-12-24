set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP REMOTE_PEER REMOTE_CLIENT WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_mix.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_mix
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/voice_mix.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-voice.trace
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(trace "")
if(EXISTS "${WORK_DIR}/production-voice.trace")
    file(READ "${WORK_DIR}/production-voice.trace" trace)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_mix: peer=${peer_rc} launcher=${client_rc}\n${out}\n${err}\n${trace}")
endif()
if(EXISTS "${WORK_DIR}/voice_mix.port")
    message(FATAL_ERROR "voice_mix: peer left its port file")
endif()
string(REGEX MATCH "event=network_client_stats [^\n]*" stats "${trace}")
foreach(field "errors=0 " "voice_relays=42 " "voice_relay_invalid=1 " "voice_sources=2 "
              "voice_sources_refused=0 " "voice_accepted=40 " "voice_invalid=1 " "voice_clipped=0 "
              "voice_playback_frames=0 " "voice_playback_samples=0 "
              "voice_playback_write_failures=0 " "voice_server_accepted=0 "
              "voice_server_invalid=0 " "voice_server_frames=0 "
              "voice_server_concealed=0 " "voice_server_peak=0 "
              "voice_capture_frames=0 " "voice_frames_sent=0 "
              "voice_sequence_gaps=0 " "voice_send_failures=0")
    string(FIND "${stats}" "${field}" at)
    if(at LESS 0)
        message(FATAL_ERROR "voice_mix: missing ${field}\n${stats}")
    endif()
endforeach()
if(NOT stats MATCHES " voice_mixed_frames=([0-9]+) " OR CMAKE_MATCH_1 LESS 20)
    message(FATAL_ERROR "voice_mix: fewer than 20 mixed frames\n${stats}")
endif()
if(NOT stats MATCHES " voice_peak=([0-9]+)( |$)" OR CMAKE_MATCH_1 LESS 5000)
    message(FATAL_ERROR "voice_mix: peak does not show two summed sources\n${stats}")
endif()
message(STATUS "production core_app client mixed two relayed voice sources")
