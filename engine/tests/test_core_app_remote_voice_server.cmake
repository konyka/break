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
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_server.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_server_mix
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_server.port"
            "${WORK_DIR}/voice-server.report" voice_server --ca "${TLS_CERT}"
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(report "")
set(trace "")
if(EXISTS "${WORK_DIR}/voice-server.report")
    file(READ "${WORK_DIR}/voice-server.report" report)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_server: peer=${peer_rc} client=${client_rc}\n${out}\n${err}\n${report}")
endif()
if(EXISTS "${WORK_DIR}/voice_server.port")
    message(FATAL_ERROR "voice_server: peer left its port file")
endif()
string(FIND "${report}" "client failures=0" success_at)
if(success_at LESS 0)
    message(FATAL_ERROR "voice_server: native receiver/stats contract failed\n${report}")
endif()
foreach(field "voice_sources=2 " "voice_accepted=40 " "voice_invalid=1 "
              "voice_server_accepted=20 " "voice_server_invalid=2 "
              "voice_playback_frames=0 " "voice_playback_samples=0 " "native_enabled=1")
    string(FIND "${report}" "${field}" at)
    if(at LESS 0)
        message(FATAL_ERROR "voice_server: relay/native boundary failed: ${field}\n${report}")
    endif()
endforeach()
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_server_off.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_server_mix
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_server_off.port"
            "${WORK_DIR}/voice-server-off.report" voice_server_off --ca "${TLS_CERT}"
    RESULTS_VARIABLE off_results OUTPUT_VARIABLE off_out ERROR_VARIABLE off_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET off_results 0 off_peer_rc)
list(GET off_results 1 off_client_rc)
set(off_report "")
if(EXISTS "${WORK_DIR}/voice-server-off.report")
    file(READ "${WORK_DIR}/voice-server-off.report" off_report)
endif()
if(NOT off_peer_rc EQUAL 0 OR NOT off_client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_server_off: peer=${off_peer_rc} client=${off_client_rc}\n${off_out}\n${off_err}\n${off_report}")
endif()
string(FIND "${off_report}" "native_enabled=0" native_off)
string(FIND "${off_report}" "client failures=0" off_success)
if(native_off LESS 0 OR off_success LESS 0)
    message(FATAL_ERROR "voice_server_off: default config received native voice\n${off_report}")
endif()
message(STATUS "production remote client received native server voice without playback")
