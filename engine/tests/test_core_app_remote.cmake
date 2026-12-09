set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP REMOTE_CLIENT REMOTE_PEER ASSET_DIR SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
if(NOT DEFINED OPENSSL_EXECUTABLE OR "${OPENSSL_EXECUTABLE}" STREQUAL "")
    find_program(REMOTE_OPENSSL NAMES openssl REQUIRED)
else()
    set(REMOTE_OPENSSL "${OPENSSL_EXECUTABLE}")
endif()
if(NOT MODE STREQUAL "auth" AND NOT MODE STREQUAL "world")
    message(FATAL_ERROR "unknown MODE=${MODE}")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

execute_process(
    COMMAND "${REMOTE_CLIENT}" --self-test "${WORK_DIR}/self-test.report"
    RESULT_VARIABLE self_test_rc OUTPUT_VARIABLE self_test_out ERROR_VARIABLE self_test_err
    TIMEOUT 30)
if(NOT self_test_rc EQUAL 0)
    file(READ "${WORK_DIR}/self-test.report" self_test_report)
    message(FATAL_ERROR "remote self-test failed:\n${self_test_report}\n${self_test_err}")
endif()

execute_process(
    COMMAND "${REMOTE_OPENSSL}" req -x509 -newkey rsa:2048 -nodes -days 1
        -subj "/CN=BreakRemoteWrongCA"
        -keyout "${WORK_DIR}/wrong-ca.key" -out "${WORK_DIR}/wrong-ca.pem"
    RESULT_VARIABLE wrong_ca_rc OUTPUT_QUIET ERROR_VARIABLE wrong_ca_err TIMEOUT 30)
if(NOT wrong_ca_rc EQUAL 0)
    message(FATAL_ERROR "could not create the independent wrong CA using ${REMOTE_OPENSSL}: ${wrong_ca_rc}: ${wrong_ca_err}")
endif()

set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(bad_psk  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff")

function(run_auth_case name ca_file server_psk client_psk expected_client_rc)
    set(ENV{CORE_APP_TEST_PSK} "${server_psk}")
    execute_process(
        COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
            --trace "${WORK_DIR}/${name}.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/${name}.port"
            --net-poll-ms 1
        COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${client_psk}"
            "${REMOTE_CLIENT}" "${WORK_DIR}/${name}.port" "${WORK_DIR}/${name}.report"
            auth --ca "${ca_file}"
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    set(report "")
    if(EXISTS "${WORK_DIR}/${name}.report")
        file(READ "${WORK_DIR}/${name}.report" report)
    endif()
    if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL expected_client_rc)
        message(FATAL_ERROR
            "${name}: server=${server_rc}, client=${client_rc}, expected=${expected_client_rc}\n"
            "${report}\n${err}")
    endif()
    if(expected_client_rc EQUAL 0)
        if(NOT report MATCHES "remote_auth result=0 welcomes=1 session=[1-9][0-9]* protocol_errors=0 applied_packets=0")
            message(FATAL_ERROR "${name}: successful authentication was not observed:\n${report}")
        endif()
    else()
        if(report MATCHES "remote_auth result=0 " OR
           NOT report MATCHES "welcomes=0" OR NOT report MATCHES "applied_packets=0")
            message(FATAL_ERROR "${name}: failed authentication changed remote state:\n${report}")
        endif()
    endif()
    if(EXISTS "${WORK_DIR}/${name}.port")
        message(FATAL_ERROR "${name}: server left its port file")
    endif()
endfunction()

function(run_world_case)
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
            --trace "${WORK_DIR}/world.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/world.port"
            --net-poll-ms 1 --world-replication
        COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${good_psk}"
            "${REMOTE_CLIENT}" "${WORK_DIR}/world.port" "${WORK_DIR}/world.report"
            reload --ca "${TLS_CERT}" --target 3
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    set(report "")
    if(EXISTS "${WORK_DIR}/world.report")
        file(READ "${WORK_DIR}/world.report" report)
    endif()
    if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL 0)
        message(FATAL_ERROR "world: server=${server_rc} client=${client_rc}\n${report}\n${err}")
    endif()
    if(NOT report MATCHES "remote_world result=0 welcomes=1 session=[1-9][0-9]*" OR
       NOT report MATCHES "level=2 snapshot=[1-9][0-9]* tick=[1-9][0-9]* entities=[1-9][0-9]* world_entities=[1-9][0-9]*" OR
       NOT report MATCHES "client failures=0")
        message(FATAL_ERROR "world: client did not rebuild and acknowledge level 1 full/delta plus level 2 full:\n${report}")
    endif()
    if(NOT report MATCHES "applied=([1-9][0-9]*) rebased=1 acks=([1-9][0-9]*) need_full=0 errors=0")
        message(FATAL_ERROR "world: invalid application/acknowledgement counts:\n${report}")
    endif()
    set(applied_count "${CMAKE_MATCH_1}")
    set(ack_count "${CMAKE_MATCH_2}")
    if(applied_count LESS 3 OR NOT applied_count EQUAL ack_count)
        message(FATAL_ERROR "world: every applied packet must be acknowledged:\n${report}")
    endif()
    string(REGEX MATCHALL "COREAPPTRACE version=1 event=network_client_world [^\n]*" packets "${report}")
    list(LENGTH packets packet_count)
    if(packet_count LESS 3)
        message(FATAL_ERROR "world: expected at least three application records:\n${report}")
    endif()
    string(REGEX MATCHALL "remote_world_packet target=[0-9]+ snapshot_ok=1 [^\n]*" snapshot_packets "${report}")
    list(LENGTH snapshot_packets snapshot_packet_count)
    if(NOT snapshot_packet_count EQUAL 4)
        message(FATAL_ERROR "world: independent target/final snapshots were not all valid:\n${report}")
    endif()
    list(GET packets 0 first)
    list(GET packets 1 second)
    if(NOT first MATCHES "level=([0-9]+) tick=([0-9]+) snapshot=([1-9][0-9]*) entities=([1-9][0-9]*)")
        message(FATAL_ERROR "world: malformed first target:\n${first}")
    endif()
    set(first_level "${CMAKE_MATCH_1}")
    set(first_tick "${CMAKE_MATCH_2}")
    set(first_snapshot "${CMAKE_MATCH_3}")
    set(first_entities "${CMAKE_MATCH_4}")
    if(NOT second MATCHES "level=([0-9]+) tick=([0-9]+) snapshot=([1-9][0-9]*) entities=([1-9][0-9]*)")
        message(FATAL_ERROR "world: malformed second target:\n${second}")
    endif()
    set(second_level "${CMAKE_MATCH_1}")
    set(second_tick "${CMAKE_MATCH_2}")
    set(second_snapshot "${CMAKE_MATCH_3}")
    set(second_entities "${CMAKE_MATCH_4}")
    if(NOT first_level EQUAL second_level OR NOT first_tick LESS second_tick OR
       first_snapshot STREQUAL second_snapshot OR NOT first_entities EQUAL second_entities)
        message(FATAL_ERROR "world: target tick/identity/entity validation failed:\n${first}\n${second}")
    endif()
    string(REGEX MATCH "COREAPPTRACE version=1 event=network_client_world level=2 tick=([1-9][0-9]*) snapshot=([1-9][0-9]*) entities=([1-9][0-9]*)" first_level2 "${report}")
    if("${first_level2}" STREQUAL "")
        message(FATAL_ERROR "world: no valid level 2 World record")
    endif()
    if(second_snapshot STREQUAL "${CMAKE_MATCH_2}")
        message(FATAL_ERROR "world: level 2 did not produce a new target")
    endif()
    string(REGEX MATCH "COREAPPTRACE version=1 event=network_client_rebaseline accepted=2 presented=1 snapshot=[1-9][0-9]* entities=2" rebaseline_record "${report}")
    string(FIND "${report}" "${rebaseline_record}" rebaseline_at)
    string(FIND "${report}" "${first_level2}" first_level2_at)
    if("${rebaseline_record}" STREQUAL "" OR rebaseline_at LESS 0 OR
       first_level2_at LESS 0 OR NOT rebaseline_at LESS first_level2_at)
        message(FATAL_ERROR "world: presentation advanced before the new full or rebaseline is missing")
    endif()
    file(READ "${WORK_DIR}/world.trace" server_trace)
    if(NOT server_trace MATCHES "event=network_world_stats" OR
       NOT server_trace MATCHES "full_publishes=2" OR
       NOT server_trace MATCHES "delta_publishes=([1-9][0-9]*)")
        message(FATAL_ERROR "world: server did not publish level 1 full/delta and level 2 full")
    endif()
    string(REGEX MATCHALL "event=network_session result=authenticated" server_sessions "${server_trace}")
    list(LENGTH server_sessions server_session_count)
    if(NOT server_session_count EQUAL 1 OR
       NOT server_trace MATCHES "session_welcomes_sent=1")
        message(FATAL_ERROR "world: level change did not retain one authenticated session")
    endif()

    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
            --trace "${WORK_DIR}/production.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/production.port"
            --net-poll-ms 1 --world-replication
        COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/production.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-client.trace
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
        RESULTS_VARIABLE production_results OUTPUT_VARIABLE production_out
        ERROR_VARIABLE production_err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET production_results 0 production_server_rc)
    list(GET production_results 1 production_client_rc)
    if(NOT production_server_rc EQUAL 0 OR NOT production_client_rc EQUAL 0)
        message(FATAL_ERROR
            "production remote: server=${production_server_rc} client=${production_client_rc}\n"
            "${production_out}\n${production_err}")
    endif()
    file(READ "${WORK_DIR}/production-client.trace" production_trace)
    if(NOT production_trace MATCHES "event=network_client_rebaseline accepted=2 presented=1 snapshot=[1-9][0-9]* entities=2" OR
       NOT production_trace MATCHES "event=network_client_world level=2")
        message(FATAL_ERROR "production remote: no actual rebaseline or level 2 World")
    endif()
    if(NOT production_trace MATCHES "event=network_client_stats session=1 level=2 .*applied=([1-9][0-9]*) rebased=1 acks=([1-9][0-9]*) need_full=0 errors=0 entities=2")
        message(FATAL_ERROR "production remote: invalid final stats")
    endif()
    set(production_applied "${CMAKE_MATCH_1}")
    set(production_acks "${CMAKE_MATCH_2}")
    if(production_applied LESS 3 OR NOT production_applied EQUAL production_acks)
        message(FATAL_ERROR "production remote: applied/ack counts diverged")
    endif()
    if(EXISTS "${WORK_DIR}/production.port")
        message(FATAL_ERROR "production remote: server left its port file")
    endif()
    if(EXISTS "${WORK_DIR}/world.port")
        message(FATAL_ERROR "world: server left its port file")
    endif()
endfunction()

function(run_peer_case peer_mode)
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    if(peer_mode STREQUAL "coalesce")
        file(WRITE "${WORK_DIR}/tls12.cnf"
            "openssl_conf = openssl_init\n\n[openssl_init]\nssl_conf = ssl_sect\n\n"
            "[ssl_sect]\nsystem_default = system_default_sect\n\n"
            "[system_default_sect]\nMaxProtocol = TLSv1.2\n")
        set(ENV{OPENSSL_CONF} "${WORK_DIR}/tls12.cnf")
    endif()
    if(peer_mode STREQUAL "coalesce")
        set(client_mode auth)
    elseif(peer_mode STREQUAL "partial")
        set(client_mode failure)
    elseif(peer_mode STREQUAL "trace_failure")
        set(client_mode trace_failure)
    elseif(peer_mode STREQUAL "send_reset")
        set(client_mode send_failure)
    else()
        set(client_mode "${peer_mode}")
    endif()
    execute_process(
        COMMAND "${REMOTE_PEER}" "${WORK_DIR}/${peer_mode}.port" "${TLS_CERT}" "${TLS_KEY}" "${peer_mode}"
        COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${good_psk}"
            "${REMOTE_CLIENT}" "${WORK_DIR}/${peer_mode}.port" "${WORK_DIR}/${peer_mode}.report"
            ${client_mode} --ca "${TLS_CERT}"
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
    unset(ENV{CORE_APP_TEST_PSK})
    unset(ENV{OPENSSL_CONF})
    list(GET results 0 peer_rc)
    list(GET results 1 client_rc)
    set(report "")
    if(EXISTS "${WORK_DIR}/${peer_mode}.report")
        file(READ "${WORK_DIR}/${peer_mode}.report" report)
    endif()
    if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
        message(FATAL_ERROR "${peer_mode}: peer=${peer_rc} client=${client_rc}\n${report}\n${err}")
    endif()
    if(peer_mode STREQUAL "coalesce" AND
       NOT report MATCHES "remote_auth result=0 welcomes=1")
        message(FATAL_ERROR "coalesce: client did not authenticate after the coalesced flight")
    endif()
    if(peer_mode STREQUAL "partial" AND
       NOT report MATCHES "remote_failure first=1 second=8 applied=1 acks=1 errors=1 mirror=0")
        message(FATAL_ERROR "partial: truncated input or the failed rerun was accepted:\n${report}")
    endif()
    if(peer_mode STREQUAL "poller_mod" AND
       NOT report MATCHES "remote_poller_failure connect=8 rerun=8 calls=1 welcomes=0 applied=0 errors=0")
        message(FATAL_ERROR "poller_mod: setup error reached TLS or changed protocol stats:\n${report}")
    endif()
    if(peer_mode STREQUAL "send_reset" AND
       NOT report MATCHES "remote_send_failure first=8 second=8 applied=1 acks=0 errors=0 calls=1 terminal=1")
        message(FATAL_ERROR "send_reset: no terminal send failure or the failure was accepted:\n${report}")
    endif()
    if(EXISTS "${WORK_DIR}/${peer_mode}.port")
        message(FATAL_ERROR "${peer_mode}: peer left its port file")
    endif()
endfunction()

if(MODE STREQUAL "auth")
    run_auth_case(valid "${TLS_CERT}" "${good_psk}" "${good_psk}" 0)
    run_auth_case(wrong_ca "${WORK_DIR}/wrong-ca.pem" "${good_psk}" "${good_psk}" 1)
    run_auth_case(wrong_psk "${TLS_CERT}" "${good_psk}" "${bad_psk}" 1)
    run_peer_case(coalesce)
    run_peer_case(poller_mod)
    run_peer_case(welcome_rejected)
    run_peer_case(welcome_invalid)
    run_peer_case(trace_failure)
    run_peer_case(stats_failure)
    run_peer_case(send_reset)
    run_peer_case(partial)
    message(STATUS "core_app_remote self-test, TLS CA, AUTH-v2 and negative paths passed")
else()
    run_world_case()
    message(STATUS "core_app_remote full/delta and acknowledgement path passed")
endif()
