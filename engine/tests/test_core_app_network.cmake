# Drives the test_core_app_network_* tests (MODE below).
#
# MODE=loopback: starts the real core_app with --network next to
# test_core_app_net_client. CMake runs the COMMANDs of one execute_process
# concurrently, so the server and the peer run at the same time. Then the
# same scenario runs offline, and every non-network trace line must be
# byte-identical: hostile network input never changes the simulation.
#
# The server and the client are COMMANDs of one execute_process, which CMake
# connects as a pipeline (server stdout -> client stdin). The client never
# reads stdin and core_app writes nothing to stdout, so the pipe stays empty.
#
# MODE=start_failure: every start failure must exit 2 with a rejected stage,
# leave no port file, and (in sanitizer trees) report no leak. A keyring
# file that does not load fails at stage=keyring. --network with both
# --psk-env and --keyring-file, or with neither, is a usage error.
#
# MODE=keyring: like single, but the server reads its key from
# --keyring-file (a break_keyring file listing the peer's coreapp1 key and
# one other device) instead of --psk-env.
#
# MODE=late_auth: the server ticks every millisecond and one peer waits
# about a second between TLS and AUTH. The authentication deadline is wall
# clock, so the peer must still authenticate and receive a snapshot.
#
# MODE=voice: like loopback with --voice=fake; one peer decodes 30 BRV2
# voice messages, and the non-network trace must equal an offline
# --voice=fake run. The server drops a voice frame it cannot send at once
# (for example while a clock reply is still unprocessed), so sequence gaps
# are allowed up to voice_frames_skipped. The peer then sends 20 tone frames
# back, a duplicate and one wrong-rate frame, and must still receive the next
# snapshot (checked in the client). The server must have received and played
# all 20 (the tail is flushed when the peer closes), concealed none, dropped
# the other two, and seen the tone's peak.
#
# MODE=voice_relay: the server runs with --voice-relay. Peer A sends the
# same tone burst; peer B must receive exactly the 20 frames the server
# accepted, all tagged with A's session, in order, and decodable. A gets
# none of its own frames back. B also sends a relay message the server has
# no handler for and must stay connected.
#
# MODE=voice_relay_off: the same peers without --voice-relay; B must
# receive no relay message.
#
# MODE=voice_mute: --voice-relay server. Peer B sends a malformed mute and
# mutes A twice; A's first burst must not reach B. B unmutes A once and
# mutes 17 unknown ids (the 17th is rejected, the list holds 16); A's
# second burst (sequences 20..39) must reach B in full.
#
# MODE=voice_flood: --voice-relay server. Peer A sends 200 frames at once,
# far above the voice rate limit (120 frames/s, burst 64). The server must
# refuse some before decoding them, keep the session open, and relay only
# frames it accepted; B must receive exactly the relayed count.
#
# MODE=aspect: --aspect-replication server. The peer applies both fixed-handle
# baselines through BRFG reassembly, then returns reversed/duplicate fragments
# and a BRA1 schema mismatch. The server must drain one apply and one reject.
#
# MODE=world: --world-replication server. The peer rebuilds the server's full
# and delta BRWD targets only at drain, then returns a full, a base-mismatched
# delta and a recovery full. BRWC ACK/NEED_FULL controls barrier server drain.
#
# MODE=prediction: --prediction server. The peer predicts its own body with
# core_app_prediction_step and sends input batches (0x400c) that overlap and
# repeat ticks; one batch carries an input out of range on x, one an input
# with ax 0 and ay out of range, and one does not decode. Every server
# snapshot (0x400d) must equal the peer's own state for that tick, and the
# networked trace must equal the offline one.
#
# MODE=world_reliable: --world-replication --world-reliable server. The peer
# ACKs each World packet and checks 60 consecutive target ticks: no tick may
# be skipped and each delta builds on the previous target.
#
# MODE=world_prediction: --world-replication --prediction server. The peer
# holds the ACK of the first World full, sends three prediction inputs that
# accelerate on both axes, waits for the server's snapshot of the last one,
# then ACKs and rebuilds World packets until its slot entity (components
# 7..12) equals the state it computed with core_app_prediction_step (x 9,
# vx 3 in 7 and 8; y -11, vy -6 in 11 and 12; a slot left at x 0 or y 0
# fails) and component 10 equals its own AUTH v2 key_id. Exactly one slot is
# occupied, at least one delta is applied, and the full fits the 64-fragment
# packet limit.
#
# MODE=world_reliable_prediction: --world-replication --world-reliable
# --prediction server. The peer holds the ACK of the first World full while it
# sends the three world_prediction inputs and waits for the server's snapshot
# of the last one, then ACKs that full and each of the next 59 packets as soon
# as it is whole: no target tick may be skipped and each delta builds on the
# previous target. It rebuilds all 60 in order into its World afterwards; all
# eight slot entities must carry components 7..12 after every packet, and its
# slot must equal x 9, vx 3 (a slot left at x 0 fails) with y and vy 0 (its
# inputs have ay 0), its own AUTH v2 key_id in component 10 and exactly one
# slot occupied.
#
# MODE=world_prediction_interest: --world-replication --prediction
# --prediction-interest-radius 5 server reading a two-device keyring. Peer A
# (coreapp1) stays at 0 and applies every World packet; peer B (device02)
# authenticates after A's first full and moves to 8, 5, 13 and 5, and A ACKs
# each packet only after B's move is confirmed. B's slot must be in A's World
# exactly when B is within 5 of A (5 is the boundary), at B's position; A's
# own slot is always there; B leaves and re-enters twice, each time as a
# delta; A's World session never needs a full and the server sends exactly
# one full per peer.
#
# MODE=world_reliable_prediction_interest: --world-replication --world-reliable
# --prediction --prediction-interest-radius 5 server with the two-device
# keyring of world_prediction_interest. A ACKs every World packet as soon as it
# is whole; B authenticates after A's third packet and makes the same moves
# (8, 5, 13, 5), A reading 40 packets after each confirmed move. A rebuilds
# every packet in order once both are closed: no target tick may be skipped,
# each delta builds on the previous target, the first packets (logged before
# A's slot is occupied) hold only the fixed objects and A's unoccupied slot,
# after that A's own slot is always there, and B's slot is there exactly when
# B is within 5 of A, so the collapsed views run unopened, absent, b0, absent,
# b5, absent, b5. Each change of
# B's presence is a delta and A never needs a full. A's first packet is the
# full of whichever tick the server published when A's connection opened
# (the client's connect races core_app's first ticks), and A's packets then
# cover the following ticks without a gap. B never ACKs its first full, so
# exactly one log reader, B's, is evicted.
#
# MODE=offline: the same scenario twice without --network must give
# byte-identical traces with no network line. In a build without the
# transport, nm must find no break_net_/break_session_/snow_/Snow symbol.
foreach(var MODE CORE_APP ASSET_DIR SCENARIO WORK_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(common_args --render=record --audio=record --assets "${ASSET_DIR}" --fixed-step
    --scenario "${SCENARIO}")
if(MODE STREQUAL "voice")
    list(APPEND common_args --voice=fake)
endif()

function(run_offline name)
    execute_process(
        COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args} --trace "${WORK_DIR}/${name}.trace"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "offline run ${name} failed: rc=${rc}\n${out}${err}")
    endif()
endfunction()

function(read_core_lines path out_var)
    file(STRINGS "${path}" lines REGEX "^COREAPPTRACE ")
    list(FILTER lines EXCLUDE REGEX "event=(network|keyring|memory)")
    set(${out_var} "${lines}" PARENT_SCOPE)
endfunction()

function(stat_value text key out_var)
    if(NOT text MATCHES " ${key}=([0-9]+)")
        message(FATAL_ERROR "network_stats has no ${key}: ${text}")
    endif()
    set(${out_var} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()

function(expect_at_least text key minimum)
    stat_value("${text}" ${key} value)
    if(value LESS minimum)
        message(FATAL_ERROR "network_stats ${key}=${value}, want >= ${minimum}: ${text}")
    endif()
endfunction()

if(MODE STREQUAL "offline")
    run_offline(first)
    run_offline(second)
    # event=memory samples process RSS, which differs between runs; every
    # other line must be byte-identical.
    file(READ "${WORK_DIR}/first.trace" first_lines)
    file(READ "${WORK_DIR}/second.trace" second_lines)
    string(REGEX REPLACE "COREAPPTRACE version=1 event=memory [^\n]*\n" "" first_lines "${first_lines}")
    string(REGEX REPLACE "COREAPPTRACE version=1 event=memory [^\n]*\n" "" second_lines "${second_lines}")
    if(first_lines STREQUAL "" OR NOT first_lines STREQUAL second_lines)
        message(FATAL_ERROR "offline traces differ between two runs of one scenario")
    endif()
    file(STRINGS "${WORK_DIR}/first.trace" network_lines REGEX "event=network")
    if(network_lines)
        message(FATAL_ERROR "offline run created network objects: ${network_lines}")
    endif()
    if(NOT NETWORK_TRANSPORT)
        if(NOT NM_CAPABLE OR NOT DEFINED NM OR "${NM}" STREQUAL "")
            message(STATUS "UNVERIFIED: nm cannot read this binary format, symbol scan skipped")
            if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
                cmake_language(EXIT 77)
            endif()
            message(FATAL_ERROR "UNVERIFIED: no nm and this CMake cannot emit skip code 77")
        endif()
        execute_process(COMMAND "${NM}" "${CORE_APP}"
            RESULT_VARIABLE nm_rc OUTPUT_VARIABLE nm_out ERROR_VARIABLE nm_err TIMEOUT 30)
        if(NOT nm_rc EQUAL 0)
            message(FATAL_ERROR "nm failed: ${nm_err}")
        endif()
        if(NOT nm_out MATCHES "core_app_run")
            message(FATAL_ERROR "nm output lacks core_app_run; the scan proves nothing")
        endif()
        string(REGEX MATCHALL "[^\n]*(break_net_|break_session_|snow_|[ _]Snow[A-Z])[^\n]*"
            leaked "${nm_out}")
        if(leaked)
            message(FATAL_ERROR "offline core_app links network code:\n${leaked}")
        endif()
        # The codec is compiled into core_app only for the transport; an
        # offline build must not pull it or the crypto it links.
        string(REGEX MATCHALL "[^\n]*(break_voice_|break_crypto_)[^\n]*" leaked_codec
            "${nm_out}")
        if(leaked_codec)
            message(FATAL_ERROR "offline core_app links the voice codec or crypto:\n${leaked_codec}")
        endif()
    endif()
    message(STATUS "core_app offline network contract passed")
    return()
endif()

if(MODE STREQUAL "start_failure")
    foreach(var TLS_CERT TLS_KEY)
        if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
            message(FATAL_ERROR "${var} is required for MODE=start_failure")
        endif()
    endforeach()
    set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
    set(zero_psk "0000000000000000000000000000000000000000000000000000000000000000")
    function(expect_start_failure name psk cert port_file stage)
        if(psk STREQUAL "-")
            unset(ENV{CORE_APP_TEST_PSK})
        else()
            set(ENV{CORE_APP_TEST_PSK} "${psk}")
        endif()
        execute_process(
            COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args} --trace "${WORK_DIR}/${name}.trace"
                --network --bind 127.0.0.1:0 --tls-cert "${cert}" --tls-key "${TLS_KEY}"
                --psk-env CORE_APP_TEST_PSK --port-file "${port_file}"
            RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
        unset(ENV{CORE_APP_TEST_PSK})
        if(NOT rc EQUAL 2)
            message(FATAL_ERROR "${name}: rc=${rc}, want 2\n${out}${err}")
        endif()
        if(err MATCHES "Sanitizer|LeakSanitizer")
            message(FATAL_ERROR "${name}: sanitizer report\n${err}")
        endif()
        file(READ "${WORK_DIR}/${name}.trace" trace)
        if(NOT trace MATCHES "event=network result=rejected stage=${stage}\n")
            message(FATAL_ERROR "${name}: no rejected stage=${stage}\n${trace}")
        endif()
        if(trace MATCHES "event=network_stats|result=listening")
            message(FATAL_ERROR "${name}: a rejected start reported a listener\n${trace}")
        endif()
        if(EXISTS "${port_file}")
            message(FATAL_ERROR "${name}: a rejected start left ${port_file}")
        endif()
    endfunction()
    expect_start_failure(missing_psk - "${TLS_CERT}" "${WORK_DIR}/a.port" psk)
    expect_start_failure(zero_psk "${zero_psk}" "${TLS_CERT}" "${WORK_DIR}/b.port" psk)
    expect_start_failure(bad_cert "${good_psk}" "${WORK_DIR}/missing.pem" "${WORK_DIR}/c.port" tls)
    expect_start_failure(port_file "${good_psk}" "${TLS_CERT}"
        "${WORK_DIR}/no-such-dir/d.port" port_file)
    file(WRITE "${WORK_DIR}/bad.keyring" "636f726561707031 not-a-key\n")
    foreach(ring bad missing)
        execute_process(
            COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
                --trace "${WORK_DIR}/keyring_${ring}.trace"
                --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
                --keyring-file "${WORK_DIR}/${ring}.keyring" --port-file "${WORK_DIR}/e.port"
            RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
        if(NOT rc EQUAL 2)
            message(FATAL_ERROR "keyring_${ring}: rc=${rc}, want 2\n${out}${err}")
        endif()
        if(err MATCHES "Sanitizer|LeakSanitizer")
            message(FATAL_ERROR "keyring_${ring}: sanitizer report\n${err}")
        endif()
        file(READ "${WORK_DIR}/keyring_${ring}.trace" trace)
        if(NOT trace MATCHES "event=network result=rejected stage=keyring\n" OR
           trace MATCHES "result=listening")
            message(FATAL_ERROR "keyring_${ring}: no rejected stage=keyring\n${trace}")
        endif()
        if(EXISTS "${WORK_DIR}/e.port")
            message(FATAL_ERROR "keyring_${ring}: a rejected start left e.port")
        endif()
    endforeach()
    set(usage "--network requires --bind, --tls-cert, --tls-key, --port-file and exactly one of --psk-env and --keyring-file")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    foreach(sources "both" "neither")
        if(sources STREQUAL "both")
            set(key_args --psk-env CORE_APP_TEST_PSK --keyring-file "${WORK_DIR}/bad.keyring")
        else()
            set(key_args "")
        endif()
        execute_process(
            COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
                --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
                ${key_args} --port-file "${WORK_DIR}/f.port"
            RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
        if(NOT rc EQUAL 2)
            message(FATAL_ERROR "key_sources_${sources}: rc=${rc}, want 2\n${out}${err}")
        endif()
        string(FIND "${err}" "${usage}" usage_at)
        if(usage_at LESS 0)
            message(FATAL_ERROR "key_sources_${sources}: stderr lacks the usage error\n${err}")
        endif()
        if(EXISTS "${WORK_DIR}/f.port")
            message(FATAL_ERROR "key_sources_${sources}: a usage error left f.port")
        endif()
    endforeach()
    unset(ENV{CORE_APP_TEST_PSK})
    execute_process(COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --keyring-file x.keyring
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
    if(NOT rc EQUAL 2 OR NOT err MATCHES "network options require --network")
        message(FATAL_ERROR "--keyring-file without --network: rc=${rc}\n${err}")
    endif()
    message(STATUS "core_app network start failure contract passed")
    return()
endif()

if(MODE STREQUAL "enrollment")
    foreach(var NET_CLIENT TLS_CERT TLS_KEY)
        if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
            message(FATAL_ERROR "${var} is required for MODE=enrollment")
        endif()
    endforeach()
    set(ENV{CORE_APP_TEST_PSK}
        "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
    set(enroll_code "00112233445566778899aabbccddeeff")
    set(ENV{CORE_APP_TEST_ENROLL_CODE} "${enroll_code}")
    set(ENV{CORE_APP_TEST_ENROLL_STATE} "${WORK_DIR}/issued.key")
    file(WRITE "${WORK_DIR}/server.keyring"
        "636f726561707031 $ENV{CORE_APP_TEST_PSK}\n")
    file(WRITE "${WORK_DIR}/server.codes" "${enroll_code} 4102444800000\n")
    execute_process(
        COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --enroll-codes-file "${WORK_DIR}/server.codes"
            --port-file "${WORK_DIR}/dependency.port"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
    if(NOT rc EQUAL 2 OR NOT err MATCHES "--enroll-codes-file requires --keyring-file")
        message(FATAL_ERROR "enrollment without keyring: rc=${rc}, want CLI error\n${out}${err}")
    endif()
    if(EXISTS "${WORK_DIR}/dependency.port")
        message(FATAL_ERROR "enrollment CLI rejection left a port file")
    endif()
    execute_process(
        COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
            --trace "${WORK_DIR}/enroll.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --keyring-file "${WORK_DIR}/server.keyring"
            --enroll-codes-file "${WORK_DIR}/server.codes"
            --enroll-per-ip-per-minute 60 --port-file "${WORK_DIR}/server.port" --net-poll-ms 1
        COMMAND "${NET_CLIENT}" "${WORK_DIR}/server.port" "${WORK_DIR}/enroll.report" enroll
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    set(report "")
    if(EXISTS "${WORK_DIR}/enroll.report")
        file(READ "${WORK_DIR}/enroll.report" report)
    endif()
    if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL 0)
        message(FATAL_ERROR "enrollment failed: server=${server_rc} client=${client_rc}\n${report}\n${err}")
    endif()
    file(READ "${WORK_DIR}/server.keyring" persisted)
    file(READ "${WORK_DIR}/issued.key" issued_line)
    set(initial_line "636f726561707031 $ENV{CORE_APP_TEST_PSK}\n")
    string(LENGTH "${initial_line}" initial_length)
    string(SUBSTRING "${persisted}" 0 ${initial_length} initial_prefix)
    string(SUBSTRING "${persisted}" ${initial_length} -1 appended_line)
    if(NOT initial_prefix STREQUAL initial_line OR NOT appended_line STREQUAL issued_line)
        message(FATAL_ERROR "issued key was not appended as one keyring line\n${persisted}")
    endif()
    if(EXISTS "${WORK_DIR}/server.port")
        message(FATAL_ERROR "enrollment server left its port file")
    endif()
    execute_process(
        COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
            --trace "${WORK_DIR}/restart.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --keyring-file "${WORK_DIR}/server.keyring"
            --enroll-codes-file "${WORK_DIR}/server.codes"
            --port-file "${WORK_DIR}/restart.port" --net-poll-ms 1
        COMMAND "${NET_CLIENT}" "${WORK_DIR}/restart.port" "${WORK_DIR}/restart.report" issued-auth
        RESULTS_VARIABLE restart_results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    list(GET restart_results 0 restart_server_rc)
    list(GET restart_results 1 restart_client_rc)
    set(restart_report "")
    if(EXISTS "${WORK_DIR}/restart.report")
        file(READ "${WORK_DIR}/restart.report" restart_report)
    endif()
    unset(ENV{CORE_APP_TEST_PSK})
    unset(ENV{CORE_APP_TEST_ENROLL_CODE})
    unset(ENV{CORE_APP_TEST_ENROLL_STATE})
    if(NOT restart_server_rc EQUAL 0 OR NOT restart_client_rc EQUAL 0)
        message(FATAL_ERROR
            "enrollment restart authentication failed: server=${restart_server_rc} client=${restart_client_rc}\n${restart_report}\n${err}")
    endif()
    file(READ "${WORK_DIR}/restart.trace" restart_trace)
    if(NOT restart_trace MATCHES "event=network_session result=authenticated")
        message(FATAL_ERROR "restarted server did not authenticate the persisted key\n${restart_trace}")
    endif()
    message(STATUS "core_app TLS enrollment, append and restart contract passed")
    return()
endif()

if(NOT MODE STREQUAL "loopback" AND NOT MODE STREQUAL "late_auth" AND NOT MODE STREQUAL "voice"
   AND NOT MODE STREQUAL "voice_relay" AND NOT MODE STREQUAL "voice_relay_off"
   AND NOT MODE STREQUAL "voice_mute" AND NOT MODE STREQUAL "voice_flood"
   AND NOT MODE STREQUAL "single" AND NOT MODE STREQUAL "aspect" AND NOT MODE STREQUAL "world"
   AND NOT MODE STREQUAL "prediction" AND NOT MODE STREQUAL "world_reliable"
   AND NOT MODE STREQUAL "world_prediction" AND NOT MODE STREQUAL "world_reliable_prediction"
   AND NOT MODE STREQUAL "world_prediction_interest"
   AND NOT MODE STREQUAL "world_reliable_prediction_interest" AND NOT MODE STREQUAL "keyring"
   AND NOT MODE STREQUAL "world_level_users" AND NOT MODE STREQUAL "world_prediction_anonymous")
    message(FATAL_ERROR "unknown MODE=${MODE}")
endif()
foreach(var NET_CLIENT TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required for MODE=loopback")
    endif()
endforeach()

# Test-only key; it is passed through the environment, never on argv.
set(ENV{CORE_APP_TEST_PSK}
    "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(poll_ms 16)
set(client_mode "")
if(MODE STREQUAL "late_auth")
    set(poll_ms 1)
    set(client_mode late-auth)
elseif(MODE STREQUAL "voice")
    set(client_mode voice)
elseif(MODE STREQUAL "voice_relay" OR MODE STREQUAL "voice_relay_off")
    set(client_mode voice-relay)
elseif(MODE STREQUAL "voice_mute")
    set(client_mode voice-mute)
elseif(MODE STREQUAL "voice_flood")
    set(client_mode voice-flood)
elseif(MODE STREQUAL "single" OR MODE STREQUAL "keyring")
    set(client_mode single)
elseif(MODE STREQUAL "aspect")
    set(client_mode aspect)
elseif(MODE STREQUAL "world")
    set(client_mode world)
elseif(MODE STREQUAL "prediction")
    set(client_mode prediction)
elseif(MODE STREQUAL "world_reliable")
    set(client_mode world-reliable)
elseif(MODE STREQUAL "world_prediction")
    set(client_mode world-prediction)
elseif(MODE STREQUAL "world_prediction_anonymous")
    set(client_mode world-prediction-anonymous)
elseif(MODE STREQUAL "world_reliable_prediction")
    set(client_mode world-reliable-prediction)
elseif(MODE STREQUAL "world_prediction_interest")
    set(client_mode world-prediction-interest)
elseif(MODE STREQUAL "world_reliable_prediction_interest")
    set(client_mode world-reliable-prediction-interest)
elseif(MODE STREQUAL "world_level_users")
    set(client_mode world-level-users)
endif()
set(relay_args "")
if(MODE STREQUAL "voice_relay" OR MODE STREQUAL "voice_mute" OR MODE STREQUAL "voice_flood")
    set(relay_args --voice-relay)
endif()
set(aspect_args "")
if(MODE STREQUAL "aspect")
    set(aspect_args --aspect-replication)
endif()
set(world_args "")
if(MODE STREQUAL "world" OR MODE STREQUAL "world_prediction" OR
   MODE STREQUAL "world_level_users" OR MODE STREQUAL "world_prediction_anonymous")
    set(world_args --world-replication)
elseif(MODE STREQUAL "world_prediction_interest")
    set(world_args --world-replication --prediction-interest-radius 5)
elseif(MODE STREQUAL "world_reliable" OR MODE STREQUAL "world_reliable_prediction")
    set(world_args --world-replication --world-reliable)
elseif(MODE STREQUAL "world_reliable_prediction_interest")
    set(world_args --world-replication --world-reliable --prediction-interest-radius 5)
endif()
set(prediction_args "")
if(MODE STREQUAL "prediction" OR MODE STREQUAL "world_prediction" OR
   MODE STREQUAL "world_reliable_prediction" OR MODE STREQUAL "world_prediction_interest" OR
   MODE STREQUAL "world_reliable_prediction_interest")
    set(prediction_args --prediction)
endif()
set(level_users_args "")
if(MODE STREQUAL "world_prediction_anonymous")
    set(prediction_args --prediction --prediction-anonymous)
endif()
if(MODE STREQUAL "world_level_users")
    set(prediction_args --prediction --level-users)
    set(level_users_args --level-users-record "${WORK_DIR}/users.log")
endif()
set(key_args --psk-env CORE_APP_TEST_PSK)
if(MODE STREQUAL "keyring" OR MODE STREQUAL "world_prediction_interest" OR
   MODE STREQUAL "world_reliable_prediction_interest")
    # the peer's fixed key id "coreapp1" with the test PSK, plus a second
    # device "device02" that only the interest peers B use
    file(WRITE "${WORK_DIR}/server.keyring"
        "# core_app loopback keyring\n"
        "636f726561707031 $ENV{CORE_APP_TEST_PSK}\n"
        "6465766963653032 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n")
    set(key_args --keyring-file "${WORK_DIR}/server.keyring")
endif()
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args} --trace "${WORK_DIR}/network.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        ${key_args} --port-file "${WORK_DIR}/server.port"
        --net-poll-ms ${poll_ms} ${relay_args} ${aspect_args} ${world_args} ${prediction_args}
        ${level_users_args}
    COMMAND "${NET_CLIENT}" "${WORK_DIR}/server.port" "${WORK_DIR}/client.report"
        ${client_mode} --trace "${WORK_DIR}/peer.trace"
    RESULTS_VARIABLE results
    OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
set(report "")
if(EXISTS "${WORK_DIR}/client.report")
    file(READ "${WORK_DIR}/client.report" report)
endif()
list(GET results 0 server_rc)
list(GET results 1 client_rc)
if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "loopback failed: server=${server_rc} client=${client_rc}\n${report}\n${err}")
endif()
message(STATUS "client report:\n${report}")
if(EXISTS "${WORK_DIR}/server.port")
    message(FATAL_ERROR "the server left its port file after a clean exit")
endif()

file(READ "${WORK_DIR}/network.trace" trace)
# the peer wrote its own trace naming every session the server assigned it
# (design 2026-11-20-peer-client-trace)
if(NOT EXISTS "${WORK_DIR}/peer.trace")
    message(FATAL_ERROR "the peer wrote no trace")
endif()
file(READ "${WORK_DIR}/peer.trace" peer_trace)
string(REGEX MATCHALL "event=network_session_welcome session=[0-9]+" peer_welcomes
    "${peer_trace}")
if(peer_welcomes STREQUAL "")
    message(FATAL_ERROR "the peer trace names no session:\n${peer_trace}")
endif()
if(NOT peer_trace MATCHES "^COREAPPTRACE version=1 ts_us=[0-9]+ event=network_session_welcome")
    message(FATAL_ERROR "the peer trace is not stamped like core_app's:\n${peer_trace}")
endif()
# every session the peer names was authenticated by the server, and the
# counts agree: this one process opens several connections, so it names
# several sessions (trace_merge's self-naming path wants one per document,
# which is why it is not used here)
foreach(peer_welcome IN LISTS peer_welcomes)
    string(REGEX REPLACE ".*session=" "" welcome_session "${peer_welcome}")
    if(NOT trace MATCHES "event=network_session result=authenticated session=${welcome_session} ")
        message(FATAL_ERROR
            "the peer names session ${welcome_session}, which the server never authenticated")
    endif()
endforeach()
list(LENGTH peer_welcomes peer_welcome_count)
string(REGEX MATCHALL "event=network_session result=authenticated" server_auths "${trace}")
list(LENGTH server_auths server_auth_count)
if(NOT peer_welcome_count EQUAL server_auth_count)
    message(FATAL_ERROR
        "the peer named ${peer_welcome_count} sessions, the server authenticated ${server_auth_count}")
endif()
# One session, so the peer document names exactly one: trace_merge can read
# it and align the two traces with no --session (design
# 2026-11-20-single-session-peer).
if(MODE STREQUAL "single")
    if(NOT peer_welcome_count EQUAL 1)
        message(FATAL_ERROR "the single-session peer named ${peer_welcome_count} sessions")
    endif()
    if(NOT DEFINED TRACE_MERGE OR "${TRACE_MERGE}" STREQUAL "")
        message(FATAL_ERROR "TRACE_MERGE is required for MODE=single")
    endif()
    # the merge takes converted documents; build them from the two traces
    execute_process(COMMAND "${TRACE_CONVERT}" "${WORK_DIR}/network.trace"
            "${WORK_DIR}/server.json"
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${TRACE_CONVERT}" "${WORK_DIR}/peer.trace"
            "${WORK_DIR}/peer.json"
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${TRACE_MERGE}" --out "${WORK_DIR}/merged.json"
            --clock-offset "${WORK_DIR}/network.trace"
            "${WORK_DIR}/server.json" "${WORK_DIR}/peer.json"
        RESULT_VARIABLE merge_rc OUTPUT_VARIABLE merge_out ERROR_VARIABLE merge_err
        TIMEOUT 60)
    if(NOT merge_rc EQUAL 0)
        message(FATAL_ERROR "trace_merge failed without --session: ${merge_err}")
    endif()
    if(NOT merge_out MATCHES "names session=")
        message(FATAL_ERROR "trace_merge did not read the peer's own session:\n${merge_out}")
    endif()
    if(NOT merge_out MATCHES "clock offset session=")
        message(FATAL_ERROR "trace_merge found no offset for that session:\n${merge_out}")
    endif()
    file(READ "${WORK_DIR}/merged.json" merged)
    if(NOT merged MATCHES "\"pid\":1," OR NOT merged MATCHES "\"pid\":2,")
        message(FATAL_ERROR "the merge dropped an input:\n${merged}")
    endif()
endif()
if(NOT report MATCHES "client trace_lines=[1-9]")
    message(FATAL_ERROR "the peer reported no trace lines:\n${report}")
endif()

if(trace MATCHES "CORE_APP_TEST_PSK|0f1e2d3c4b5a6978")
    message(FATAL_ERROR "the trace contains the secret or its variable name")
endif()
if(NOT trace MATCHES "event=network result=listening tls=1 auth=v2")
    message(FATAL_ERROR "the server never reported a TLS + AUTH-v2 listener")
endif()
if(NOT trace MATCHES "event=network_session result=authenticated")
    message(FATAL_ERROR "no session reached AUTHENTICATED")
endif()
string(REGEX MATCHALL "event=network_session result=authenticated[^\n]*" auth_lines "${trace}")
set(auth_sessions "")
foreach(auth_line IN LISTS auth_lines)
    if(NOT auth_line MATCHES "^event=network_session result=authenticated session=([1-9][0-9]*) tick=[0-9]+$")
        message(FATAL_ERROR "authenticated line lacks a canonical session id: ${auth_line}")
    endif()
    if("${CMAKE_MATCH_1}" IN_LIST auth_sessions)
        message(FATAL_ERROR "session ${CMAKE_MATCH_1} authenticated twice")
    endif()
    list(APPEND auth_sessions "${CMAKE_MATCH_1}")
endforeach()
if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_stats[^\n]*")
    message(FATAL_ERROR "the server did not report network_stats on shutdown")
endif()
set(stats "${CMAKE_MATCH_0}")
message(STATUS "${stats}")
# Every reactor event also reached the CoreAppThread as a bus notice: at
# least one per opened and one per closed connection, none dropped by the
# reactor queue.
if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_events seen=([0-9]+) reactor_dropped=([0-9]+)")
    message(FATAL_ERROR "the server did not report network_events on shutdown")
endif()
set(net_events_seen "${CMAKE_MATCH_1}")
set(net_events_reactor_dropped "${CMAKE_MATCH_2}")
stat_value("${stats}" opened net_opened)
stat_value("${stats}" closed net_closed)
math(EXPR net_events_min "${net_opened} + ${net_closed}")
if(net_opened LESS 1 OR net_events_seen LESS net_events_min OR NOT net_events_reactor_dropped EQUAL 0)
    message(FATAL_ERROR "network_events seen=${net_events_seen} reactor_dropped=${net_events_reactor_dropped}, want >= ${net_events_min} and 0: ${stats}")
endif()
stat_value("${stats}" authenticated authenticated_lines_expected)
list(LENGTH auth_sessions auth_session_count)
if(NOT auth_session_count EQUAL authenticated_lines_expected)
    message(FATAL_ERROR "want one authenticated line per session: ${auth_session_count} lines, ${stats}")
endif()
# Each authenticated peer learns its session number from the server, and
# that number is the one the server trace names it by.
stat_value("${stats}" session_welcomes_sent welcomes_sent)
if(NOT welcomes_sent EQUAL authenticated_lines_expected)
    message(FATAL_ERROR "want one session welcome per authenticated session: ${stats}")
endif()
string(REGEX MATCHALL "session_welcome peer=[a-z0-9]+ session=[0-9]+ welcomes=[0-9]+" welcome_lines "${report}")
if(NOT welcome_lines)
    message(FATAL_ERROR "client report lacks the session welcome")
endif()
set(welcome_sessions "")
foreach(welcome_line IN LISTS welcome_lines)
    if(NOT welcome_line MATCHES "session=([1-9][0-9]*) welcomes=1$")
        message(FATAL_ERROR "malformed or repeated session welcome: ${welcome_line}")
    endif()
    if(NOT "${CMAKE_MATCH_1}" IN_LIST auth_sessions)
        message(FATAL_ERROR "welcomed session ${CMAKE_MATCH_1} is not an authenticated session: ${auth_sessions}")
    endif()
    if("${CMAKE_MATCH_1}" IN_LIST welcome_sessions)
        message(FATAL_ERROR "two peers were welcomed as session ${CMAKE_MATCH_1}")
    endif()
    list(APPEND welcome_sessions "${CMAKE_MATCH_1}")
endforeach()
if(NOT MODE STREQUAL "aspect" AND trace MATCHES "event=network_aspect_stats")
    message(FATAL_ERROR "default-off run emitted aspect statistics")
endif()
if(MODE STREQUAL "world_reliable")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the World peer connects in MODE=world_reliable: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_world_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_world_stats")
    endif()
    set(world_stats "${CMAKE_MATCH_0}")
    message(STATUS "${world_stats}")
    foreach(pair opened=1 closed=1 reliable=1)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${world_stats}")
        endif()
    endforeach()
    expect_at_least("${world_stats}" reliable_published 60)
    if(NOT report MATCHES "world_reliable packets=60 full=([0-9]+) delta=([0-9]+) gaps=0 broken_chain=0\n")
        message(FATAL_ERROR "reliable World peer saw a gap or a broken chain:\n${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "reliable World publishing changed the non-network trace")
    endif()
    message(STATUS "core_app reliable World replication loopback contract passed")
    return()
endif()
if(MODE STREQUAL "world_prediction" OR MODE STREQUAL "world_prediction_anonymous")
    if(MODE STREQUAL "world_prediction_anonymous")
        set(prediction_anonymous_value 1)
    else()
        set(prediction_anonymous_value 0)
    endif()
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the World prediction peer connects: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_world_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_world_stats")
    endif()
    set(world_stats "${CMAKE_MATCH_0}")
    message(STATUS "${world_stats}")
    foreach(pair opened=1 closed=1 rejected=0 full_publishes=1 queue_depth=0 dropped=0 reliable=0)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${world_stats}")
        endif()
    endforeach()
    expect_at_least("${world_stats}" delta_publishes 1)
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_prediction_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_prediction_stats")
    endif()
    set(prediction_stats "${CMAKE_MATCH_0}")
    message(STATUS "${prediction_stats}")
    foreach(pair opened=1 closed=1 applied=3 rejected=0 apply_failed=0)
        if(NOT prediction_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${prediction_stats}")
        endif()
    endforeach()
    if(NOT report MATCHES "world_prediction full fragments=([0-9]+) bytes=([0-9]+) occupied=1 slot=[0-7]\n")
        message(FATAL_ERROR "World prediction peer did not report its first full:\n${report}")
    endif()
    set(full_fragments "${CMAKE_MATCH_1}")
    set(full_bytes "${CMAKE_MATCH_2}")
    if(full_fragments LESS 2 OR full_fragments GREATER 64 OR full_bytes GREATER 4096)
        message(FATAL_ERROR "the World full must fit 64 fragments of 64 B: ${report}")
    endif()
    message(STATUS "World prediction full: ${full_fragments} fragments, ${full_bytes} B")
    if(NOT report MATCHES "world_prediction anonymous=${prediction_anonymous_value} packets=[1-8] full=1 delta=([0-9]+) occupied=1 position=(-?[0-9]+) velocity=(-?[0-9]+) expected_position=(-?[0-9]+) expected_velocity=(-?[0-9]+) identity=([0-9a-f]+) expected_identity=([0-9a-f]+) y=-?[0-9]+ vy=-?[0-9]+ expected_y=-?[0-9]+ expected_vy=-?[0-9]+ z=-?[0-9]+ vz=-?[0-9]+ expected_z=-?[0-9]+ expected_vz=-?[0-9]+\n")
        message(FATAL_ERROR "World prediction peer did not see its slot converge:\n${report}")
    endif()
    if(CMAKE_MATCH_1 LESS 1 OR NOT CMAKE_MATCH_2 EQUAL CMAKE_MATCH_4 OR
       NOT CMAKE_MATCH_3 EQUAL CMAKE_MATCH_5)
        message(FATAL_ERROR "the World slot must equal the local prediction after a delta: ${report}")
    endif()
    if(NOT prediction_anonymous_value AND
       (NOT CMAKE_MATCH_6 STREQUAL CMAKE_MATCH_7 OR CMAKE_MATCH_6 STREQUAL "0000000000000000"))
        message(FATAL_ERROR "the occupied World slot must carry the peer's key_id: ${report}")
    endif()
    # a slot still at rest would match a step that never moves the body
    if(CMAKE_MATCH_2 EQUAL 0)
        message(FATAL_ERROR "the occupied World slot never left position 0: ${report}")
    endif()
    if(NOT report MATCHES "world_prediction anonymous=${prediction_anonymous_value} packets=[^\n]* y=(-?[0-9]+) vy=(-?[0-9]+) expected_y=(-?[0-9]+) expected_vy=(-?[0-9]+) z=(-?[0-9]+) vz=(-?[0-9]+) expected_z=(-?[0-9]+) expected_vz=(-?[0-9]+)\n")
        message(FATAL_ERROR "World prediction peer did not report its slot y axis:\n${report}")
    endif()
    if(NOT CMAKE_MATCH_1 EQUAL CMAKE_MATCH_3 OR NOT CMAKE_MATCH_2 EQUAL CMAKE_MATCH_4)
        message(FATAL_ERROR "the World slot y axis must equal the local prediction: ${report}")
    endif()
    # y left at 0 would match a server that ignores ay
    if(NOT CMAKE_MATCH_3 EQUAL -11 OR NOT CMAKE_MATCH_4 EQUAL -6 OR CMAKE_MATCH_1 EQUAL 0)
        message(FATAL_ERROR "the occupied World slot did not move on y: ${report}")
    endif()
    if(NOT CMAKE_MATCH_5 EQUAL CMAKE_MATCH_7 OR NOT CMAKE_MATCH_6 EQUAL CMAKE_MATCH_8)
        message(FATAL_ERROR "the World slot z axis must equal the local prediction: ${report}")
    endif()
    # z left at 0 would match a server that ignores az
    if(NOT CMAKE_MATCH_7 EQUAL 2 OR NOT CMAKE_MATCH_8 EQUAL 2 OR CMAKE_MATCH_5 EQUAL 0)
        message(FATAL_ERROR "the occupied World slot did not move on z: ${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "World prediction input changed the non-network trace")
    endif()
    message(STATUS "core_app World prediction slot loopback contract passed")
    return()
endif()
if(MODE STREQUAL "world_level_users")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the level user peer connects: ${stats}")
    endif()
    if(NOT trace MATCHES "event=network_level_user_stats accepted=([0-9]+) queue_dropped=([0-9]+)")
        message(FATAL_ERROR "the server did not report level user stats")
    endif()
    if(CMAKE_MATCH_1 LESS 8 OR NOT CMAKE_MATCH_2 EQUAL 0)
        message(FATAL_ERROR "level user inputs were dropped or missing: ${CMAKE_MATCH_0}")
    endif()
    string(REGEX MATCHALL "event=level_user_join" level_joins "${trace}")
    list(LENGTH level_joins level_join_count)
    if(level_join_count LESS 1)
        message(FATAL_ERROR "no level user joined the level simulation")
    endif()
    string(REGEX MATCHALL "event=level_user " level_user_ticks "${trace}")
    list(LENGTH level_user_ticks level_user_tick_count)
    if(level_user_tick_count LESS 8)
        message(FATAL_ERROR "the level user was not simulated every tick: ${level_user_tick_count}")
    endif()
    if(NOT report MATCHES "world_level_users packets=([0-9]+) full=1 delta=([0-9]+) live=1 grounded=1 moved=1 join_x=(-?[0-9.]+) x=(-?[0-9.]+) inputs=8\n")
        message(FATAL_ERROR "the peer did not see its level user move:\n${report}")
    endif()
    # the recorded intents replay to the same core trace, line for line
    execute_process(
        COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" ${common_args}
            --level-users-replay "${WORK_DIR}/users.log" --trace "${WORK_DIR}/replay.trace"
        RESULT_VARIABLE replay_rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    if(NOT replay_rc EQUAL 0)
        message(FATAL_ERROR "level user replay failed: rc=${replay_rc}\n${out}${err}")
    endif()
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/replay.trace" replayed)
    if(NOT networked STREQUAL replayed)
        message(FATAL_ERROR "the level user replay did not reproduce the networked trace")
    endif()
    # guard against a vacuous pass: without level users the trace must differ
    run_offline(offline)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(networked STREQUAL offline)
        message(FATAL_ERROR "a run without level users produced the same trace")
    endif()
    message(STATUS "core_app level users loopback and replay contract passed")
    return()
endif()
if(MODE STREQUAL "world_reliable_prediction")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the reliable World prediction peer connects: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_world_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_world_stats")
    endif()
    set(world_stats "${CMAKE_MATCH_0}")
    message(STATUS "${world_stats}")
    foreach(pair opened=1 closed=1 reliable=1)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${world_stats}")
        endif()
    endforeach()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_prediction_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_prediction_stats")
    endif()
    set(prediction_stats "${CMAKE_MATCH_0}")
    message(STATUS "${prediction_stats}")
    foreach(pair opened=1 closed=1 applied=3 rejected=0 apply_failed=0)
        if(NOT prediction_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${prediction_stats}")
        endif()
    endforeach()
    if(NOT report MATCHES "world_reliable_prediction packets=(60) full=1 delta=([0-9]+) gaps=0 broken_chain=0 slots_missing=0 occupied=1 position=(-?[0-9]+) velocity=(-?[0-9]+) expected_position=(-?[0-9]+) expected_velocity=(-?[0-9]+) identity=([0-9a-f]+) expected_identity=([0-9a-f]+)\n")
        message(FATAL_ERROR "reliable World prediction peer saw a gap, a broken chain, a packet without slot components or no converged slot:\n${report}")
    endif()
    set(reliable_packets "${CMAKE_MATCH_1}")
    if(CMAKE_MATCH_2 LESS 1 OR NOT CMAKE_MATCH_3 EQUAL CMAKE_MATCH_5 OR
       NOT CMAKE_MATCH_4 EQUAL CMAKE_MATCH_6)
        message(FATAL_ERROR "the reliable World slot must equal the local prediction after a delta: ${report}")
    endif()
    if(CMAKE_MATCH_3 EQUAL 0)
        message(FATAL_ERROR "the occupied reliable World slot never left position 0: ${report}")
    endif()
    if(NOT CMAKE_MATCH_7 STREQUAL CMAKE_MATCH_8 OR CMAKE_MATCH_7 STREQUAL "0000000000000000")
        message(FATAL_ERROR "the occupied reliable World slot must carry the peer's key_id: ${report}")
    endif()
    expect_at_least("${world_stats}" reliable_published ${reliable_packets})
    message(STATUS "reliable World prediction: ${reliable_packets} packets")
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "reliable World prediction changed the non-network trace")
    endif()
    message(STATUS "core_app reliable World prediction slot loopback contract passed")
    return()
endif()
if(MODE STREQUAL "world_prediction_interest")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 2)
        message(FATAL_ERROR "peers A and B authenticate from the keyring: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_world_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_world_stats")
    endif()
    set(world_stats "${CMAKE_MATCH_0}")
    message(STATUS "${world_stats}")
    # need_full counts BRWD packets the server's own World session rejected;
    # one full per peer means A never asked for (or was forced into) another
    foreach(pair opened=2 closed=2 need_full=0 rejected=0 full_publishes=2 queue_depth=0
                 dropped=0 reliable=0)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${world_stats}")
        endif()
    endforeach()
    expect_at_least("${world_stats}" delta_publishes 5)
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_prediction_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_prediction_stats")
    endif()
    set(prediction_stats "${CMAKE_MATCH_0}")
    message(STATUS "${prediction_stats}")
    foreach(pair opened=2 closed=2 applied=8 rejected=0 apply_failed=0)
        if(NOT prediction_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${prediction_stats}")
        endif()
    endforeach()
    # packet 0 is A's full before B connects; B then sits at 0, 8, 5, 13, 5
    foreach(row
            "packet=0 kind=full own=present own_position=0 b=absent b_position=0 b_server_position=0"
            "packet=1 kind=delta own=present own_position=0 b=present b_position=0 b_server_position=0"
            "packet=2 kind=delta own=present own_position=0 b=absent b_position=0 b_server_position=8"
            "packet=3 kind=delta own=present own_position=0 b=present b_position=5 b_server_position=5"
            "packet=4 kind=delta own=present own_position=0 b=absent b_position=0 b_server_position=13"
            "packet=5 kind=delta own=present own_position=0 b=present b_position=5 b_server_position=5")
        if(NOT report MATCHES "world_prediction_interest ${row}\n")
            message(FATAL_ERROR "A's view lacks '${row}':\n${report}")
        endif()
    endforeach()
    if(NOT report MATCHES "world_prediction_interest packets=6 full=1 delta=5 own_present=6 b_present=3 b_absent=3 enters=1 leaves=2 reenters=2 transitions_as_delta=5 mismatches=0 client_need_full=0 client_rejected=0\n")
        message(FATAL_ERROR "A did not see B leave and re-enter as deltas without a full:\n${report}")
    endif()
    if(NOT report MATCHES "session_welcome peer=interesta " OR
       NOT report MATCHES "session_welcome peer=interestb ")
        message(FATAL_ERROR "both interest peers must be welcomed:\n${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "World prediction interest changed the non-network trace")
    endif()
    message(STATUS "core_app World prediction interest loopback contract passed")
    return()
endif()
if(MODE STREQUAL "world_reliable_prediction_interest")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 2)
        message(FATAL_ERROR "peers A and B authenticate from the keyring: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_world_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_world_stats")
    endif()
    set(world_stats "${CMAKE_MATCH_0}")
    message(STATUS "${world_stats}")
    foreach(pair opened=2 closed=2 need_full=0 rejected=0 full_publishes=2 dropped=0 reliable=1)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${world_stats}")
        endif()
    endforeach()
    # B never ACKs its first full, so the publish_log_max_unacked gate holds
    # B's reader while ~170 ticks pass a 32-entry log: it is evicted exactly
    # once and never peeked again. Any eviction of A would make this 2 (and
    # force a second full for A). This assumes each peer's TLS handshake and
    # AUTH finish within the 32-tick log capacity; a slower welcome evicts
    # that reader before its first full and also makes this 2.
    foreach(pair reliable_evictions=1 reliable_backlog_max=32)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair} (only B's reader is evicted): ${world_stats}")
        endif()
    endforeach()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_prediction_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_prediction_stats")
    endif()
    set(prediction_stats "${CMAKE_MATCH_0}")
    message(STATUS "${prediction_stats}")
    foreach(pair opened=2 closed=2 applied=8 rejected=0 apply_failed=0)
        if(NOT prediction_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${prediction_stats}")
        endif()
    endforeach()
    if(NOT report MATCHES "world_reliable_prediction_interest packets=([0-9]+) full=1 delta=([0-9]+) gaps=0 broken_chain=0 unopened=([0-9]+) own_present=([0-9]+) others=0 enters=1 leaves=2 reenters=2 transitions_as_delta=5 moves=4 client_need_full=0 client_rejected=0 pattern=unopened,absent,b0,absent,b5,absent,b5\n")
        message(FATAL_ERROR "A did not see every tick, or B leave and re-enter as deltas within the radius:\n${report}")
    endif()
    set(reliable_packets "${CMAKE_MATCH_1}")
    math(EXPR reliable_deltas "${reliable_packets} - 1")
    math(EXPR reliable_views "${CMAKE_MATCH_3} + ${CMAKE_MATCH_4}")
    if(NOT reliable_views EQUAL reliable_packets OR NOT CMAKE_MATCH_2 EQUAL reliable_deltas OR
       CMAKE_MATCH_3 LESS 1)
        message(FATAL_ERROR "every packet after the full must be a delta, with A's own slot once it is occupied: ${report}")
    endif()
    # the first tick depends on when A's connection opened; only contiguity
    # is fixed
    if(NOT report MATCHES "world_reliable_prediction_interest b_present=[0-9]+ b_absent=[0-9]+ first_tick=([0-9]+) last_tick=([0-9]+)\n")
        message(FATAL_ERROR "the report lacks A's first and last tick:\n${report}")
    endif()
    set(reliable_first_tick "${CMAKE_MATCH_1}")
    math(EXPR reliable_covered "${CMAKE_MATCH_2} - ${CMAKE_MATCH_1} + 1")
    if(reliable_first_tick LESS 1 OR NOT reliable_covered EQUAL reliable_packets)
        message(FATAL_ERROR "A's ${reliable_packets} packets must cover consecutive ticks from first_tick: ${report}")
    endif()
    message(STATUS "reliable World prediction interest: first_tick=${reliable_first_tick}")
    if(NOT report MATCHES "session_welcome peer=reliableinteresta " OR
       NOT report MATCHES "session_welcome peer=reliableinterestb ")
        message(FATAL_ERROR "both reliable interest peers must be welcomed:\n${report}")
    endif()
    expect_at_least("${world_stats}" reliable_published ${reliable_packets})
    message(STATUS "reliable World prediction interest: ${reliable_packets} packets")
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "reliable World prediction interest changed the non-network trace")
    endif()
    message(STATUS "core_app reliable World prediction interest loopback contract passed")
    return()
endif()
if(NOT MODE STREQUAL "world" AND NOT MODE STREQUAL "world_reliable" AND
   NOT MODE STREQUAL "world_reliable_prediction" AND trace MATCHES "event=network_world_stats")
    message(FATAL_ERROR "default-off run emitted World statistics")
endif()
if(NOT MODE STREQUAL "prediction" AND NOT MODE STREQUAL "world_reliable_prediction" AND
   trace MATCHES "event=network_prediction_stats")
    message(FATAL_ERROR "default-off run emitted prediction statistics")
endif()
if(MODE STREQUAL "prediction")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the prediction peer connects in MODE=prediction: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_prediction_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_prediction_stats")
    endif()
    set(prediction_stats "${CMAKE_MATCH_0}")
    message(STATUS "${prediction_stats}")
    # 40 inputs applied once each; each of the two out-of-range inputs (x, then
    # y alone) stops its batch (apply_failed), the undecodable batch is rejected
    foreach(pair opened=1 closed=1 applied=40 rejected=1 apply_failed=2)
        if(NOT prediction_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${prediction_stats}")
        endif()
    endforeach()
    expect_at_least("${prediction_stats}" duplicates 1)
    expect_at_least("${prediction_stats}" snapshots_sent 1)
    # a snapshot goes out only when the body advanced since the last one
    stat_value("${prediction_stats}" snapshots_sent snapshots_sent)
    stat_value("${prediction_stats}" batches batches)
    if(snapshots_sent GREATER batches)
        message(FATAL_ERROR "more snapshots than accepted batches: ${prediction_stats}")
    endif()
    if(NOT report MATCHES "prediction inputs=40 snapshots=([0-9]+) matched=([0-9]+) mispredicted=0 last_tick=40\n")
        message(FATAL_ERROR "prediction peer did not converge with the server:\n${report}")
    endif()
    if(NOT CMAKE_MATCH_1 EQUAL CMAKE_MATCH_2 OR CMAKE_MATCH_1 LESS 1)
        message(FATAL_ERROR "every server snapshot must match the peer's prediction: ${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "prediction input changed the non-network trace")
    endif()
    message(STATUS "core_app prediction loopback contract passed")
    return()
endif()
if(MODE STREQUAL "world")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the World peer connects in MODE=world: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_world_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_world_stats")
    endif()
    set(world_stats "${CMAKE_MATCH_0}")
    message(STATUS "${world_stats}")
    foreach(pair opened=1 closed=1 applied=2 need_full=1 rejected=1
                 full_publishes=1 delta_publishes=1 queue_depth=0 dropped=0)
        if(NOT world_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${world_stats}")
        endif()
    endforeach()
    expect_at_least("${world_stats}" sent_fragments 2)
    if(NOT report MATCHES "world_receiver attempts=2 full=1 delta=1 target_matches=2 pre_drain=2 duplicates=2 reversed=([0-9]+)\n")
        message(FATAL_ERROR "World peer did not rebuild both server targets at drain:\n${report}")
    endif()
    if(CMAKE_MATCH_1 LESS 2)
        message(FATAL_ERROR "World receive path did not reverse multiple fragments: ${report}")
    endif()
    if(NOT report MATCHES "world_sender full=2 delta=1 fragments=([0-9]+) duplicates=1 need_full=1 recovered=1\n")
        message(FATAL_ERROR "World peer did not complete base recovery:\n${report}")
    endif()
    if(CMAKE_MATCH_1 LESS 3)
        message(FATAL_ERROR "World outbound packets must exercise multiple fragments: ${report}")
    endif()
    if(NOT report MATCHES "world_controls server=3 correlated=3 client_uncorrelated=1\n")
        message(FATAL_ERROR "World server controls were not correlated and unique, or the client control was not uncorrelated:\n${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    foreach(event user sim actors)
        if(NOT networked MATCHES "event=${event} ")
            message(FATAL_ERROR "World trace comparison lacks authoritative ${event} events")
        endif()
    endforeach()
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "World input changed the non-network trace")
    endif()
    message(STATUS "core_app World replication loopback contract passed")
    return()
endif()
if(MODE STREQUAL "aspect")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only the aspect peer connects in MODE=aspect: ${stats}")
    endif()
    if(NOT trace MATCHES "COREAPPTRACE version=1 event=network_aspect_stats[^\n]*")
        message(FATAL_ERROR "the enabled server did not report network_aspect_stats")
    endif()
    set(aspect_stats "${CMAKE_MATCH_0}")
    message(STATUS "${aspect_stats}")
    foreach(pair opened=1 closed=1 applied=1 rejected=1 drained=2 queue_depth=0 dropped=0 duplicates=1 pending_bytes=0)
        if(NOT aspect_stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${aspect_stats}")
        endif()
    endforeach()
    expect_at_least("${aspect_stats}" sent_fragments 2)
    if(NOT report MATCHES "aspect applied=2 values=1 valid_fragments=([0-9]+) duplicates=1 mismatch_fragments=([0-9]+)\n")
        message(FATAL_ERROR "aspect peer did not complete its wire checks:\n${report}")
    endif()
    if(CMAKE_MATCH_1 LESS 2 OR CMAKE_MATCH_2 LESS 2)
        message(FATAL_ERROR "aspect packets must exercise multiple fragments: ${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "aspect input changed the non-network trace")
    endif()
    message(STATUS "core_app aspect replication loopback contract passed")
    return()
endif()
if(MODE STREQUAL "late_auth")
    stat_value("${stats}" authenticated authenticated)
    stat_value("${stats}" auth_timeouts auth_timeouts)
    if(NOT authenticated EQUAL 1 OR NOT auth_timeouts EQUAL 0)
        message(FATAL_ERROR "the late peer must authenticate before the deadline: ${stats}")
    endif()
    message(STATUS "core_app late authentication contract passed")
    return()
endif()
if(MODE STREQUAL "voice")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "only peer V connects in MODE=voice: ${stats}")
    endif()
    expect_at_least("${stats}" voice_frames_sent 30)
    stat_value("${stats}" voice_frames_skipped voice_skipped)
    stat_value("${stats}" voice_frames_invalid voice_invalid)
    if(NOT voice_invalid EQUAL 0)
        message(FATAL_ERROR "the transport could not encode a voice frame: ${stats}")
    endif()
    if(NOT report MATCHES "voice frames=30 gaps=([0-9]+) malformed=0 played=30 peak=([0-9]+)\n")
        message(FATAL_ERROR "the peer did not decode 30 BRV2 frames:\n${report}")
    endif()
    if(CMAKE_MATCH_1 GREATER voice_skipped)
        message(FATAL_ERROR "more sequence gaps (${CMAKE_MATCH_1}) than skipped frames: ${stats}")
    endif()
    if(CMAKE_MATCH_2 LESS 4000)
        message(FATAL_ERROR "decoded voice is too quiet for the 0.25 tone: peak=${CMAKE_MATCH_2}")
    endif()
    if(NOT trace MATCHES "event=voice mode=fake result=ready frames=480 capture=fake\n" OR
       NOT trace MATCHES "event=voice mode=fake result=stopped [^\n]*sequence_gaps=0 ")
        message(FATAL_ERROR "the voice lane did not run cleanly next to the network")
    endif()
    foreach(pair voice_frames_received=20 voice_frames_played=20 voice_frames_concealed=0
                 voice_frames_dropped=2 voice_frames_rate_limited=0)
        if(NOT stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair} for the peer's voice: ${stats}")
        endif()
    endforeach()
    stat_value("${stats}" voice_peak voice_peak)
    if(voice_peak LESS 4000)
        message(FATAL_ERROR "received voice is too quiet for the 0.25 tone: ${stats}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "voice over the network changed the non-network trace")
    endif()
    message(STATUS "core_app voice send and receive contract passed (skipped=${voice_skipped})")
    return()
endif()
if(MODE STREQUAL "voice_flood")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 2)
        message(FATAL_ERROR "only peers A and B connect in MODE=voice_flood: ${stats}")
    endif()
    stat_value("${stats}" voice_frames_rate_limited limited)
    stat_value("${stats}" voice_frames_received received)
    stat_value("${stats}" voice_frames_dropped dropped)
    stat_value("${stats}" voice_frames_relayed relayed)
    stat_value("${stats}" voice_relay_dropped relay_dropped)
    if(limited LESS 1)
        message(FATAL_ERROR "the flood was not rate limited: ${stats}")
    endif()
    if(received LESS 64)
        message(FATAL_ERROR "the server must accept at least one burst (64): ${stats}")
    endif()
    math(EXPR admitted "${received} + ${limited}")
    math(EXPR accounted "${received} + ${dropped} + ${limited}")
    if(admitted GREATER 200 OR accounted LESS 200)
        message(FATAL_ERROR "the 200 flood frames are not accounted for: ${stats}")
    endif()
    math(EXPR relay_total "${relayed} + ${relay_dropped}")
    if(relayed LESS 1 OR relay_total GREATER received)
        message(FATAL_ERROR "relayed frames must come from accepted frames: ${stats}")
    endif()
    if(NOT report MATCHES "voice_flood relayed_received=${relayed} foreign=0 malformed=0 echoed=0\n")
        message(FATAL_ERROR "peer B must receive exactly the ${relayed} relayed frames:\n${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "a voice flood changed the non-network trace")
    endif()
    message(STATUS "core_app voice_flood contract passed (limited=${limited} received=${received} relayed=${relayed})")
    return()
endif()
if(MODE STREQUAL "voice_mute")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 2)
        message(FATAL_ERROR "only peers A and B connect in MODE=voice_mute: ${stats}")
    endif()
    foreach(pair voice_frames_received=40 voice_frames_dropped=4 voice_frames_relayed=20
                 voice_frames_muted=20 voice_mute_requests=20 voice_mute_rejected=2
                 voice_relay_dropped=0 voice_frames_rate_limited=0)
        if(NOT stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${stats}")
        endif()
    endforeach()
    if(NOT report MATCHES "voice_mute muted_received=0\n")
        message(FATAL_ERROR "peer B received voice while A was muted:\n${report}")
    endif()
    if(NOT report MATCHES "voice_unmute received=20 foreign=0 gaps=0 malformed=0 played=20 peak=([0-9]+) first=20 echoed=0\n")
        message(FATAL_ERROR "peer B did not receive A's second burst after unmute:\n${report}")
    endif()
    if(CMAKE_MATCH_1 LESS 4000)
        message(FATAL_ERROR "relayed voice is too quiet for the 0.25 tone: ${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "voice mute changed the non-network trace")
    endif()
    message(STATUS "core_app voice_mute contract passed")
    return()
endif()
if(MODE STREQUAL "voice_relay" OR MODE STREQUAL "voice_relay_off")
    stat_value("${stats}" authenticated authenticated)
    if(NOT authenticated EQUAL 2)
        message(FATAL_ERROR "only peers A and B connect in MODE=${MODE}: ${stats}")
    endif()
    foreach(pair voice_frames_received=20 voice_frames_dropped=2 voice_relay_dropped=0
                 voice_frames_rate_limited=0)
        if(NOT stats MATCHES " ${pair}( |$)")
            message(FATAL_ERROR "expected ${pair}: ${stats}")
        endif()
    endforeach()
    expect_at_least("${stats}" session_handler_failed 1)
    if(MODE STREQUAL "voice_relay")
        set(want_relayed 20)
        set(want_report "voice_relay received=20 foreign=0 gaps=0 malformed=0 played=20 peak=([0-9]+) echoed=0\n")
    else()
        set(want_relayed 0)
        set(want_report "voice_relay received=0 foreign=0 gaps=0 malformed=0 played=0 peak=0 echoed=0\n")
    endif()
    stat_value("${stats}" voice_frames_relayed relayed)
    if(NOT relayed EQUAL want_relayed)
        message(FATAL_ERROR "want voice_frames_relayed=${want_relayed}: ${stats}")
    endif()
    if(NOT report MATCHES "${want_report}")
        message(FATAL_ERROR "peer B relay report does not match ${want_report}:\n${report}")
    endif()
    if(MODE STREQUAL "voice_relay" AND CMAKE_MATCH_1 LESS 4000)
        message(FATAL_ERROR "relayed voice is too quiet for the 0.25 tone: ${report}")
    endif()
    run_offline(offline)
    read_core_lines("${WORK_DIR}/network.trace" networked)
    read_core_lines("${WORK_DIR}/offline.trace" offline)
    if(NOT networked STREQUAL offline)
        message(FATAL_ERROR "voice relay changed the non-network trace")
    endif()
    message(STATUS "core_app ${MODE} contract passed")
    return()
endif()
stat_value("${stats}" authenticated authenticated)
if(MODE STREQUAL "single" OR MODE STREQUAL "keyring")
    # one connection only; the counts below belong to the loopback suite
    if(NOT authenticated EQUAL 1)
        message(FATAL_ERROR "the single-session peer authenticated ${authenticated} times")
    endif()
    if(MODE STREQUAL "keyring")
        if(trace MATCHES "00112233445566778899aabbccddeeff|event=keyring result=")
            message(FATAL_ERROR "the keyring run traced a key or a reload change:\n${trace}")
        endif()
        message(STATUS "core_app keyring-file contract passed")
        return()
    endif()
    message(STATUS "core_app single-session contract passed")
    return()
endif()
if(NOT authenticated EQUAL 3)
    message(FATAL_ERROR "peers A, A2 and F hold the PSK; authenticated=${authenticated}")
endif()
expect_at_least("${stats}" opened 6)
expect_at_least("${stats}" auth_timeouts 1)
expect_at_least("${stats}" admitted 1)
expect_at_least("${stats}" snapshots_sent 2)
expect_at_least("${stats}" rejected_stale 1)
expect_at_least("${stats}" rejected_schema 1)
expect_at_least("${stats}" decode_failed 1)
expect_at_least("${stats}" session_phase_rejected 1)
expect_at_least("${stats}" session_handler_failed 2)
expect_at_least("${stats}" physics_reports_sent 2)
expect_at_least("${stats}" physics_matched 1)
expect_at_least("${stats}" physics_desynced 2)
expect_at_least("${stats}" physics_decode_failed 1)
expect_at_least("${stats}" physics_corrections_sent 1)
stat_value("${stats}" clock_probes_answered probes_answered)
if(NOT probes_answered EQUAL 4)
    message(FATAL_ERROR "each of the 4 clock probes must be answered once: ${stats}")
endif()
expect_at_least("${stats}" clock_probe_decode_failed 2)
expect_at_least("${stats}" clock_replies_unmatched 3)
stat_value("${stats}" clock_samples_rejected samples_rejected)
if(NOT samples_rejected EQUAL 0)
    message(FATAL_ERROR "an unmatched clock reply became a sample: ${stats}")
endif()
expect_at_least("${stats}" clock_probes_sent 4)
expect_at_least("${stats}" clock_replies_matched 4)
expect_at_least("${stats}" clock_probes_lost 1)
string(REGEX MATCHALL "event=network_clock_offset [^\n]*" clock_lines "${trace}")
list(LENGTH clock_lines clock_line_count)
if(NOT clock_line_count EQUAL 1)
    message(FATAL_ERROR "want one network_clock_offset line (peer A), got ${clock_line_count}")
endif()
if(NOT clock_lines MATCHES "session=([0-9]+) offset_us=(-?)([0-9]+) error_us=([0-9]+) samples=4$")
    message(FATAL_ERROR "malformed network_clock_offset line: ${clock_lines}")
endif()
if(NOT "${CMAKE_MATCH_1}" IN_LIST auth_sessions)
    message(FATAL_ERROR "clock offset session ${CMAKE_MATCH_1} never authenticated: ${auth_sessions}")
endif()
if(NOT clock_lines MATCHES "session=[0-9]+ offset_us=(-?)([0-9]+) error_us=([0-9]+) samples=4$")
    message(FATAL_ERROR "malformed network_clock_offset line: ${clock_lines}")
endif()
if(CMAKE_MATCH_2 GREATER CMAKE_MATCH_3)
    message(FATAL_ERROR "server clock offset outside its error bound: ${clock_lines}")
endif()
if(NOT report MATCHES "clock_offset offset_us=-?[0-9]+ error_us=[0-9]+ samples=4\n")
    message(FATAL_ERROR "client report lacks the clock offset estimate")
endif()
stat_value("${stats}" physics_corrections_sent corrections_sent)
stat_value("${stats}" physics_desynced desynced)
if(corrections_sent GREATER desynced)
    message(FATAL_ERROR "a correction must clear the pending desync: ${stats}")
endif()
if(NOT report MATCHES "physics_correction tick=([0-9]+) bytes=[0-9]+")
    message(FATAL_ERROR "client report lacks the received physics correction")
endif()
set(correction_tick "${CMAKE_MATCH_1}")
if(NOT report MATCHES "physics_correction_applied tick=${correction_tick} converged=1\n")
    message(FATAL_ERROR "the client did not restore the correction to the reported state")
endif()
if(NOT report MATCHES "physics_delta_correction tick=([0-9]+) bytes=([0-9]+) full_bytes=([0-9]+) baseline=([0-9]+) held=([0-9]+) attempts=[1-3]\n")
    message(FATAL_ERROR "client report lacks the delta physics correction")
endif()
set(delta_tick "${CMAKE_MATCH_1}")
if(NOT CMAKE_MATCH_2 LESS CMAKE_MATCH_3)
    message(FATAL_ERROR "the delta correction is not smaller than the full one: ${CMAKE_MATCH_0}")
endif()
if(NOT CMAKE_MATCH_4 EQUAL CMAKE_MATCH_5)
    message(FATAL_ERROR "the delta is not against the snapshot the client holds: ${CMAKE_MATCH_0}")
endif()
if(CMAKE_MATCH_4 LESS correction_tick)
    message(FATAL_ERROR "the delta baseline predates the first correction: ${CMAKE_MATCH_0}")
endif()
if(report MATCHES "physics_extra_correction_applied tick=[0-9]+ converged=0")
    message(FATAL_ERROR "an extra full correction did not converge")
endif()
if(NOT report MATCHES "physics_delta_correction_applied tick=${delta_tick} converged=1\n")
    message(FATAL_ERROR "the client did not restore the delta correction to the reported state")
endif()
stat_value("${stats}" physics_delta_corrections_sent delta_sent)
if(NOT delta_sent EQUAL 1)
    message(FATAL_ERROR "want exactly one delta correction: ${stats}")
endif()
if(NOT report MATCHES "physics_report tick=([0-9]+)")
    message(FATAL_ERROR "client report lacks the received physics report")
endif()
set(physics_tick "${CMAKE_MATCH_1}")
if(NOT trace MATCHES "event=network_physics_sync result=desync tick=${physics_tick}\n")
    message(FATAL_ERROR "the server did not trace the desync at tick ${physics_tick}")
endif()
string(REGEX MATCHALL "event=network_physics_sync result=desync" desync_lines "${trace}")
list(LENGTH desync_lines desync_count)
if(NOT desync_count EQUAL 1)
    message(FATAL_ERROR "the desync must be traced once, got ${desync_count}")
endif()

run_offline(offline)
read_core_lines("${WORK_DIR}/network.trace" networked)
read_core_lines("${WORK_DIR}/offline.trace" offline)
list(LENGTH networked networked_count)
list(LENGTH offline offline_count)
if(NOT networked_count EQUAL offline_count OR NOT networked STREQUAL offline)
    message(FATAL_ERROR
        "network input changed the simulation: ${networked_count} vs ${offline_count} lines")
endif()
if(NOT report MATCHES "snapshot frame=[0-9]+ generation=([0-9]+) user_index=([0-9]+)")
    message(FATAL_ERROR "client report lacks the received snapshot")
endif()
set(peer_generation "${CMAKE_MATCH_1}")
if(NOT trace MATCHES "event=level_loaded generation=${peer_generation}\n")
    message(FATAL_ERROR "snapshot generation ${peer_generation} is not the live level")
endif()
message(STATUS "core_app authenticated loopback contract passed (${networked_count} lines)")
