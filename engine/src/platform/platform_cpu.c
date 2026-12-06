/* platform_cpu — logical CPU thread count and installed physical memory.
 * Shared by the task scheduler (worker count) and the hardware spec preset
 * (renderer/spec_preset). */

#if defined(__APPLE__)
/* The engine pins _POSIX_C_SOURCE, which hides sysconf(_SC_NPROCESSORS_ONLN)
 * and sysctlbyname on Darwin; _DARWIN_C_SOURCE restores them. */
#define _DARWIN_C_SOURCE 1
#endif

#include <platform/platform_cpu.h>
#include <stdint.h>

#if defined(_WIN32)
    #include <windows.h>
#else
    #include <unistd.h>
    #if defined(__APPLE__)
        #include <sys/types.h>
        #include <sys/sysctl.h>
    #endif
#endif

#if defined(_WIN32)

u32 platform_cpu_thread_count(void) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors > 0 ? (u32)si.dwNumberOfProcessors : 1u;
}

u64 platform_system_memory_bytes(void) {
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status)) return 0u;
    return (u64)status.ullTotalPhys;
}

#else /* POSIX */

u32 platform_cpu_thread_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 0) return 1u;
    if ((unsigned long)n > (unsigned long)UINT32_MAX) return UINT32_MAX;
    return (u32)n;
}

u64 platform_system_memory_bytes(void) {
#if defined(__APPLE__)
    uint64_t bytes = 0u;
    size_t len = sizeof(bytes);
    if (sysctlbyname("hw.memsize", &bytes, &len, NULL, 0) != 0 || len != sizeof(bytes))
        return 0u;
    return (u64)bytes;
#elif defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
    long pages = sysconf(_SC_PHYS_PAGES);
    long page_size = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || page_size <= 0) return 0u;
    if ((u64)pages > UINT64_MAX / (u64)page_size) return UINT64_MAX;
    return (u64)pages * (u64)page_size;
#else
    return 0u;
#endif
}

#endif
