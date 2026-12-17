# Production core_app --prediction --level-users server and production
# core_app --connect --level-users client. The client's scenario holds D
# (strafe right) from frame 150 to 400; the server must apply those
# movement inputs to the client's level user (ax=8) and move it along +x,
# and the client must see its inputs acknowledged without protocol errors.
foreach(var CORE_APP REMOTE_CLIENT ASSET_DIR SERVER_SCENARIO SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
execute_process(
    COMMAND "${REMOTE_CLIENT}" --prediction-context-self-test
    RESULT_VARIABLE prediction_context_self_test_rc
    OUTPUT_VARIABLE prediction_context_self_test_out
    ERROR_VARIABLE prediction_context_self_test_err)
if(NOT prediction_context_self_test_rc EQUAL 0)
    message(FATAL_ERROR "level user move: prediction context self-test failed\n"
        "${prediction_context_self_test_out}${prediction_context_self_test_err}")
endif()
execute_process(
    COMMAND "${REMOTE_CLIENT}" --prediction-view-self-test
    RESULT_VARIABLE prediction_view_self_test_rc
    OUTPUT_VARIABLE prediction_view_self_test_out
    ERROR_VARIABLE prediction_view_self_test_err)
if(NOT prediction_view_self_test_rc EQUAL 0)
    message(FATAL_ERROR "level user move: prediction view self-test failed\n"
        "${prediction_view_self_test_out}${prediction_view_self_test_err}")
endif()
set(ENV{CORE_APP_TEST_PSK} "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --prediction --level-users
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_LEVEL_USERS=1
        -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
    message(FATAL_ERROR "level user move: missing results: ${results}\n${out}\n${err}")
endif()
list(GET results 0 server_rc)
list(GET results 1 client_rc)
set(server_trace "")
set(production_trace "")
if(EXISTS "${WORK_DIR}/server.trace")
    file(READ "${WORK_DIR}/server.trace" server_trace)
endif()
if(EXISTS "${WORK_DIR}/production.trace")
    file(READ "${WORK_DIR}/production.trace" production_trace)
endif()
if(NOT "${server_rc}" STREQUAL "0" OR NOT "${client_rc}" STREQUAL "0")
    message(FATAL_ERROR "level user move: server=${server_rc} client=${client_rc}\n${out}\n${err}")
endif()

string(REGEX MATCH
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=[0-9]+ applied=([1-9][0-9]*) rebased=0 acks=([1-9][0-9]*) need_full=0 errors=0 entities=10 "
    client_world "${production_trace}")
if(client_world STREQUAL "")
    message(FATAL_ERROR "level user move: the client did not apply the level-user World\n${production_trace}")
endif()
string(REGEX MATCH
    "fire_quit_requested=1 move_last_tick=([1-9][0-9]*) move_batches_sent=([1-9][0-9]*) move_snapshots=([1-9][0-9]*) move_acked_tick=([1-9][0-9]*) move_window_full=([0-9]+)"
    client_move "${production_trace}")
if(client_move STREQUAL "")
    message(FATAL_ERROR "level user move: no acknowledged movement stats\n${production_trace}")
endif()
set(last_tick "${CMAKE_MATCH_1}")
set(acked_tick "${CMAKE_MATCH_4}")
if(acked_tick GREATER last_tick)
    message(FATAL_ERROR "level user move: acked ${acked_tick} past produced ${last_tick}")
endif()

string(REGEX MATCH "event=network_prediction_stats opened=1 closed=1 batches=([1-9][0-9]*) applied=([1-9][0-9]*) rejected=0 apply_failed=0 "
    server_prediction "${server_trace}")
if(server_prediction STREQUAL "")
    message(FATAL_ERROR "level user move: the server refused or failed movement batches\n"
        "${server_prediction}")
endif()
set(server_applied "${CMAKE_MATCH_2}")
if(NOT server_applied EQUAL acked_tick AND server_applied LESS acked_tick)
    message(FATAL_ERROR "level user move: server applied ${server_applied} < client acked ${acked_tick}")
endif()

string(REGEX MATCHALL "event=level_user tick=[0-9]+ generation=1 slot=0 ax=8 ay=0 x=[-0-9.e+]+"
    strafes "${server_trace}")
list(LENGTH strafes strafe_count)
if(strafe_count LESS 8)
    message(FATAL_ERROR "level user move: the server applied ${strafe_count} strafe inputs\n")
endif()
# Frames without a queued input keep the last input (the reference's network
# input handler reuses its current input every frame), so while D is held
# the server strafes on more frames than it consumed strafe inputs: one
# unbroken run of ax=8 frames, longer than the inputs the client sent.
string(REGEX MATCHALL "slot=0 ax=[0-9-]+ ay=0" slot0_frames "${server_trace}")
set(strafe_run 0)
set(longest_strafe_run 0)
set(strafe_runs 0)
foreach(frame IN LISTS slot0_frames)
    if(frame STREQUAL "slot=0 ax=8 ay=0")
        if(strafe_run EQUAL 0)
            math(EXPR strafe_runs "${strafe_runs} + 1")
        endif()
        math(EXPR strafe_run "${strafe_run} + 1")
        if(strafe_run GREATER longest_strafe_run)
            set(longest_strafe_run ${strafe_run})
        endif()
    else()
        set(strafe_run 0)
    endif()
endforeach()
if(NOT strafe_runs EQUAL 1)
    message(FATAL_ERROR "level user move: the strafe broke into ${strafe_runs} runs; idle frames must reuse the last input")
endif()
string(REGEX MATCHALL "event=level_user tick=[0-9]+ generation=1 slot=0 ax=-?[0-9]+ ay=-?[0-9]+ x=[-0-9.e+]+"
    all_moves "${server_trace}")
list(GET all_moves 0 first_move)
list(GET all_moves -1 last_move)
string(REGEX REPLACE ".* x=" "" first_x "${first_move}")
string(REGEX REPLACE ".* x=" "" last_x "${last_move}")
if(NOT last_x GREATER first_x)
    message(FATAL_ERROR "level user move: x did not grow (${first_x} -> ${last_x})")
endif()
string(REGEX MATCHALL "event=level_user tick=[0-9]+ generation=1 slot=0 ax=-?[0-9]+ ay=-?[0-9]+ x=[-0-9.e+]+"
    moves "${server_trace}")
foreach(move IN LISTS moves)
    if(NOT move MATCHES " ax=(0|8) ay=0 ")
        message(FATAL_ERROR "level user move: unexpected input ${move}")
    endif()
endforeach()
# The client decodes every BRPS character state; its last authoritative
# position is the server's position for the acknowledged input tick, which
# is one of the positions the server traced for this level user.
string(REGEX MATCH "move_character_valid=1 move_character_x=([-0-9.e+]+) move_character_y=([-0-9.e+]+) move_character_z=([-0-9.e+]+)"
    client_character "${production_trace}")
if(client_character STREQUAL "")
    message(FATAL_ERROR "level user move: the client decoded no character state\n${production_trace}")
endif()
set(client_x "${CMAKE_MATCH_1}")
if(NOT client_x GREATER 5)
    message(FATAL_ERROR "level user move: the client's authoritative x ${client_x} did not follow the strafe")
endif()
string(FIND "${server_trace}" " slot=0 ax=0 ay=0 x=${client_x} " client_x_at)
string(FIND "${server_trace}" " slot=0 ax=8 ay=0 x=${client_x} " client_x_strafe_at)
if(client_x_at LESS 0 AND client_x_strafe_at LESS 0)
    message(FATAL_ERROR "level user move: client x ${client_x} is not a server position")
endif()
# The client keeps the server's collision contexts (BRCC) and matches every
# BRPS character's collision fingerprint against the context for its input
# tick, the input the local character prediction will step on.
string(REGEX MATCH "move_contexts=([1-9][0-9]*) move_context_revision=([1-9][0-9]*) move_context_matched=([1-9][0-9]*) move_context_mismatched=0 move_context_pending=([0-9]+)"
    client_context "${production_trace}")
if(client_context STREQUAL "")
    message(FATAL_ERROR "level user move: no matched collision contexts\n${production_trace}")
endif()
set(context_matched "${CMAKE_MATCH_3}")
string(REGEX MATCH "event=network_prediction_context_stats published=[0-9]+ sent=([1-9][0-9]*) send_failed=0"
    server_context "${server_trace}")
if(server_context STREQUAL "")
    message(FATAL_ERROR "level user move: the server sent no collision context")
endif()
# The client predicts its own character locally on server simulation steps,
# including repeated inputs for idle steps, and converges exactly whenever no
# real input remains pending after reconciliation.
string(REGEX MATCH "predict_valid=1 predict_inputs=([1-9][0-9]*) predict_reconciles=([1-9][0-9]*) predict_corrections=0 predict_replayed=([0-9]+) predict_converged=([1-9][0-9]*) predict_failures=0 predict_deferred=0 predict_aligned=([1-9][0-9]*) predict_aligned_mispredicted=0 predict_x=([-0-9.e+]+) predict_idle_steps=([1-9][0-9]*) predict_timing_resyncs=0"
    client_predict "${production_trace}")
if(client_predict STREQUAL "")
    message(FATAL_ERROR "level user move: no exact server-step reconciliation\n${production_trace}")
endif()
set(predict_inputs "${CMAKE_MATCH_1}")
set(predict_reconciles "${CMAKE_MATCH_2}")
set(predict_replayed "${CMAKE_MATCH_3}")
set(predict_converged "${CMAKE_MATCH_4}")
set(predict_aligned "${CMAKE_MATCH_5}")
set(predict_aligned_mispredicted "0")
set(predict_x "${CMAKE_MATCH_6}")
set(predict_idle_steps "${CMAKE_MATCH_7}")
string(REGEX MATCHALL
    "COREAPPTRACE version=1 event=network_client_prediction_present entity=3 predicted=([-0-9.e+]+),([-0-9.e+]+),([-0-9.e+]+) authoritative=([-0-9.e+]+),([-0-9.e+]+),([-0-9.e+]+)"
    prediction_presents "${production_trace}")
list(LENGTH prediction_presents prediction_present_count)
if(prediction_present_count LESS 1)
    message(FATAL_ERROR "level user move: no prediction presentation records\n${production_trace}")
endif()
foreach(prediction_present IN LISTS prediction_presents)
    string(REGEX MATCH
        "predicted=([-0-9.e+]+),([-0-9.e+]+),([-0-9.e+]+) authoritative=([-0-9.e+]+),([-0-9.e+]+),([-0-9.e+]+)"
        prediction_present_values "${prediction_present}")
    if(prediction_present_values STREQUAL "")
        message(FATAL_ERROR "level user move: malformed prediction presentation record: ${prediction_present}")
    endif()
    set(prediction_present_x "${CMAKE_MATCH_1}")
    set(prediction_present_predicted "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3}")
    set(prediction_present_authoritative "${CMAKE_MATCH_4},${CMAKE_MATCH_5},${CMAKE_MATCH_6}")
    if(prediction_present_predicted STREQUAL prediction_present_authoritative)
        message(FATAL_ERROR "level user move: prediction presentation did not differ: ${prediction_present}")
    endif()
endforeach()
# Equality is intentionally not traced. When final convergence makes predicted
# == authoritative, the last emitted x can therefore differ from final predict_x;
# the final stats and exact-convergence assertions remain authoritative.
# When the server took exactly one simulation step per acknowledged input
# (BRPS sim_step), the client ran the same steps on the same collision
# context, so the prediction must match the server byte for byte.
if(NOT predict_aligned_mispredicted EQUAL 0)
    message(FATAL_ERROR "level user move: ${predict_aligned_mispredicted} of ${predict_aligned} step-aligned reconciles mispredicted")
endif()
if(NOT predict_inputs EQUAL last_tick)
    message(FATAL_ERROR "level user move: predicted ${predict_inputs} of ${last_tick} inputs")
endif()
if(predict_reconciles LESS acked_tick)
    message(FATAL_ERROR "level user move: ${predict_reconciles} reconciles for ${acked_tick} acknowledged inputs")
endif()
if(NOT acked_tick EQUAL last_tick)
    message(FATAL_ERROR "level user move: completion drained to ${acked_tick} of ${last_tick} inputs")
endif()
if(NOT predict_x GREATER 5)
    message(FATAL_ERROR "level user move: the predicted x ${predict_x} did not follow the strafe")
endif()
message(STATUS "production level-user movement: strafes=${strafe_count} applied=${server_applied} acked=${acked_tick} x ${first_x} -> ${last_x} client_x=${client_x} contexts_matched=${context_matched} predicted=${predict_inputs} reconciles=${predict_reconciles} replayed=${predict_replayed} converged=${predict_converged} deferred=0 aligned=${predict_aligned} idle_steps=${predict_idle_steps} timing_resyncs=0 predict_x=${predict_x} present_records=${prediction_present_count} last_present_x=${prediction_present_x}")
