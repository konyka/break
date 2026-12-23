foreach(var CORE_APP ASSET_DIR SCENARIO WORK_DIR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(log "${WORK_DIR}/item.log")
file(WRITE "${log}" "core-app-level-users 1\n")
foreach(tick RANGE 1 140)
    set(ay0 0)
    set(ax1 0)
    set(ay1 0)
    set(ax2 0)
    set(ay2 0)
    if(tick LESS_EQUAL 35)
        set(ay0 8)
    endif()
    if(tick LESS_EQUAL 10)
        set(ax1 -8)
    endif()
    if(tick GREATER_EQUAL 11 AND tick LESS_EQUAL 60)
        set(ay1 8)
    endif()
    if(tick LESS_EQUAL 30)
        set(ax2 -8)
    endif()
    if(tick GREATER_EQUAL 31 AND tick LESS_EQUAL 65)
        set(ay2 8)
    endif()
    set(session2 11)
    if(tick GREATER_EQUAL 80)
        set(session2 12)
    endif()
    file(APPEND "${log}" "1 ${tick} 0 7 1 0 ${ay0} 0\n")
    file(APPEND "${log}" "1 ${tick} 1 9 1 ${ax1} ${ay1} 0\n")
    file(APPEND "${log}" "1 ${tick} 2 ${session2} 1 ${ax2} ${ay2} 0\n")
endforeach()
set(movie "${WORK_DIR}/no_triggers.xml")
file(WRITE "${movie}" "<Sequence Flags=\"4104\" StartTime=\"0\" EndTime=\"3\"><Nodes/></Sequence>")

function(run_item_replay suffix)
    set(extra "")
    if("${suffix}" STREQUAL "movie")
        set(extra --movie "${movie}")
    endif()
    execute_process(
        COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SCENARIO}" ${extra}
            --level-users-replay "${log}" --trace "${WORK_DIR}/${suffix}.trace"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    set(trace "")
    if(EXISTS "${WORK_DIR}/${suffix}.trace")
        file(READ "${WORK_DIR}/${suffix}.trace" trace)
    endif()
    set(rc "${rc}" PARENT_SCOPE)
    set(out "${out}" PARENT_SCOPE)
    set(err "${err}" PARENT_SCOPE)
    set(trace "${trace}" PARENT_SCOPE)
endfunction()

run_item_replay(normal)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "level users item: rc=${rc}\n${out}\n${err}\n${trace}")
endif()
foreach(slot 0 1 2)
    string(REGEX MATCH
        "event=level_user_area tick=[0-9]+ generation=1 slot=${slot} area=trigger kind=enter"
        area_enter "${trace}")
    if(area_enter STREQUAL "")
        message(FATAL_ERROR "level users item: slot ${slot} never entered the trigger\n${trace}")
    endif()
endforeach()
string(REGEX MATCHALL
    "event=level_user_flow kind=post tick=[0-9]+ generation=1 slot=[0-9]+ key=1001 status=0"
    posts "${trace}")
list(LENGTH posts post_count)
if(NOT post_count EQUAL 3)
    message(FATAL_ERROR "level users item: expected three remote posts, got ${post_count}")
endif()
string(REGEX MATCH
    "event=level_user_flow kind=post tick=34 generation=1 slot=0 key=1001 status=0"
    post0 "${trace}")
string(REGEX MATCH
    "event=level_user_item tick=65 generation=1 slot=0 entity=[0-9]+ entity_generation=[0-9]+ item=1 count=1"
    item0 "${trace}")
if(post0 STREQUAL "" OR item0 STREQUAL "")
    message(FATAL_ERROR "level users item: slot 0 must post at 34 and gain at 65\n${trace}")
endif()
string(REGEX MATCH
    "event=level_user_flow kind=post tick=([0-9]+) generation=1 slot=1 key=1001 status=0"
    post1 "${trace}")
set(post1_tick "${CMAKE_MATCH_1}")
if(post1 STREQUAL "")
    message(FATAL_ERROR "level users item: missing slot 1 post\n${trace}")
endif()
math(EXPR item1_tick "${post1_tick} + 31")
string(REGEX MATCH
    "event=level_user_item tick=${item1_tick} generation=1 slot=1 entity=[0-9]+ entity_generation=[0-9]+ item=1 count=1"
    item1 "${trace}")
if(item1 STREQUAL "")
    message(FATAL_ERROR "level users item: slot 1 post ${post1_tick} did not gain at ${item1_tick}\n${trace}")
endif()
string(REGEX MATCH
    "event=level_user_flow kind=post tick=([0-9]+) generation=1 slot=2 key=1001 status=0"
    post2 "${trace}")
set(post2_tick "${CMAKE_MATCH_1}")
if(post2 STREQUAL "" OR post2_tick GREATER_EQUAL 80)
    message(FATAL_ERROR "level users item: slot 2 must post before its session swap\n${trace}")
endif()
string(REGEX MATCH
    "event=level_user_flow kind=discarded tick=80 generation=1 slot=2 old_session=11 entity=[0-9]+ entity_generation=[0-9]+ pending=1"
    discarded "${trace}")
if(discarded STREQUAL "")
    message(FATAL_ERROR "level users item: slot 2 did not discard its old pending event\n${trace}")
endif()
foreach(pattern
        "event=level_user_item tick=[0-9]+ generation=1 slot=2 "
        "event=item generation="
        "event=flow kind=post key=1001 "
        "event=flow kind=tick_failed "
        "event=haptic area="
        "event=audio kind=play_3d[^\n]*sound=(item|chaser)")
    string(REGEX MATCHALL "${pattern}" forbidden "${trace}")
    list(LENGTH forbidden forbidden_count)
    if(NOT forbidden_count EQUAL 0)
        message(FATAL_ERROR "level users item: unexpected ${pattern}: ${forbidden}")
    endif()
endforeach()

set(normal_trace "${trace}")
run_item_replay(movie)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "level users item movie: rc=${rc}\n${out}\n${err}\n${trace}")
endif()
foreach(slot 0 1 2)
    string(REGEX MATCH
        "event=level_user_area tick=[0-9]+ generation=1 slot=${slot} area=trigger kind=enter"
        area_enter "${trace}")
    if(area_enter STREQUAL "")
        message(FATAL_ERROR "level users item movie: slot ${slot} lost its Area trace")
    endif()
endforeach()
foreach(pattern
        "event=level_user_flow kind=post "
        "event=level_user_item ")
    string(REGEX MATCHALL "${pattern}" forbidden "${trace}")
    list(LENGTH forbidden forbidden_count)
    if(NOT forbidden_count EQUAL 0)
        message(FATAL_ERROR "level users item movie: disabled triggers produced ${forbidden}")
    endif()
endforeach()
message(STATUS "level users item: slot0=65 slot1=${item1_tick} slot2 discarded at 80; NO_TRIGGERS passed")
