#pragma once
/* platform_memory — process memory sampling (design:
 * docs/superpowers/specs/2026-12-06-memory-stats-design.md).
 *
 *   Linux:   /proc/self/status VmRSS / VmHWM / VmSize, read into a fixed
 *            4 KiB stack buffer (no allocation).
 *   Windows: K32GetProcessMemoryInfo (kernel32, no psapi link) with
 *            PROCESS_MEMORY_COUNTERS_EX: WorkingSetSize / PeakWorkingSetSize
 *            / PrivateUsage.
 *   macOS:   task_info(MACH_TASK_BASIC_INFO): resident_size /
 *            resident_size_max / virtual_size.
 *   Other platforms (QNX, ...): platform_memory_query returns false.
 *
 * Thread-safe, callable from any thread, never logs. */

#include <core/types.h>

typedef struct PlatformMemoryInfo {
    u64 resident_bytes;      /* current RSS / working set */
    u64 peak_resident_bytes; /* max RSS / peak working set; 0 if unknown */
    u64 virtual_bytes;       /* VmSize / private bytes; 0 if unknown */
} PlatformMemoryInfo;

/* Fills *out and returns true when the current resident size is known.
 * Returns false (and zeroes *out when out is not NULL) when out is NULL, the
 * platform has no backend, or the OS query fails. */
bool platform_memory_query(PlatformMemoryInfo *out);

/* Writes "512 B", "12.3 KiB", "45.6 MiB", "1.2 GiB", ... (1024-based, one
 * decimal from KiB up, rounded to nearest; a value that rounds to 1024.0 of
 * a unit is shown as 1.0 of the next). Returns false, writing nothing, when
 * out is NULL or the text plus NUL does not fit in capacity. */
bool platform_memory_format_bytes(u64 bytes, char *out, usize capacity);

#ifdef BREAK_PLATFORM_MEMORY_TESTING
/* The Linux /proc/self/status parser, exposed on every host for tests.
 * Reads "VmRSS:", "VmHWM:" and "VmSize:" lines at line starts, each
 * "<key>:<blanks><decimal><blanks>kB" up to the end of the line (a '\r'
 * before '\n' and a missing final newline are accepted). A malformed or
 * overflowing (more than UINT64_MAX bytes) VmHWM/VmSize reads as 0; a
 * missing or malformed VmRSS makes the call return false with *out zeroed.
 * NULL text or out returns false. */
bool platform_memory_parse_proc_status(const char *text, PlatformMemoryInfo *out);
#endif
