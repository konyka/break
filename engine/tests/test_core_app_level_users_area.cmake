foreach(var CORE_APP ASSET_DIR SCENARIO WORK_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(log "${WORK_DIR}/area.log")
file(WRITE "${log}" "core-app-level-users 1\n")
foreach(tick RANGE 1 89)
    if(tick LESS 80)
        set(session 7)
    else()
        set(session 8)
    endif()
    if(tick LESS_EQUAL 35)
        set(ay 8)
    elseif(tick GREATER_EQUAL 46 AND tick LESS_EQUAL 60)
        set(ay -8)
    else()
        set(ay 0)
    endif()
    file(APPEND "${log}" "1 ${tick} 0 ${session} 1 0 ${ay} 0\n")
endforeach()
foreach(tick RANGE 90 169)
    if(tick GREATER_EQUAL 91 AND tick LESS_EQUAL 125)
        set(ay 8)
    elseif(tick GREATER_EQUAL 136 AND tick LESS_EQUAL 150)
        set(ay -8)
    else()
        set(ay 0)
    endif()
    file(APPEND "${log}" "2 ${tick} 0 8 1 0 ${ay} 0\n")
endforeach()
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
        --level-users-replay "${log}" --trace "${WORK_DIR}/replay.trace"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
set(trace "")
if(EXISTS "${WORK_DIR}/replay.trace")
    file(READ "${WORK_DIR}/replay.trace" trace)
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "level users area: rc=${rc}\n${out}\n${err}")
endif()
string(REGEX MATCHALL "COREAPPTRACE version=1 event=level_user_area tick=[0-9]+ generation=[12] slot=0 area=(sight|trigger) kind=(enter|leave)" events "${trace}")
set(expected
    "COREAPPTRACE version=1 event=level_user_area tick=1 generation=1 slot=0 area=sight kind=enter"
    "COREAPPTRACE version=1 event=level_user_area tick=34 generation=1 slot=0 area=trigger kind=enter"
    "COREAPPTRACE version=1 event=level_user_area tick=50 generation=1 slot=0 area=trigger kind=leave"
    "COREAPPTRACE version=1 event=level_user_area tick=80 generation=1 slot=0 area=sight kind=leave"
    "COREAPPTRACE version=1 event=level_user_area tick=80 generation=1 slot=0 area=sight kind=enter"
    "COREAPPTRACE version=1 event=level_user_area tick=90 generation=2 slot=0 area=sight kind=enter"
    "COREAPPTRACE version=1 event=level_user_area tick=124 generation=2 slot=0 area=trigger kind=enter"
    "COREAPPTRACE version=1 event=level_user_area tick=140 generation=2 slot=0 area=trigger kind=leave")
if(NOT "${events}" STREQUAL "${expected}")
    message(FATAL_ERROR "level users area: events\nexpected=${expected}\nactual=${events}")
endif()
foreach(pattern
        "event=flow kind=post key=1001 "
        "event=haptic area="
        "event=audio kind=play_3d[^\n]*sound=chaser")
    string(REGEX MATCHALL "${pattern}" local_effects "${trace}")
    list(LENGTH local_effects local_effect_count)
    if(NOT local_effect_count EQUAL 0)
        message(FATAL_ERROR "level users area: remote enter caused local effects: ${local_effects}")
    endif()
endforeach()
foreach(expected_line
        "event=level_user_leave tick=80 generation=1 slot=0"
        "event=level_user_join tick=80 generation=1 slot=0"
        "event=level_user_join tick=90 generation=2 slot=0")
    if(NOT trace MATCHES "${expected_line}")
        message(FATAL_ERROR "level users area: missing ${expected_line}")
    endif()
endforeach()
message(STATUS "level users area: enter/leave, session swap and level reload passed")
