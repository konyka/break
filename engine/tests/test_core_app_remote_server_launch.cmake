foreach(var CORE_APP ASSET_DIR SCENARIO TRACE_FILE PORT_FILE TLS_CERT TLS_KEY
        FIRE_REPORT PRODUCTION_READY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()

set(deadline 300)
while((NOT EXISTS "${FIRE_REPORT}" OR NOT EXISTS "${PRODUCTION_READY}") AND deadline GREATER 0)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    math(EXPR deadline "${deadline}-1")
endwhile()
if(NOT EXISTS "${FIRE_REPORT}" OR NOT EXISTS "${PRODUCTION_READY}")
    message(FATAL_ERROR "production clients did not become ready before server startup")
endif()

set(aspect_identity_args "")
if(ASPECT_IDENTITY)
    set(aspect_identity_args --aspect-identity)
endif()
set(combat_projectile_args --combat-projectile)
if(DEFINED COMBAT_PROJECTILE AND "${COMBAT_PROJECTILE}" STREQUAL "0")
    set(combat_projectile_args)
endif()
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
        --trace "${TRACE_FILE}"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${PORT_FILE}"
        --net-poll-ms 1 --world-replication --aspect-replication ${aspect_identity_args}
        --combat ${combat_projectile_args}
    RESULT_VARIABLE server_rc OUTPUT_VARIABLE server_out ERROR_VARIABLE server_err
    TIMEOUT 180)
if(NOT server_rc EQUAL 0)
    message(FATAL_ERROR "production server: rc=${server_rc}\n${server_out}\n${server_err}")
endif()
