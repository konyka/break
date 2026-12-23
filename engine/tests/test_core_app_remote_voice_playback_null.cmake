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
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_playback_null.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_mix
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/voice_playback_null.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-voice-null.trace
            -DCLIENT_VOICE_RELAY=ON
            -DCLIENT_AUDIO=null
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
    message(FATAL_ERROR
        "voice_playback_null: peer/client did not finish\n${out}\n${err}\n${trace}")
endif()
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(trace "")
if(EXISTS "${WORK_DIR}/production-voice-null.trace")
    file(READ "${WORK_DIR}/production-voice-null.trace" trace)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_playback_null: peer=${peer_rc} launcher=${client_rc}\n${out}\n${err}\n${trace}")
endif()
if(EXISTS "${WORK_DIR}/voice_playback_null.port")
    message(FATAL_ERROR "voice_playback_null: peer left its port file")
endif()
string(REGEX MATCH "event=network_client_stats [^\n]*" stats "${trace}")
foreach(field "errors=0 " "voice_relays=42 " "voice_relay_invalid=1 " "voice_sources=2 "
              "voice_sources_refused=0 " "voice_accepted=40 " "voice_invalid=1 " "voice_clipped=0 "
              "voice_playback_write_failures=0 " "voice_server_accepted=0 "
              "voice_server_invalid=0 " "voice_server_frames=0 "
              "voice_server_concealed=0 " "voice_server_peak=0")
    string(FIND "${stats}" "${field}" at)
    if(at LESS 0)
        message(FATAL_ERROR "voice_playback_null: missing ${field}\n${stats}")
    endif()
endforeach()
if(NOT stats MATCHES " voice_peak=([0-9]+)( |$)" OR CMAKE_MATCH_1 LESS 5000)
    message(FATAL_ERROR "voice_playback_null: missing two-source peak\n${stats}")
endif()
if(NOT stats MATCHES " voice_mixed_frames=([0-9]+) ")
    message(FATAL_ERROR "voice_playback_null: missing mixed frame count\n${stats}")
endif()
set(mixed "${CMAKE_MATCH_1}")
if(NOT stats MATCHES " voice_mixed_concealed=([0-9]+) ")
    message(FATAL_ERROR "voice_playback_null: missing concealed frame count\n${stats}")
endif()
set(concealed "${CMAKE_MATCH_1}")
if(NOT stats MATCHES " voice_playback_frames=([0-9]+) ")
    message(FATAL_ERROR "voice_playback_null: missing playback frame count\n${stats}")
endif()
set(playback "${CMAKE_MATCH_1}")
if(playback LESS 20)
    message(FATAL_ERROR "voice_playback_null: fewer than 20 playback frames\n${stats}")
endif()
math(EXPR expected_frames "${mixed}+${concealed}")
if(NOT playback EQUAL expected_frames)
    message(FATAL_ERROR
        "voice_playback_null: playback=${playback} expected=${expected_frames}\n${stats}")
endif()
if(NOT stats MATCHES " voice_playback_samples=([0-9]+) ")
    message(FATAL_ERROR "voice_playback_null: missing playback sample count\n${stats}")
endif()
set(samples "${CMAKE_MATCH_1}")
math(EXPR expected_samples "${playback}*480")
if(NOT samples EQUAL expected_samples)
    message(FATAL_ERROR
        "voice_playback_null: samples=${samples} expected=${expected_samples}\n${stats}")
endif()
message(STATUS "production core_app played mixed peer voice through the null AudioSystem")
