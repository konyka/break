# End-to-end: tools/packer writes a pak from a directory tree, tools/verify_pak
# checks it both ways (every source file is in the pak with identical bytes,
# and the pak holds no entry without a source file).
# The pak is v2 (per-entry CRC-32): `verify_pak --self` passes on it, exits 1
# naming the entry after a data byte is flipped, exits 1 reporting the entries
# dropped at mount when the archive is cut short, and exits 2 on a v1 pak.
# -DPACKER=<packer> -DVERIFY=<verify_pak> -DWORK=<scratch dir>
# -DFIXTURE=<pak_test_fixture> (byte flip, truncation, v1 pak writer)
# -DTOOL_RUNNER=<emulator list>, empty natively, runs the tools in a cross build.
if(NOT DEFINED PACKER OR NOT DEFINED VERIFY OR NOT DEFINED WORK OR NOT DEFINED FIXTURE)
    message(FATAL_ERROR "PACKER, VERIFY, FIXTURE and WORK are required")
endif()
if(NOT DEFINED TARGET_WINDOWS)
    set(TARGET_WINDOWS "${WIN32}")
endif()
if(NOT DEFINED TARGET_POSIX)
    set(TARGET_POSIX "${UNIX}")
endif()
if(NOT DEFINED NATIVE_WINDOWS)
    set(NATIVE_WINDOWS "${TARGET_WINDOWS}")
endif()

function(assert_no_tmp output)
    file(GLOB tmp_files "${output}.tmp*")
    if(tmp_files)
        message(FATAL_ERROR "packer left temporary output residue: ${tmp_files}")
    endif()
endfunction()

function(verify_exact_entries pak source expected_entries)
    execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${pak}" "${source}"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "verify_pak rejected a fresh pak (${rc}): ${out}${err}")
    endif()
    list(LENGTH expected_entries expected_count)
    if(NOT out MATCHES "(^|\n)${expected_count} pak entries")
        message(FATAL_ERROR
            "verify_pak did not report ${expected_count} pak entries: ${out}${err}")
    endif()
    string(REGEX MATCHALL "OK: '[^']+' \\([0-9]+ bytes\\) matches"
           actual_ok_lines "${out}")
    list(LENGTH actual_ok_lines actual_ok_count)
    if(NOT actual_ok_count EQUAL expected_count)
        message(FATAL_ERROR
            "verify_pak entry set was not exactly [${expected_entries}]: ${out}${err}")
    endif()
    foreach(entry IN LISTS expected_entries)
        string(FIND "${out}" "OK: '${entry}' (" entry_pos)
        if(entry_pos EQUAL -1)
            message(FATAL_ERROR
                "verify_pak omitted expected entry '${entry}': ${out}${err}")
        endif()
    endforeach()
endfunction()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/src/sub/deeper" "${WORK}/src/.hidden-dir")
file(WRITE "${WORK}/src/a.txt" "alpha")
file(WRITE "${WORK}/src/sub/b.lua" "return 2")
file(WRITE "${WORK}/src/sub/deeper/c.bin" "")
file(WRITE "${WORK}/src/.hidden-file" "root hidden")
file(WRITE "${WORK}/src/sub/.hidden-file" "nested hidden")
file(WRITE "${WORK}/src/.hidden-dir/secret" "hidden subtree")

set(expected_entries a.txt sub/b.lua sub/deeper/c.bin)
if(TARGET_POSIX)
    file(WRITE "${WORK}/src/real.bin" "linked bytes")
    file(CREATE_LINK "${WORK}/src/real.bin" "${WORK}/src/file_link"
         SYMBOLIC RESULT file_link_rc)
    if(NOT file_link_rc STREQUAL "0")
        message(FATAL_ERROR "could not create POSIX file symlink: ${file_link_rc}")
    endif()
    file(CREATE_LINK "${WORK}/src/sub" "${WORK}/src/dir_link"
         SYMBOLIC RESULT dir_link_rc)
    if(NOT dir_link_rc STREQUAL "0")
        message(FATAL_ERROR "could not create POSIX directory symlink: ${dir_link_rc}")
    endif()
    list(APPEND expected_entries real.bin file_link dir_link/b.lua dir_link/deeper/c.bin)
    message(STATUS "POSIX file and directory symlink contracts: RUN")
elseif(TARGET_WINDOWS AND NATIVE_WINDOWS)
    file(WRITE "${WORK}/src/real.bin" "linked bytes")
    file(TO_NATIVE_PATH "${WORK}/src/dir_link" native_dir_link)
    file(TO_NATIVE_PATH "${WORK}/src/sub" native_dir_target)
    execute_process(COMMAND cmd.exe /d /c mklink /J
                            "${native_dir_link}" "${native_dir_target}"
                    RESULT_VARIABLE junction_rc OUTPUT_VARIABLE junction_out
                    ERROR_VARIABLE junction_err)
    if(NOT junction_rc EQUAL 0)
        message(FATAL_ERROR
            "could not create native Windows junction (${junction_rc}): ${junction_out}${junction_err}")
    endif()
    list(APPEND expected_entries real.bin dir_link/b.lua dir_link/deeper/c.bin)
    message(STATUS "Native Windows directory junction contract: RUN")
else()
    message(STATUS "POSIX or native Windows link contracts: NOT RUN on this target/host")
endif()

if(TARGET_POSIX)
    # A fresh pak is private regardless of the caller's umask. This is an
    # intentional tightening from the historical fopen-based 0644 output.
    execute_process(COMMAND /bin/sh -c "umask 022; exec \"$@\"" packer-umask-022
                            ${TOOL_RUNNER} "${PACKER}" "${WORK}/out.pak" "${WORK}/src"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "packer failed under umask 022 (${rc}): ${out}${err}")
    endif()
    execute_process(COMMAND ls -ld "${WORK}/out.pak"
                    RESULT_VARIABLE mode_rc OUTPUT_VARIABLE mode_out ERROR_VARIABLE mode_err)
    if(NOT mode_rc EQUAL 0)
        message(FATAL_ERROR "could not inspect fresh pak permissions: ${mode_err}")
    endif()
    string(SUBSTRING "${mode_out}" 0 10 output_mode)
    if(NOT output_mode STREQUAL "-rw-------")
        message(FATAL_ERROR
            "fresh pak under umask 022 must be POSIX 0600, got '${output_mode}': ${mode_out}")
    endif()
    message(STATUS "POSIX umask 022 fresh-output 0600 contract: RUN")
else()
    execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/out.pak" "${WORK}/src"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "packer failed (${rc}): ${out}${err}")
    endif()
endif()
verify_exact_entries("${WORK}/out.pak" "${WORK}/src" "${expected_entries}")

# The packer writes format v2 (header word 1 == 2, little-endian).
file(READ "${WORK}/out.pak" pak_version_hex OFFSET 4 LIMIT 4 HEX)
if(NOT pak_version_hex STREQUAL "02000000")
    message(FATAL_ERROR "packer did not write a v2 pak (version bytes ${pak_version_hex})")
endif()
list(LENGTH expected_entries expected_count)
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self "${WORK}/out.pak"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0 OR NOT out MATCHES "(^|\n)${expected_count} entries, 0 checksum failures")
    message(FATAL_ERROR "verify_pak --self rejected a fresh v2 pak (${rc}): ${out}${err}")
endif()
foreach(entry IN LISTS expected_entries)
    string(FIND "${out}" "OK: '${entry}' (" entry_pos)
    if(entry_pos EQUAL -1)
        message(FATAL_ERROR "verify_pak --self did not check '${entry}': ${out}${err}")
    endif()
endforeach()

# Explicit inputs keep argument order, so b.lua's bytes end the archive;
# flipping the last byte corrupts exactly that entry.
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/self.pak"
                        "${WORK}/src/a.txt" "${WORK}/src/sub/b.lua"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "packer failed on explicit inputs (${rc}): ${out}${err}")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${FIXTURE}" flip "${WORK}/self.pak" 1
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "could not flip a byte in self.pak")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self "${WORK}/self.pak"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 1)
    message(FATAL_ERROR "verify_pak --self must exit 1 on a corrupted entry, got ${rc}: ${out}${err}")
endif()
if(NOT err MATCHES "checksum mismatch for 'b\\.lua'" OR err MATCHES "'a\\.txt'"
   OR NOT out MATCHES "2 entries, 1 checksum failures")
    message(FATAL_ERROR "verify_pak --self did not name exactly the corrupted entry: ${out}${err}")
endif()
# The source-compare mode refuses the corrupted entry too.
file(MAKE_DIRECTORY "${WORK}/self-src")
file(COPY "${WORK}/src/a.txt" "${WORK}/src/sub/b.lua" DESTINATION "${WORK}/self-src")
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${WORK}/self.pak" "${WORK}/self-src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0 OR NOT err MATCHES "b\\.lua")
    message(FATAL_ERROR "verify_pak accepted a corrupted v2 entry (${rc}): ${out}${err}")
endif()

# One byte cut off the end: b.lua's data now runs past EOF, so the mount drops
# that entry. --self must not pass just because every remaining entry checks.
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/cut.pak"
                        "${WORK}/src/a.txt" "${WORK}/src/sub/b.lua"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "packer failed on explicit inputs (${rc}): ${out}${err}")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${FIXTURE}" truncate "${WORK}/cut.pak" 1
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "could not truncate cut.pak")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self "${WORK}/cut.pak"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 1)
    message(FATAL_ERROR "verify_pak --self must exit 1 on a truncated pak, got ${rc}: ${out}${err}")
endif()
if(NOT "${out}${err}" MATCHES "(^|\n)1 entries rejected at mount")
    message(FATAL_ERROR "verify_pak --self did not report the rejected entry: ${out}${err}")
endif()

# A v1 pak has nothing to check: exit 2, still readable in source-compare mode.
execute_process(COMMAND ${TOOL_RUNNER} "${FIXTURE}" write-v1 "${WORK}/v1.pak" a.txt alpha
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "could not write the v1 fixture pak")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self "${WORK}/v1.pak"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 2 OR NOT "${out}${err}" MATCHES "no checksums \\(v1\\)")
    message(FATAL_ERROR "verify_pak --self must exit 2 with 'no checksums (v1)', got ${rc}: ${out}${err}")
endif()
file(MAKE_DIRECTORY "${WORK}/v1-src")
file(COPY "${WORK}/src/a.txt" DESTINATION "${WORK}/v1-src")
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${WORK}/v1.pak" "${WORK}/v1-src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "verify_pak rejected a v1 pak in source-compare mode (${rc}): ${out}${err}")
endif()

# --self fails closed on a missing or unmountable pak and on bad usage.
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self "${WORK}/no-such.pak"
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(NOT rc EQUAL 1)
    message(FATAL_ERROR "verify_pak --self on a missing pak must exit 1, got ${rc}")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(rc EQUAL 0 OR rc EQUAL 2)
    message(FATAL_ERROR "verify_pak --self without a pak must be a usage error, got ${rc}")
endif()
message(STATUS "pak v2 checksums and verify_pak --self contract: RUN")

# Directory recursion skips every dot-prefixed file and directory subtree, but
# an explicitly named hidden file remains an input and its basename is the pak name.
file(MAKE_DIRECTORY "${WORK}/explicit-hidden")
file(WRITE "${WORK}/explicit-hidden/.hidden-file" "explicit hidden")
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/explicit-hidden.pak"
                        "${WORK}/explicit-hidden/.hidden-file"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0 OR NOT out MATCHES "Packed 1 files")
    message(FATAL_ERROR "packer refused an explicit hidden file (${rc}): ${out}${err}")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${WORK}/explicit-hidden.pak"
                        "${WORK}/explicit-hidden"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0 OR NOT out MATCHES "(^|\n)1 pak entries")
    message(FATAL_ERROR
        "explicit hidden file did not roundtrip under its basename (${rc}): ${out}${err}")
endif()

# The initial verify source path is checked before any OS scan. An overlong
# argument must fail because it was rejected as a path, not accidentally fail
# later because a truncated directory happened not to open.
string(REPEAT "v" 1100 verify_long_component)
set(verify_long_source "${WORK}/${verify_long_component}")
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${WORK}/explicit-hidden.pak"
                        "${verify_long_source}"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "verify_pak accepted an overlong initial source path: ${out}${err}")
endif()
string(FIND "${err}" "FAIL: path too long under '${verify_long_source}'"
       initial_path_error_pos)
if(initial_path_error_pos EQUAL -1)
    message(FATAL_ERROR
        "verify_pak did not report the initial walker PATH failure with full source context: ${out}${err}")
endif()
message(STATUS "verify initial source-path truncation is fail-closed: RUN")

# A source file removed after packing leaves an orphan entry in the pak.
file(REMOVE "${WORK}/src/sub/b.lua")
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${WORK}/out.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "verify_pak accepted a pak with an entry missing on disk")
endif()
if(NOT err MATCHES "sub/b.lua")
    message(FATAL_ERROR "verify_pak did not name the orphan entry: ${err}")
endif()
list(FIND expected_entries "dir_link/b.lua" dir_link_index)
if(NOT dir_link_index EQUAL -1 AND NOT err MATCHES "dir_link/b.lua")
    message(FATAL_ERROR "verify_pak did not name the followed directory-link orphan: ${err}")
endif()

# A changed source file is a byte mismatch.
file(WRITE "${WORK}/src/sub/b.lua" "return 3")
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" "${WORK}/out.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "verify_pak accepted changed content")
endif()
# Two inputs with the same pak name would produce duplicate entries; packer
# must refuse and leave no output behind.
file(MAKE_DIRECTORY "${WORK}/dupA" "${WORK}/dupB")
file(WRITE "${WORK}/dupA/same.txt" "A")
file(WRITE "${WORK}/dupB/same.txt" "B")
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/dup.pak" "${WORK}/dupA/same.txt"
                        "${WORK}/dupB/same.txt"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "packer accepted duplicate pak names: ${out}")
endif()
if(EXISTS "${WORK}/dup.pak")
    message(FATAL_ERROR "packer left an output file after refusing")
endif()

# More files than a pak can hold must fail, not silently drop the excess.
file(MAKE_DIRECTORY "${WORK}/many")
foreach(i RANGE 0 4096)
    file(WRITE "${WORK}/many/f${i}" "")
endforeach()
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/many.pak" "${WORK}/many"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "packer silently truncated 4097 files: ${out}")
endif()
if(EXISTS "${WORK}/many.pak")
    message(FATAL_ERROR "packer left an output file after refusing")
endif()

# An existing pak is replaced only by a complete new one.
file(WRITE "${WORK}/keep.pak" "OLD")
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/keep.pak" "${WORK}/many"
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(rc EQUAL 0)
    message(FATAL_ERROR "packer replaced an existing pak after a 4097-file scan failure")
endif()
file(READ "${WORK}/keep.pak" kept)
if(NOT kept STREQUAL "OLD")
    message(FATAL_ERROR "a failed pack clobbered the existing output")
endif()
assert_no_tmp("${WORK}/keep.pak")

if(TARGET_POSIX)
    # Keep each component valid while making the absolute input path exceed
    # packer's 259-byte contract. The pre-existing output must survive intact.
    string(REPEAT "d" 180 long_component_a)
    string(REPEAT "e" 100 long_component_b)
    set(long_dir "${WORK}/long/${long_component_a}/${long_component_b}")
    set(long_input "${long_dir}/input.bin")
    file(MAKE_DIRECTORY "${long_dir}")
    file(WRITE "${long_input}" "long path input")
    string(LENGTH "${long_input}" long_input_length)
    if(long_input_length LESS 261 OR NOT EXISTS "${long_input}")
        message(FATAL_ERROR "invalid long-path fixture (${long_input_length} bytes)")
    endif()
    file(WRITE "${WORK}/long.pak" "OLD")
    execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/long.pak" "${long_input}"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(rc EQUAL 0)
        message(FATAL_ERROR "packer accepted an absolute input path over 260 bytes: ${out}")
    endif()
    file(READ "${WORK}/long.pak" kept)
    if(NOT kept STREQUAL "OLD")
        message(FATAL_ERROR "a long-path failure clobbered the existing output")
    endif()
    assert_no_tmp("${WORK}/long.pak")
    message(STATUS "POSIX over-260-byte absolute input path contract: RUN (${long_input_length} bytes)")
else()
    message(STATUS "POSIX over-260-byte absolute input path contract: NOT RUN")
endif()

# --list FILE keeps only the listed pak names, in list order (the
# vfs_access_list format: header, "<opens> <size> <dir|pak> <path>" rows,
# '#' comments). A listed name with no input, an unsafe name or a malformed
# row aborts and leaves the old target untouched.
file(WRITE "${WORK}/access.txt"
    "break-vfs-access 1\n"
    "# first-open order\n"
    "3 8 dir sub/b.lua\n"
    "1 5 pak a.txt\n")
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" --list "${WORK}/access.txt"
                        "${WORK}/listed.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "packer --list failed (${rc}): ${out}${err}")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${VERIFY}" --self "${WORK}/listed.pak"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0 OR NOT out MATCHES "(^|\n)2 entries, 0 checksum failures")
    message(FATAL_ERROR "packer --list did not write exactly the 2 listed entries (${rc}): ${out}${err}")
endif()
string(FIND "${out}" "OK: 'sub/b.lua' (" listed_b)
string(FIND "${out}" "OK: 'a.txt' (" listed_a)
if(listed_b EQUAL -1 OR listed_a EQUAL -1 OR NOT listed_b LESS listed_a)
    message(FATAL_ERROR "packer --list did not keep list order (b.lua then a.txt): ${out}")
endif()
assert_no_tmp("${WORK}/listed.pak")
file(READ "${WORK}/listed.pak" listed_before HEX)
foreach(bad_case
        "missing|break-vfs-access 1\n1 1 dir not/there.txt\n|not/there.txt"
        "unsafe|break-vfs-access 1\n1 1 dir ../a.txt\n|unsafe"
        "absolute|break-vfs-access 1\n1 1 dir /etc/passwd\n|unsafe"
        "malformed|break-vfs-access 1\njust-a-path\n|line 2"
        "bad_opens|break-vfs-access 1\nx 1 dir a.txt\n|line 2"
        "bad_size|break-vfs-access 1\n1 1x dir a.txt\n|line 2"
        "bad_source|break-vfs-access 1\n1 1 file a.txt\n|line 2"
        "header|a.txt\n|header"
        "duplicate|break-vfs-access 1\n1 1 dir a.txt\n2 2 dir a.txt\n|duplicate")
    string(REPLACE "|" ";" bad_parts "${bad_case}")
    list(GET bad_parts 0 bad_name)
    list(GET bad_parts 1 bad_text)
    list(GET bad_parts 2 bad_message)
    string(REPLACE "\\n" "\n" bad_text "${bad_text}")
    file(WRITE "${WORK}/bad_${bad_name}.txt" "${bad_text}")
    execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" --list "${WORK}/bad_${bad_name}.txt"
                            "${WORK}/listed.pak" "${WORK}/src"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(rc EQUAL 0)
        message(FATAL_ERROR "packer --list accepted the ${bad_name} list: ${out}${err}")
    endif()
    if(NOT err MATCHES "${bad_message}")
        message(FATAL_ERROR "packer --list ${bad_name}: stderr lacks '${bad_message}': ${err}")
    endif()
    file(READ "${WORK}/listed.pak" listed_after HEX)
    if(NOT listed_after STREQUAL listed_before)
        message(FATAL_ERROR "packer --list ${bad_name} changed the old target")
    endif()
    assert_no_tmp("${WORK}/listed.pak")
endforeach()
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" --list
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "packer accepted --list without a file")
endif()
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" --list "${WORK}/no-such-list.txt"
                        "${WORK}/listed.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0 OR NOT err MATCHES "cannot read")
    message(FATAL_ERROR "packer --list with a missing list (${rc}): ${err}")
endif()
message(STATUS "packer --list contracts: RUN")

# rename/replace over an existing directory must fail without changing its
# contents, and the completed temporary pak must still be removed.
file(MAKE_DIRECTORY "${WORK}/replace.pak")
file(WRITE "${WORK}/replace.pak/sentinel.txt" "DIRECTORY OLD")
execute_process(COMMAND ${TOOL_RUNNER} "${PACKER}" "${WORK}/replace.pak"
                        "${WORK}/src/a.txt"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "packer replaced an existing directory: ${out}")
endif()
if(NOT IS_DIRECTORY "${WORK}/replace.pak")
    message(FATAL_ERROR "a failed replacement removed the output directory")
endif()
file(READ "${WORK}/replace.pak/sentinel.txt" kept)
if(NOT kept STREQUAL "DIRECTORY OLD")
    message(FATAL_ERROR "a failed replacement changed the output directory contents")
endif()
file(GLOB replace_children RELATIVE "${WORK}/replace.pak" "${WORK}/replace.pak/*")
if(NOT replace_children STREQUAL "sentinel.txt")
    message(FATAL_ERROR "output directory entries changed: ${replace_children}")
endif()
assert_no_tmp("${WORK}/replace.pak")
file(REMOVE_RECURSE "${WORK}")
