# A recorded level-user log drives slot 0: it walks left towards the level
# vehicle (ticks 1..50), presses interact at tick 80 (enter) and at 140
# (exit, placed at the exit point), walks right (ticks 160..190) and presses
# at 200, now out of reach: refused. It walks back, enters at 250 and drives
# forward (ay=8, ticks 256..269). At tick 270 the slot's session changes
# while it drives: the vehicle is freed, and the new session's press at 275
# is an enter (refused: the new character spawned out of reach), never an
# exit. The replay is offline, so the presses land on exact ticks.
foreach(var CORE_APP ASSET_DIR SCENARIO LOG VIEW_SCENARIO VIEW_LOG WORK_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
        --level-users-replay "${LOG}" --trace "${WORK_DIR}/replay.trace"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
set(trace "")
if(EXISTS "${WORK_DIR}/replay.trace")
    file(READ "${WORK_DIR}/replay.trace" trace)
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "level users vehicle: rc=${rc}\n${out}\n${err}")
endif()
string(REGEX MATCHALL "event=level_user_vehicle_[a-z]+ tick=[0-9]+ generation=1 slot=0 ok=[01]"
    events "${trace}")
set(expected
    "event=level_user_vehicle_enter tick=80 generation=1 slot=0 ok=1"
    "event=level_user_vehicle_exit tick=140 generation=1 slot=0 ok=1"
    "event=level_user_vehicle_enter tick=200 generation=1 slot=0 ok=0"
    "event=level_user_vehicle_enter tick=250 generation=1 slot=0 ok=1"
    "event=level_user_vehicle_enter tick=275 generation=1 slot=0 ok=0")
if(NOT "${events}" STREQUAL "${expected}")
    message(FATAL_ERROR "level users vehicle: events\nexpected=${expected}\nactual=${events}")
endif()
foreach(tick 80 139)
    if(NOT trace MATCHES "event=vehicle tick=${tick} generation=1 occupied=1 ")
        message(FATAL_ERROR "level users vehicle: not occupied at tick ${tick}")
    endif()
endforeach()
if(NOT trace MATCHES "event=vehicle tick=140 generation=1 occupied=0 ")
    message(FATAL_ERROR "level users vehicle: still occupied after the exit")
endif()
# while seated the slot rides on the chassis; after the exit it stands at the
# exit point, 1.7 m to the chassis's right
string(REGEX MATCH "event=vehicle tick=139 generation=1 occupied=1 throttle=[^ ]+ grounded=[0-9]+ x=([-0-9.e]+) z=([-0-9.e]+)" _ "${trace}")
set(chassis_x "${CMAKE_MATCH_1}")
string(REGEX MATCH "event=level_user tick=141 generation=1 slot=0 ax=0 ay=0 x=([-0-9.e]+) " _ "${trace}")
set(exit_x "${CMAKE_MATCH_1}")
if(chassis_x STREQUAL "" OR exit_x STREQUAL "")
    message(FATAL_ERROR "level users vehicle: missing chassis or exit position")
endif()
if(exit_x LESS_EQUAL chassis_x)
    message(FATAL_ERROR "level users vehicle: exit x ${exit_x} not right of chassis x ${chassis_x}")
endif()
if(NOT trace MATCHES "event=vehicle tick=269 generation=1 occupied=1 throttle=1 ")
    message(FATAL_ERROR "level users vehicle: the remote driver's throttle did not reach the vehicle")
endif()
if(NOT trace MATCHES "event=level_user_leave tick=270 generation=1 slot=0\n" OR
   NOT trace MATCHES "event=vehicle tick=270 generation=1 occupied=0 ")
    message(FATAL_ERROR "level users vehicle: a session swap did not free the vehicle")
endif()
message(STATUS "level users vehicle: enter 80, exit 140, refused 200, drive 250, freed 270")

set(VIEW_WORK_DIR "${WORK_DIR}/view")
file(REMOVE_RECURSE "${VIEW_WORK_DIR}")
file(MAKE_DIRECTORY "${VIEW_WORK_DIR}")
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${VIEW_SCENARIO}"
        --level-users-replay "${VIEW_LOG}" --trace "${VIEW_WORK_DIR}/replay.trace"
    RESULT_VARIABLE view_rc OUTPUT_VARIABLE view_out ERROR_VARIABLE view_err TIMEOUT 120)
set(view_trace "")
if(EXISTS "${VIEW_WORK_DIR}/replay.trace")
    file(READ "${VIEW_WORK_DIR}/replay.trace" view_trace)
endif()
if(NOT view_rc EQUAL 0)
    message(FATAL_ERROR "level users vehicle view: rc=${view_rc}\n${view_out}\n${view_err}")
endif()
string(REGEX MATCHALL "event=level_user_vehicle_[a-z]+ tick=[0-9]+ generation=1 slot=0 ok=[01]"
    view_events "${view_trace}")
set(view_expected
    "event=level_user_vehicle_enter tick=1 generation=1 slot=0 ok=0"
    "event=level_user_vehicle_enter tick=60 generation=1 slot=0 ok=1"
    "event=level_user_vehicle_exit tick=70 generation=1 slot=0 ok=1"
    "event=level_user_vehicle_enter tick=80 generation=1 slot=0 ok=0"
    "event=level_user_vehicle_enter tick=90 generation=1 slot=0 ok=1")
if(NOT "${view_events}" STREQUAL "${view_expected}")
    message(FATAL_ERROR "level users vehicle view: events\nexpected=${view_expected}\nactual=${view_events}")
endif()
message(STATUS "level users vehicle view: refused out-of-reach 1, enter 60, exit 70, refused 80, enter 90")
