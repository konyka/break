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
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_upload.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_upload
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_upload.port"
            "${WORK_DIR}/voice-upload.report" voice_upload --ca "${TLS_CERT}"
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(report "")
if(EXISTS "${WORK_DIR}/voice-upload.report")
    file(READ "${WORK_DIR}/voice-upload.report" report)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_upload: peer=${peer_rc} client=${client_rc}\n${out}\n${err}\n${report}")
endif()
if(EXISTS "${WORK_DIR}/voice_upload.port")
    message(FATAL_ERROR "voice_upload: peer left its port file")
endif()
string(FIND "${report}" "client failures=0" success_at)
if(success_at LESS 0)
    message(FATAL_ERROR "voice_upload: threaded capture/upload contract failed\n${report}")
endif()
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_upload_failure.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_upload
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_upload_failure.port"
            "${WORK_DIR}/voice-upload-failure.report" voice_upload_send_failure --ca "${TLS_CERT}"
    RESULTS_VARIABLE failure_results OUTPUT_VARIABLE failure_out ERROR_VARIABLE failure_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET failure_results 0 failure_peer_rc)
list(GET failure_results 1 failure_client_rc)
set(failure_report "")
if(EXISTS "${WORK_DIR}/voice-upload-failure.report")
    file(READ "${WORK_DIR}/voice-upload-failure.report" failure_report)
endif()
if(failure_peer_rc EQUAL 0 OR NOT failure_client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_upload_send_failure: peer=${failure_peer_rc} client=${failure_client_rc}\n${failure_out}\n${failure_err}\n${failure_report}")
endif()
string(FIND "${failure_report}" "client failures=0" failure_success)
if(failure_success LESS 0)
    message(FATAL_ERROR "voice_upload_send_failure: wrong failure accounting\n${failure_report}")
endif()
message(STATUS "production remote client uploaded real CoreAppVoice BRV2 frames with a worker")
