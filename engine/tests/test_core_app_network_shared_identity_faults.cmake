foreach(var CORE_APP NET_CLIENT IDENTITY_PROCESS KEYRING ASSET_DIR WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/live")

set(shared_file "${WORK_DIR}/live/shared.identity")
set(runner "${WORK_DIR}/process.sh")
set(common_args --render=record --audio=record --assets "${ASSET_DIR}" --fixed-step
    --scenario "${WORK_DIR}/held.scenario" --frames 20000)

set(identity_a "6465766963653061")
set(identity_e "6465766963653065")
set(identity_f "6465766963653066")
set(identity_g "6465766963653067")
set(psk_a "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(psk_e "102132435465768798a9bacbdcedfe0f102132435465768798a9bacbdcedfe0f")
set(psk_f "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100")
set(psk_g "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff")

file(WRITE "${WORK_DIR}/held.scenario"
    "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n20000 quit\n")
file(WRITE "${KEYRING}"
    "${identity_a} ${psk_a}\n"
    "${identity_e} ${psk_e}\n"
    "${identity_f} ${psk_f}\n"
    "${identity_g} ${psk_g}\n")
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
    get_property(tags GLOBAL PROPERTY CORE_APP_SHARED_IDENTITY_FAULT_TAGS)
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
    set_property(GLOBAL APPEND PROPERTY CORE_APP_SHARED_IDENTITY_FAULT_TAGS "${tag}")
    execute_process(COMMAND sh -c
        "sh ${quoted_runner} ${quoted_work} '${tag}' ${command_text}</dev/null >/dev/null 2>&1 & echo \$! > ${quoted_pid_tmp} && mv ${quoted_pid_tmp} ${quoted_pid}"
        RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        fail("could not start ${tag}: ${rc}")
    endif()
    wait_file("${WORK_DIR}/${tag}.pid")
endfunction()

function(wait_process tag)
    set(attempts 300)
    if(ARGC GREATER 1)
        set(attempts "${ARGV1}")
    endif()
    foreach(attempt RANGE 1 ${attempts})
        if(EXISTS "${WORK_DIR}/${tag}.rc")
            break()
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    endforeach()
    if(NOT EXISTS "${WORK_DIR}/${tag}.rc")
        fail("timed out waiting for ${WORK_DIR}/${tag}.rc")
    endif()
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

function(trace_count path needle out_var)
    set(count 0)
    if(EXISTS "${path}")
        shell_quote("${needle}" quoted_needle)
        shell_quote("${path}" quoted_path)
        execute_process(COMMAND sh -c
            "grep -F -c -- ${quoted_needle} ${quoted_path} 2>/dev/null || true"
            OUTPUT_VARIABLE grep_count RESULT_VARIABLE grep_rc)
        string(STRIP "${grep_count}" grep_count)
        if(grep_rc EQUAL 0 AND grep_count MATCHES "^[0-9]+$")
            set(count "${grep_count}")
        endif()
    endif()
    set(${out_var} "${count}" PARENT_SCOPE)
endfunction()

function(wait_trace_count path needle minimum attempts)
    foreach(attempt RANGE 1 ${attempts})
        trace_count("${path}" "${needle}" count)
        if(count GREATER_EQUAL minimum)
            return()
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    endforeach()
    set(trace_tail "")
    if(EXISTS "${path}")
        file(READ "${path}" trace)
        string(LENGTH "${trace}" trace_length)
        set(trace_start 0)
        if(trace_length GREATER 6000)
            math(EXPR trace_start "${trace_length} - 6000")
        endif()
        string(SUBSTRING "${trace}" "${trace_start}" -1 trace_tail)
    endif()
    fail("timed out waiting for ${needle} count >= ${minimum} in ${path}; tail:\n${trace_tail}")
endfunction()

function(refresh_load_count path out_var)
    trace_count("${path}" "result=loaded stage=none operation=refresh" direct)
    trace_count("${path}" "result=recovered stage=none operation=refresh outcome=loaded" recovered)
    math(EXPR count "${direct} + ${recovered}")
    set(${out_var} "${count}" PARENT_SCOPE)
endfunction()

function(wait_refresh_load path minimum attempts)
    foreach(attempt RANGE 1 ${attempts})
        refresh_load_count("${path}" count)
        if(count GREATER_EQUAL minimum)
            return()
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    endforeach()
    fail("timed out waiting for a loaded refresh in ${path}")
endfunction()

function(shared_record_matches identity expected_slot out_var)
    set(matches FALSE)
    if(EXISTS "${shared_file}")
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
        if(identity_lines EQUAL 1 AND expected_lines EQUAL 1)
            set(matches TRUE)
        endif()
    endif()
    set(${out_var} "${matches}" PARENT_SCOPE)
endfunction()

function(expect_shared_record identity expected_slot)
    shared_record_matches("${identity}" "${expected_slot}" matches)
    if(NOT matches)
        fail("shared directory does not contain exactly one ${identity} -> ${expected_slot} record")
    endif()
endfunction()

function(wait_shared_record identity expected_slot)
    foreach(attempt RANGE 1 60)
        shared_record_matches("${identity}" "${expected_slot}" matches)
        if(matches)
            return()
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    endforeach()
    fail("shared directory did not recover ${identity} -> ${expected_slot} within one sync window")
endfunction()

function(expect_no_shared_record identity)
    if(EXISTS "${shared_file}")
        file(STRINGS "${shared_file}" lines)
        foreach(line IN LISTS lines)
            if(line MATCHES "^${identity} [0-7]$")
                fail("shared directory unexpectedly contains ${identity}: ${line}")
            endif()
        endforeach()
    endif()
endfunction()

function(register_identity identity slot)
    execute_process(COMMAND "${IDENTITY_PROCESS}" register "${shared_file}" "${identity}" "${slot}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0 OR NOT out MATCHES "result=ok .*preferred=${slot}")
        fail("independent register ${identity} -> ${slot} exited ${rc}:\n${out}${err}")
    endif()
endfunction()

function(start_server)
    start_process(server ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --keyring-file "${KEYRING}" --identity-directory-shared-file "${shared_file}"
        --port-file "${WORK_DIR}/server.port" --net-poll-ms 1 --world-replication --prediction)
endfunction()

function(start_client tag identity psk expected_slot)
    set(ENV{CORE_APP_TEST_KEY_ID} "${identity}")
    set(ENV{CORE_APP_TEST_PSK} "${psk}")
    start_process("${tag}" "${NET_CLIENT}" "${WORK_DIR}/server.port" "${WORK_DIR}/${tag}.report"
        world-slot "${expected_slot}" "${WORK_DIR}/${tag}.hold")
    unset(ENV{CORE_APP_TEST_KEY_ID})
    unset(ENV{CORE_APP_TEST_PSK})
endfunction()

function(expect_client_ready tag identity expected_slot)
    wait_report("${WORK_DIR}/${tag}.report.initial" "${expected_slot}" "${identity}")
    wait_report("${WORK_DIR}/${tag}.report.ready" "${expected_slot}" "${identity}")
endfunction()

function(release_client tag)
    file(WRITE "${WORK_DIR}/${tag}.hold" "")
endfunction()

register_identity("${identity_a}" 2)
expect_shared_record("${identity_a}" 2)
start_server()
wait_file("${WORK_DIR}/server.port")

start_process(lock_holder "${IDENTITY_PROCESS}" hold "${shared_file}"
    "${WORK_DIR}/lock.ready" "${WORK_DIR}/lock.release")
wait_file("${WORK_DIR}/lock.ready")
start_client(e "${identity_e}" "${psk_e}" 0)
expect_client_ready(e "${identity_e}" 0)
expect_no_shared_record("${identity_e}")
wait_trace_count("${WORK_DIR}/server.trace"
    "event=identity_directory_shared result=busy stage=lock operation=register" 1 40)
file(WRITE "${WORK_DIR}/lock.release" "")
wait_process(lock_holder)
wait_shared_record("${identity_e}" 0)
message(STATUS "lock busy preserved E's World session and the next sync registered E -> 0")

file(RENAME "${WORK_DIR}/live" "${WORK_DIR}/offline")
start_client(f "${identity_f}" "${psk_f}" 1)
expect_client_ready(f "${identity_f}" 1)
wait_trace_count("${WORK_DIR}/server.trace"
    "event=identity_directory_shared result=failed stage=open operation=register" 1 40)
file(RENAME "${WORK_DIR}/offline" "${WORK_DIR}/live")
wait_shared_record("${identity_f}" 1)
expect_shared_record("${identity_e}" 0)
message(STATUS "missing parent preserved F's World session and the next sync registered F -> 1")

file(READ "${shared_file}" valid_directory)
file(WRITE "${WORK_DIR}/valid.identity" "${valid_directory}")
file(WRITE "${shared_file}" "garbage\n")
wait_trace_count("${WORK_DIR}/server.trace"
    "event=identity_directory_shared result=failed stage=parse operation=refresh" 1 100)
release_client(e)
wait_process(e)
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.5)
start_client(a "${identity_a}" "${psk_a}" 2)
wait_report("${WORK_DIR}/a.report.initial" 2 "${identity_a}")
wait_report("${WORK_DIR}/a.report.ready" 2 "${identity_a}")
trace_count("${WORK_DIR}/server.trace" "event=identity_directory_shared result=recovered" recoveries)
math(EXPR next_recovery "${recoveries} + 1")
file(WRITE "${WORK_DIR}/restore.tmp" "${valid_directory}")
file(RENAME "${WORK_DIR}/restore.tmp" "${shared_file}")
wait_trace_count("${WORK_DIR}/server.trace" "event=identity_directory_shared result=recovered"
    "${next_recovery}" 100)
message(STATUS "parse failure kept A's confirmed preference; A used slot 2 before refresh recovered")

refresh_load_count("${WORK_DIR}/server.trace" loads)
math(EXPR next_load "${loads} + 1")
register_identity("${identity_g}" 1)
wait_refresh_load("${WORK_DIR}/server.trace" "${next_load}" 100)
start_client(g "${identity_g}" "${psk_g}" 1)
wait_report("${WORK_DIR}/g.report.initial" 0 "${identity_g}")
release_client(f)
wait_process(f)
wait_report("${WORK_DIR}/g.report.ready" 1 "${identity_g}")
expect_shared_record("${identity_g}" 1)
message(STATUS "refresh loaded independent G -> 1; G migrated 0 -> 1 after F released slot 1")

release_client(a)
release_client(g)
wait_process(a)
wait_process(g)
wait_process(server 600)
if(EXISTS "${WORK_DIR}/server.port")
    fail("server left its port file")
endif()
wait_trace_count("${WORK_DIR}/server.trace" "event=network_identity_shared_stats" 1 1)
file(READ "${WORK_DIR}/server.trace" final_trace)
foreach(counter busy conflict overload failed durability_unknown saved loaded recovered)
    if(NOT final_trace MATCHES "event=network_identity_shared_stats[^\n]*${counter}=[0-9]+")
        fail("shared identity stats omit ${counter}")
    endif()
endforeach()
foreach(counter busy failed saved loaded recovered)
    if(NOT final_trace MATCHES "event=network_identity_shared_stats[^\n]*${counter}=[1-9][0-9]*")
        fail("shared identity stats did not count ${counter}")
    endif()
endforeach()
message(STATUS "all fault clients and the server exited cleanly; recovery counters are present")
