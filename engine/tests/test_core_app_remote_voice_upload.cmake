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
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_upload_loss.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_upload
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_upload_loss.port"
            "${WORK_DIR}/voice-upload-loss.report" voice_upload_device_lost --ca "${TLS_CERT}"
    RESULTS_VARIABLE loss_results OUTPUT_VARIABLE loss_out ERROR_VARIABLE loss_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET loss_results 0 loss_peer_rc)
list(GET loss_results 1 loss_client_rc)
set(loss_report "")
if(EXISTS "${WORK_DIR}/voice-upload-loss.report")
    file(READ "${WORK_DIR}/voice-upload-loss.report" loss_report)
endif()
if(loss_peer_rc EQUAL 0 OR NOT loss_client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_upload_device_lost: peer=${loss_peer_rc} client=${loss_client_rc}\n${loss_out}\n${loss_err}\n${loss_report}")
endif()
string(FIND "${loss_report}" "client failures=0" loss_success)
if(loss_success LESS 0)
    message(FATAL_ERROR "voice_upload_device_lost: worker error was masked\n${loss_report}")
endif()
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_drain.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_drain
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_drain.port"
            "${WORK_DIR}/voice-drain.report" voice_drain --ca "${TLS_CERT}"
    RESULTS_VARIABLE drain_results OUTPUT_VARIABLE drain_out ERROR_VARIABLE drain_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET drain_results 0 drain_peer_rc)
list(GET drain_results 1 drain_client_rc)
set(drain_report "")
if(EXISTS "${WORK_DIR}/voice-drain.report")
    file(READ "${WORK_DIR}/voice-drain.report" drain_report)
endif()
if(NOT drain_peer_rc EQUAL 0 OR NOT drain_client_rc EQUAL 0)
    message(FATAL_ERROR
        "voice_drain: peer=${drain_peer_rc} client=${drain_client_rc}\n${drain_out}\n${drain_err}\n${drain_report}")
endif()
string(FIND "${drain_report}" "client failures=0" drain_success)
if(drain_success LESS 0)
    message(FATAL_ERROR "voice_drain: live transport was not drained\n${drain_report}")
endif()
set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(world_voice_failures "")
foreach(mode voice_world voice_world_threaded)
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
                --assets "${REMOTE_TEST_SOURCE_DIR}/../assets/core_app"
                --scenario "${REMOTE_TEST_SOURCE_DIR}/data/core_app_network_loopback.scenario"
                --trace "${WORK_DIR}/${mode}-server.trace"
                --network --bind 127.0.0.1:0 --world-replication --voice-relay
                --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
                --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/${mode}.port"
                --net-poll-ms 1
        COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${good_psk}"
                "${REMOTE_CLIENT}" "${WORK_DIR}/${mode}.port"
                "${WORK_DIR}/${mode}.report" "${mode}" --ca "${TLS_CERT}"
        RESULTS_VARIABLE world_results OUTPUT_VARIABLE world_out ERROR_VARIABLE world_err
        TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET world_results 0 world_server_rc)
    list(GET world_results 1 world_client_rc)
    set(world_report "")
    if(EXISTS "${WORK_DIR}/${mode}.report")
        file(READ "${WORK_DIR}/${mode}.report" world_report)
    endif()
    if(NOT world_server_rc EQUAL 0 OR NOT world_client_rc EQUAL 0)
        string(APPEND world_voice_failures
            "${mode}: server=${world_server_rc} client=${world_client_rc}\n${world_out}\n${world_err}\n${world_report}\n")
    endif()
    string(FIND "${world_report}" "client failures=0" world_success)
    if(world_success LESS 0)
        string(APPEND world_voice_failures
            "${mode}: segmented capture/upload contract failed\n${world_report}\n")
    endif()
    if(EXISTS "${WORK_DIR}/${mode}.port")
        string(APPEND world_voice_failures "${mode}: server left its port file\n")
    endif()
endforeach()
if(NOT world_voice_failures STREQUAL "")
    message(FATAL_ERROR "${world_voice_failures}")
endif()
message(STATUS "production remote client uploaded real CoreAppVoice BRV2 frames with a worker")
message(STATUS "segmented World runs resumed manual and threaded voice capture")
