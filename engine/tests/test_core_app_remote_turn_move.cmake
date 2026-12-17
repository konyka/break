# Production core_app --prediction --level-users server and production
# core_app --connect --level-users client. The client turns its view with
# the mouse (rotate_yaw, about 1.4985 rad) and then holds W. As the reference
# client rotates its local movement by its view before sending, the inputs
# go out in world axes (ax=8 ay=1), and the server moves the character
# mostly along +x instead of +z.
foreach(var CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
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
list(GET results 0 server_rc)
list(GET results 1 client_rc)
set(server_trace "")
if(EXISTS "${WORK_DIR}/server.trace")
    file(READ "${WORK_DIR}/server.trace" server_trace)
endif()
if(NOT "${server_rc}" STREQUAL "0" OR NOT "${client_rc}" STREQUAL "0")
    message(FATAL_ERROR "turn move: server=${server_rc} client=${client_rc}\n${out}\n${err}")
endif()
# Inputs while W is held are the rotated (ax=8 ay=1); none is the unrotated
# forward (ax=0 ay=8).
string(REGEX MATCHALL "slot=0 ax=8 ay=1 x=[-0-9.e+]+ y=[-0-9.e+]+ z=[-0-9.e+]+" turned
    "${server_trace}")
list(LENGTH turned turned_count)
if(turned_count LESS 8)
    message(FATAL_ERROR "turn move: only ${turned_count} rotated forward frames; need at least 8")
endif()
if(server_trace MATCHES "slot=0 ax=0 ay=8 ")
    message(FATAL_ERROR "turn move: an unrotated forward input reached the server")
endif()
# Compare the first and last rotated samples over the full trajectory. The
# direction assertion must not depend on connection/drain duration.
list(GET turned 0 first)
list(GET turned -1 last)
string(REGEX MATCH "x=([-0-9.e+]+) y=[-0-9.e+]+ z=([-0-9.e+]+)" _ "${first}")
set(first_x "${CMAKE_MATCH_1}")
set(first_z "${CMAKE_MATCH_2}")
string(REGEX MATCH "x=([-0-9.e+]+) y=[-0-9.e+]+ z=([-0-9.e+]+)" _ "${last}")
set(last_x "${CMAKE_MATCH_1}")
set(last_z "${CMAKE_MATCH_2}")
# Require useful forward displacement and direct x-dominance: forward is mostly
# +x at this yaw when twice the absolute z displacement is less than x's.
# CMake has no float maths: compare whole metres.
string(REGEX REPLACE "\\..*" "" first_x_i "${first_x}")
string(REGEX REPLACE "\\..*" "" last_x_i "${last_x}")
string(REGEX REPLACE "\\..*" "" first_z_i "${first_z}")
string(REGEX REPLACE "\\..*" "" last_z_i "${last_z}")
math(EXPR moved_x "${last_x_i} - ${first_x_i}")
math(EXPR moved_z "${last_z_i} - ${first_z_i}")
if(moved_z LESS 0)
    math(EXPR moved_z "-${moved_z}")
endif()
if(NOT moved_x GREATER 5)
    message(FATAL_ERROR "turn move: x moved only ${moved_x} m (${first_x} -> ${last_x})")
endif()
math(EXPR twice_moved_z "2 * ${moved_z}")
if(NOT twice_moved_z LESS moved_x)
    message(FATAL_ERROR
        "turn move: x-dominance failed: 2*abs(dz)=${twice_moved_z} >= dx=${moved_x} "
        "(x ${first_x} -> ${last_x}, z ${first_z} -> ${last_z})")
endif()
message(STATUS "production turned movement: full trajectory rotated_frames=${turned_count} x ${first_x} -> ${last_x} z ${first_z} -> ${last_z} moved_x=${moved_x} moved_z=${moved_z} predicate=2*moved_z<dx (${twice_moved_z}<${moved_x})")
