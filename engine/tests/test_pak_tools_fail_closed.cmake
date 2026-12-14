# packer and verify_pak are fail-closed: any input that cannot be opened,
# enumerated, classified or sized aborts the run, packer leaves an existing
# output byte-for-byte intact with no temporary residue, and verify_pak
# reports failure. Also exercises the u32 size/offset limits with sparse files.
# -DPACKER=<packer> -DVERIFY=<verify_pak> -DWORK=<scratch dir>
# -DPACKER_FAULT/-DVERIFY_FAULT=<tool copies linked with pak_tool_fault_shim.c>
#   (optional; Linux GNU/Clang only)
# -DTOOL_RUNNER=<emulator list>, -DTARGET_POSIX=<bool>, -DNATIVE_POSIX=<bool>
if(NOT DEFINED PACKER OR NOT DEFINED VERIFY OR NOT DEFINED WORK)
    message(FATAL_ERROR "PACKER, VERIFY and WORK are required")
endif()
if(NOT DEFINED TARGET_POSIX)
    set(TARGET_POSIX "${UNIX}")
endif()
if(NOT DEFINED NATIVE_POSIX)
    set(NATIVE_POSIX "${TARGET_POSIX}")
endif()

function(assert_pack_refused label output expected_err)
    if(rc EQUAL 0)
        message(FATAL_ERROR "${label}: packer succeeded (${rc}): ${out}${err}")
    endif()
    if(NOT err MATCHES "${expected_err}")
        message(FATAL_ERROR "${label}: packer stderr lacks '${expected_err}': ${err}")
    endif()
    file(READ "${output}" kept)
    if(NOT kept STREQUAL "OLD")
        message(FATAL_ERROR "${label}: refused pack changed the existing output")
    endif()
    file(GLOB tmp_files "${output}.tmp*")
    if(tmp_files)
        message(FATAL_ERROR "${label}: packer left temporary output residue: ${tmp_files}")
    endif()
    message(STATUS "${label}: packer refused: RUN")
endfunction()

function(assert_verify_failed label expected_err)
    if(rc EQUAL 0)
        message(FATAL_ERROR "${label}: verify_pak succeeded: ${out}${err}")
    endif()
    if(NOT err MATCHES "${expected_err}")
        message(FATAL_ERROR "${label}: verify_pak stderr lacks '${expected_err}': ${err}")
    endif()
    message(STATUS "${label}: verify_pak failed: RUN")
endfunction()

macro(run_tool)
    execute_process(COMMAND ${ARGN}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
endmacro()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/src/sub")
file(WRITE "${WORK}/src/a.txt" "alpha")
file(WRITE "${WORK}/src/sub/b.txt" "beta")

run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/good.pak" "${WORK}/src")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "baseline pack failed (${rc}): ${out}${err}")
endif()
run_tool(${TOOL_RUNNER} "${VERIFY}" "${WORK}/good.pak" "${WORK}/src")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "baseline verify failed (${rc}): ${out}${err}")
endif()

# A command-line input that does not exist is an error, not a warning.
file(WRITE "${WORK}/missing.pak" "OLD")
run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/missing.pak" "${WORK}/src"
         "${WORK}/no-such-input")
assert_pack_refused("missing input" "${WORK}/missing.pak" "no-such-input")

if(TARGET_POSIX)
    # A dangling link cannot be classified: the tree is not what it claims.
    file(CREATE_LINK "${WORK}/src/absent-target" "${WORK}/src/dangling"
         SYMBOLIC RESULT link_rc)
    if(NOT link_rc STREQUAL "0")
        message(FATAL_ERROR "could not create dangling symlink: ${link_rc}")
    endif()
    file(WRITE "${WORK}/dangling.pak" "OLD")
    run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/dangling.pak" "${WORK}/src")
    assert_pack_refused("dangling link" "${WORK}/dangling.pak" "dangling")
    run_tool(${TOOL_RUNNER} "${VERIFY}" "${WORK}/good.pak" "${WORK}/src")
    assert_verify_failed("dangling link" "dangling")
    file(REMOVE "${WORK}/src/dangling")

    # A FIFO is classified (not an error) and stays ignored.
    execute_process(COMMAND mkfifo "${WORK}/src/fifo" RESULT_VARIABLE fifo_rc)
    if(NOT fifo_rc EQUAL 0)
        message(FATAL_ERROR "mkfifo failed: ${fifo_rc}")
    endif()
    run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/fifo.pak" "${WORK}/src")
    if(NOT rc EQUAL 0 OR NOT out MATCHES "Packed 2 files")
        message(FATAL_ERROR "FIFO must stay ignored by packer (${rc}): ${out}${err}")
    endif()
    run_tool(${TOOL_RUNNER} "${VERIFY}" "${WORK}/good.pak" "${WORK}/src")
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "FIFO must stay ignored by verify_pak (${rc}): ${out}${err}")
    endif()
    file(REMOVE "${WORK}/src/fifo")
    message(STATUS "FIFO remains ignored: RUN")
else()
    message(STATUS "dangling link and FIFO contracts: NOT RUN on this target")
endif()

# An unreadable subdirectory is an OPEN failure. Root bypasses mode bits.
set(open_contract_run OFF)
if(NATIVE_POSIX)
    execute_process(COMMAND id -u OUTPUT_VARIABLE uid OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT uid STREQUAL "0")
        set(open_contract_run ON)
    endif()
endif()
if(open_contract_run)
    file(MAKE_DIRECTORY "${WORK}/src/locked")
    file(WRITE "${WORK}/src/locked/c.txt" "gamma")
    execute_process(COMMAND chmod 000 "${WORK}/src/locked")
    file(WRITE "${WORK}/locked.pak" "OLD")
    run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/locked.pak" "${WORK}/src")
    set(pack_rc "${rc}")
    set(pack_out "${out}")
    set(pack_err "${err}")
    run_tool(${TOOL_RUNNER} "${VERIFY}" "${WORK}/good.pak" "${WORK}/src")
    execute_process(COMMAND chmod 700 "${WORK}/src/locked")
    set(verify_rc "${rc}")
    set(verify_err "${err}")
    set(rc "${pack_rc}")
    set(out "${pack_out}")
    set(err "${pack_err}")
    assert_pack_refused("unreadable directory" "${WORK}/locked.pak" "locked")
    set(rc "${verify_rc}")
    set(err "${verify_err}")
    assert_verify_failed("unreadable directory" "locked")
    file(REMOVE_RECURSE "${WORK}/src/locked")

    # An input that can be sized but not read fails the checksum pass before
    # any output exists.
    file(WRITE "${WORK}/src/unreadable.txt" "delta")
    execute_process(COMMAND chmod 000 "${WORK}/src/unreadable.txt")
    file(WRITE "${WORK}/unreadable.pak" "OLD")
    run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/unreadable.pak" "${WORK}/src")
    execute_process(COMMAND chmod 600 "${WORK}/src/unreadable.txt")
    assert_pack_refused("unreadable input file" "${WORK}/unreadable.pak" "unreadable.txt")
    file(REMOVE "${WORK}/src/unreadable.txt")
else()
    message(STATUS "unreadable directory contract: NOT RUN (non-POSIX host or root)")
endif()

if(DEFINED PACKER_FAULT AND DEFINED VERIFY_FAULT)
    # readdir fails mid-enumeration: an incomplete listing must not be packed.
    file(WRITE "${WORK}/enum.pak" "OLD")
    # The explicit file input needs no readdir, so the pak would not be empty
    # if packer ignored the failed directory enumeration.
    run_tool(${CMAKE_COMMAND} -E env PAK_TOOL_FAULT_READDIR=1
             "${PACKER_FAULT}" "${WORK}/enum.pak" "${WORK}/src/sub/b.txt" "${WORK}/src")
    if(NOT err MATCHES "PAK_TOOL_FAULT_INJECTED readdir")
        message(FATAL_ERROR "packer readdir fault was not injected: ${err}")
    endif()
    if(err MATCHES "no files to pack")
        message(FATAL_ERROR "enumeration error case degenerated to an empty pak: ${err}")
    endif()
    assert_pack_refused("enumeration error" "${WORK}/enum.pak" "enumerate")
    run_tool(${CMAKE_COMMAND} -E env PAK_TOOL_FAULT_READDIR=1
             "${VERIFY_FAULT}" "${WORK}/good.pak" "${WORK}/src")
    if(NOT err MATCHES "PAK_TOOL_FAULT_INJECTED readdir")
        message(FATAL_ERROR "verify readdir fault was not injected: ${err}")
    endif()
    assert_verify_failed("enumeration error" "enumerate")

    # The input classifies as a regular file (stat call 1) but its size query
    # (stat call 2) fails, e.g. because it was replaced in between.
    file(WRITE "${WORK}/size.pak" "OLD")
    run_tool(${CMAKE_COMMAND} -E env "PAK_TOOL_FAULT_STAT_PATH=${WORK}/src/a.txt"
             PAK_TOOL_FAULT_STAT_CALL=2
             "${PACKER_FAULT}" "${WORK}/size.pak" "${WORK}/src/a.txt" "${WORK}/src/sub")
    if(NOT err MATCHES "PAK_TOOL_FAULT_INJECTED stat 2")
        message(FATAL_ERROR "packer size-query fault was not injected: ${err}")
    endif()
    assert_pack_refused("size query error" "${WORK}/size.pak" "a.txt")

    # The input changes between the checksum pass and the write pass (the
    # first read of the second open returns a different byte): the entry
    # table already holds the old CRC, so the pak must not be committed.
    file(WRITE "${WORK}/change.pak" "OLD")
    run_tool(${CMAKE_COMMAND} -E env "PAK_TOOL_FAULT_CHANGE_PATH=${WORK}/src/a.txt"
             "${PACKER_FAULT}" "${WORK}/change.pak" "${WORK}/src/a.txt" "${WORK}/src/sub")
    if(NOT err MATCHES "PAK_TOOL_FAULT_INJECTED change")
        message(FATAL_ERROR "packer input-change fault was not injected: ${err}")
    endif()
    assert_pack_refused("input changed during packing" "${WORK}/change.pak"
                        "input changed during packing: ${WORK}/src/a.txt")

    # The input grows after its size was scanned: packing only the scanned
    # prefix would silently drop the new tail, so the run must be refused.
    file(WRITE "${WORK}/src/grow.txt" "grow")
    file(WRITE "${WORK}/grow.pak" "OLD")
    run_tool(${CMAKE_COMMAND} -E env "PAK_TOOL_FAULT_GROW_PATH=${WORK}/src/grow.txt"
             "${PACKER_FAULT}" "${WORK}/grow.pak" "${WORK}/src/grow.txt")
    if(NOT err MATCHES "PAK_TOOL_FAULT_INJECTED grow")
        message(FATAL_ERROR "packer input-growth fault was not injected: ${err}")
    endif()
    assert_pack_refused("input grew during packing" "${WORK}/grow.pak" "grew since it was scanned")
    file(REMOVE "${WORK}/src/grow.txt")
else()
    message(STATUS "readdir, size-query, input-change and input-growth fault injection: NOT RUN (no fault shim)")
endif()

# u32 limits, using sparse files so no payload is ever written: a single file
# over 4 GiB, and an entry whose start offset passes 4 GiB (three 2 GiB parts).
# packer must reject both before it opens the output. dd seek works on Linux and macOS alike.
function(make_sparse path size result_var)
    execute_process(COMMAND dd if=/dev/null "of=${path}" bs=1 "seek=${size}"
                    RESULT_VARIABLE sparse_rc OUTPUT_QUIET ERROR_QUIET)
    set(${result_var} "${sparse_rc}" PARENT_SCOPE)
endfunction()
set(sparse_run OFF)
if(NATIVE_POSIX)
    file(MAKE_DIRECTORY "${WORK}/sparse")
    make_sparse("${WORK}/sparse/probe.bin" 4294967296 probe_rc)
    set(probe_size 0)
    if(probe_rc EQUAL 0 AND EXISTS "${WORK}/sparse/probe.bin")
        file(SIZE "${WORK}/sparse/probe.bin" probe_size)
    endif()
    if(probe_size EQUAL 4294967296)
        execute_process(COMMAND du -k "${WORK}/sparse/probe.bin"
                        OUTPUT_VARIABLE du_out ERROR_QUIET)
        string(REGEX MATCH "^[0-9]+" du_kib "${du_out}")
        if(NOT du_kib STREQUAL "" AND du_kib LESS 1024)
            set(sparse_run ON)
        endif()
    endif()
    file(REMOVE_RECURSE "${WORK}/sparse")
endif()
if(sparse_run)
    file(MAKE_DIRECTORY "${WORK}/big" "${WORK}/total")
    file(WRITE "${WORK}/big/small.txt" "small")
    make_sparse("${WORK}/big/huge.bin" 4294967296 big_rc)
    foreach(i 0 1 2)
        make_sparse("${WORK}/total/part${i}.bin" 2147483648 part_rc)
        if(NOT part_rc EQUAL 0)
            message(FATAL_ERROR "could not create sparse part ${i}")
        endif()
    endforeach()
    if(NOT big_rc EQUAL 0)
        message(FATAL_ERROR "could not create sparse 4 GiB file")
    endif()

    file(WRITE "${WORK}/big.pak" "OLD")
    run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/big.pak" "${WORK}/big")
    assert_pack_refused("single file over 4 GiB" "${WORK}/big.pak" "huge.bin")

    file(WRITE "${WORK}/total.pak" "OLD")
    run_tool(${TOOL_RUNNER} "${PACKER}" "${WORK}/total.pak" "${WORK}/total")
    assert_pack_refused("entry offset over 4 GiB" "${WORK}/total.pak"
                        "total data size exceeds 4 GB")
    file(REMOVE_RECURSE "${WORK}/big" "${WORK}/total")
else()
    message(STATUS "sparse 4 GiB limit contracts: NOT RUN (no sparse-file support)")
endif()

file(REMOVE_RECURSE "${WORK}")
