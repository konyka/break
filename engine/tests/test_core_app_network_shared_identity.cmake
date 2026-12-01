foreach(var CORE_APP NET_CLIENT KEYRING ASSET_DIR WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(shared_file "${WORK_DIR}/shared.identity")
set(runner "${WORK_DIR}/process.sh")
set(common_args --render=record --audio=record --assets "${ASSET_DIR}" --fixed-step
    --scenario "${WORK_DIR}/held.scenario" --frames 10000)

set(identity_a "6465766963653061")
set(identity_b "6465766963653062")
set(identity_c "6465766963653063")
set(identity_d "6465766963653064")
set(psk_a "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(psk_b "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff")
set(psk_c "102132435465768798a9bacbdcedfe0f102132435465768798a9bacbdcedfe0f")
set(psk_d "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100")

file(WRITE "${WORK_DIR}/held.scenario"
    "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n10000 quit\n")
file(WRITE "${KEYRING}"
    "${identity_a} ${psk_a}\n"
    "${identity_b} ${psk_b}\n"
    "${identity_c} ${psk_c}\n"
    "${identity_d} ${psk_d}\n")
file(WRITE "${runner}" [=[#!/bin/sh
work=$1
tag=$2
shift 2
child=
publish_rc() {
    rc=$1
    printf '%s\n' "$rc" > "$work/$tag.rc.tmp"
    mv "$work/$tag.rc.tmp" "$work/$tag.rc"
    exit "$rc"
}
terminate() {
    trap - HUP INT TERM
    if [ -n "$child" ]; then
        kill -TERM "$child" 2>/dev/null
        wait "$child"
        publish_rc "$?"
    fi
    publish_rc 143
}
trap terminate HUP INT TERM
"$@" > "$work/$tag.out" 2> "$work/$tag.err" &
child=$!
printf '%s\n' "$child" > "$work/$tag.pid.tmp"
mv "$work/$tag.pid.tmp" "$work/$tag.pid"
wait "$child"
publish_rc "$?"
]=])

function(shell_quote value out_var)
    string(REPLACE "'" "'\"'\"'" quoted "${value}")
    set(${out_var} "'${quoted}'" PARENT_SCOPE)
endfunction()

function(cleanup_processes)
    get_property(tags GLOBAL PROPERTY CORE_APP_SHARED_IDENTITY_TAGS)
    foreach(tag IN LISTS tags)
        if(NOT EXISTS "${WORK_DIR}/${tag}.rc")
            if(EXISTS "${WORK_DIR}/${tag}.wrapper.pid")
                file(READ "${WORK_DIR}/${tag}.wrapper.pid" wrapper)
                string(STRIP "${wrapper}" wrapper)
                if(wrapper MATCHES "^[0-9]+$")
                    execute_process(COMMAND sh -c "kill -TERM ${wrapper} 2>/dev/null || true")
                endif()
            endif()
            foreach(attempt RANGE 1 40)
                if(EXISTS "${WORK_DIR}/${tag}.rc")
                    break()
                endif()
                execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
            endforeach()
            if(NOT EXISTS "${WORK_DIR}/${tag}.rc")
                set(child_pid "")
                set(wrapper_pid "")
                if(EXISTS "${WORK_DIR}/${tag}.pid")
                    file(READ "${WORK_DIR}/${tag}.pid" child_pid)
                    string(STRIP "${child_pid}" child_pid)
                endif()
                if(EXISTS "${WORK_DIR}/${tag}.wrapper.pid")
                    file(READ "${WORK_DIR}/${tag}.wrapper.pid" wrapper_pid)
                    string(STRIP "${wrapper_pid}" wrapper_pid)
                endif()
                if(child_pid MATCHES "^[0-9]+$")
                    execute_process(COMMAND sh -c "kill -KILL ${child_pid} 2>/dev/null || true")
                endif()
                foreach(attempt RANGE 1 40)
                    if(EXISTS "${WORK_DIR}/${tag}.rc")
                        break()
                    endif()
                    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
                endforeach()
                if(NOT EXISTS "${WORK_DIR}/${tag}.rc" AND wrapper_pid MATCHES "^[0-9]+$")
                    execute_process(COMMAND sh -c "kill -KILL ${wrapper_pid} 2>/dev/null || true")
                endif()
            endif()
        endif()
    endforeach()
endfunction()

function(fail reason)
    cleanup_processes()
    message(FATAL_ERROR "${reason}")
endfunction()

function(wait_file path)
    foreach(attempt RANGE 1 300)
        if(EXISTS "${path}")
            return()
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    endforeach()
    fail("timed out waiting for ${path}")
endfunction()

function(start_process tag)
    set(command_text "")
    foreach(arg IN LISTS ARGN)
        shell_quote("${arg}" quoted_arg)
        string(APPEND command_text "${quoted_arg} ")
    endforeach()
    file(REMOVE "${WORK_DIR}/${tag}.pid" "${WORK_DIR}/${tag}.wrapper.pid"
                "${WORK_DIR}/${tag}.rc" "${WORK_DIR}/${tag}.out"
                "${WORK_DIR}/${tag}.err")
    shell_quote("${runner}" quoted_runner)
    shell_quote("${WORK_DIR}" quoted_work)
    shell_quote("${WORK_DIR}/${tag}.wrapper.pid.tmp" quoted_pid_tmp)
    shell_quote("${WORK_DIR}/${tag}.wrapper.pid" quoted_pid)
    set_property(GLOBAL APPEND PROPERTY CORE_APP_SHARED_IDENTITY_TAGS "${tag}")
    execute_process(COMMAND sh -c
        "sh ${quoted_runner} ${quoted_work} '${tag}' ${command_text}</dev/null >/dev/null 2>&1 & echo \$! > ${quoted_pid_tmp} && mv ${quoted_pid_tmp} ${quoted_pid}"
        RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        fail("could not start ${tag}: ${rc}")
    endif()
    wait_file("${WORK_DIR}/${tag}.pid")
endfunction()

function(wait_process tag)
    wait_file("${WORK_DIR}/${tag}.rc")
    file(READ "${WORK_DIR}/${tag}.rc" rc)
    string(STRIP "${rc}" rc)
    if(NOT rc MATCHES "^[0-9]+$" OR NOT rc EQUAL 0)
        set(out "")
        set(err "")
        if(EXISTS "${WORK_DIR}/${tag}.out")
            file(READ "${WORK_DIR}/${tag}.out" out)
        endif()
        if(EXISTS "${WORK_DIR}/${tag}.err")
            file(READ "${WORK_DIR}/${tag}.err" err)
        endif()
        fail("${tag} exited ${rc}:\n${out}${err}")
    endif()
endfunction()

function(wait_report path expected_slot expected_identity)
    wait_file("${path}")
    file(READ "${path}" report)
    if(NOT report MATCHES "^slot=${expected_slot} identity=${expected_identity} packets=[1-9][0-9]*\n$")
        fail("unexpected report ${path}:\n${report}")
    endif()
endfunction()

function(wait_report_packets path expected_slot expected_identity minimum_packets)
    set(latest "")
    foreach(attempt RANGE 1 300)
        if(EXISTS "${path}")
            file(READ "${path}" latest)
            if(latest MATCHES "^slot=${expected_slot} identity=${expected_identity} packets=([1-9][0-9]*)\n$")
                if(CMAKE_MATCH_1 GREATER_EQUAL minimum_packets)
                    return()
                endif()
            endif()
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    endforeach()
    fail("timed out waiting for ${path} packets>=${minimum_packets}; latest:\n${latest}")
endfunction()

function(start_server tag port_file)
    start_process("${tag}" ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
        --trace /dev/null
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --keyring-file "${KEYRING}" --identity-directory-shared-file "${shared_file}"
        --port-file "${port_file}" --net-poll-ms 1 --world-replication --prediction)
endfunction()

function(start_client tag port_file identity psk expected_slot)
    set(ENV{CORE_APP_TEST_KEY_ID} "${identity}")
    set(ENV{CORE_APP_TEST_PSK} "${psk}")
    start_process("${tag}" "${NET_CLIENT}" "${port_file}" "${WORK_DIR}/${tag}.report"
        world-slot "${expected_slot}" "${WORK_DIR}/${tag}.hold")
    unset(ENV{CORE_APP_TEST_KEY_ID})
    unset(ENV{CORE_APP_TEST_PSK})
endfunction()

function(expect_shared_record identity expected_slot)
    if(NOT EXISTS "${shared_file}")
        fail("shared directory does not contain ${identity} -> ${expected_slot}")
    endif()
    file(STRINGS "${shared_file}" lines)
    set(identity_lines 0)
    set(expected_lines 0)
    foreach(line IN LISTS lines)
        if(line MATCHES "^${identity} [0-7]$")
            math(EXPR identity_lines "${identity_lines} + 1")
        endif()
        if(line STREQUAL "${identity} ${expected_slot}")
            math(EXPR expected_lines "${expected_lines} + 1")
        endif()
    endforeach()
    if(NOT identity_lines EQUAL 1 OR NOT expected_lines EQUAL 1)
        fail("shared directory does not contain exactly one ${identity} -> ${expected_slot} record")
    endif()
endfunction()

function(expect_port_removed port_file)
    if(EXISTS "${port_file}")
        fail("server left its port file: ${port_file}")
    endif()
endfunction()

function(expect_client_ready tag identity expected_slot)
    wait_report("${WORK_DIR}/${tag}.report.initial" "${expected_slot}" "${identity}")
    wait_report("${WORK_DIR}/${tag}.report.ready" "${expected_slot}" "${identity}")
endfunction()

function(release_client tag)
    file(WRITE "${WORK_DIR}/${tag}.hold" "")
endfunction()

start_server(server_a "${WORK_DIR}/server_a.port")
wait_file("${WORK_DIR}/server_a.port")
start_client(a_b "${WORK_DIR}/server_a.port" "${identity_b}" "${psk_b}" 0)
expect_client_ready(a_b "${identity_b}" 0)
start_client(a_c "${WORK_DIR}/server_a.port" "${identity_c}" "${psk_c}" 1)
expect_client_ready(a_c "${identity_c}" 1)
start_client(a_a "${WORK_DIR}/server_a.port" "${identity_a}" "${psk_a}" 2)
expect_client_ready(a_a "${identity_a}" 2)
expect_shared_record("${identity_a}" 2)
release_client(a_b)
release_client(a_c)
release_client(a_a)
wait_process(a_b)
wait_process(a_c)
wait_process(a_a)
wait_process(server_a)
expect_port_removed("${WORK_DIR}/server_a.port")
message(STATUS "scenario A: B=0 C=1 A=2; all clients and server exited cleanly")

start_server(server_b "${WORK_DIR}/server_b.port")
wait_file("${WORK_DIR}/server_b.port")
start_client(b_d "${WORK_DIR}/server_b.port" "${identity_d}" "${psk_d}" 0)
expect_client_ready(b_d "${identity_d}" 0)
start_client(b_b "${WORK_DIR}/server_b.port" "${identity_b}" "${psk_b}" 1)
expect_client_ready(b_b "${identity_b}" 1)
start_client(b_c "${WORK_DIR}/server_b.port" "${identity_c}" "${psk_c}" 2)
expect_client_ready(b_c "${identity_c}" 2)
start_client(b_a "${WORK_DIR}/server_b.port" "${identity_a}" "${psk_a}" 2)
wait_report("${WORK_DIR}/b_a.report.initial" 3 "${identity_a}")
wait_report_packets("${WORK_DIR}/b_a.report.progress" 3 "${identity_a}" 72)
release_client(b_c)
wait_process(b_c)
wait_report("${WORK_DIR}/b_a.report.ready" 2 "${identity_a}")
wait_report("${WORK_DIR}/b_a.report.initial" 3 "${identity_a}")
expect_shared_record("${identity_a}" 2)
release_client(b_d)
release_client(b_b)
release_client(b_a)
wait_process(b_d)
wait_process(b_b)
wait_process(b_a)
wait_process(server_b)
expect_port_removed("${WORK_DIR}/server_b.port")
expect_shared_record("${identity_a}" 2)
message(STATUS "scenario B: D=0 B=1 C=2, A initial=3 final=2; all processes exited cleanly")
