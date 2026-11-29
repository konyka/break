# Source-level Win32 lock contract only. This is not a Windows build or runtime test.
foreach(var LOCK_SOURCE CORE_SOURCE KEYGEN_SOURCE)
    if(NOT DEFINED ${var} OR NOT EXISTS "${${var}}")
        message(FATAL_ERROR "${var} is required and must name an existing source file")
    endif()
endforeach()
file(READ "${LOCK_SOURCE}" lock_source)
file(READ "${CORE_SOURCE}" core_source)
file(READ "${KEYGEN_SOURCE}" keygen_source)
foreach(token
        "_get_osfhandle"
        "LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK, 0u, MAXDWORD, MAXDWORD"
        "UnlockFileEx(handle, 0u, MAXDWORD, MAXDWORD"
        "overlapped")
    string(FIND "${lock_source}" "${token}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "shared Win32 lock lacks required protocol token: ${token}")
    endif()
endforeach()
foreach(token break_keyring_lock_acquire break_keyring_lock_release)
    string(FIND "${core_source}" "${token}" core_found)
    string(FIND "${keygen_source}" "${token}" keygen_found)
    if(core_found EQUAL -1 OR keygen_found EQUAL -1)
        message(FATAL_ERROR "core_app and break_keygen must both call ${token}")
    endif()
endforeach()
message(STATUS "Win32 keyring lock source contract passed (not a Windows build or runtime test)")
