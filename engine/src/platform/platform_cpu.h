#pragma once
#include <core/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Online logical CPU threads; never 0 (falls back to 1 when the OS query
 * fails). */
u32 platform_cpu_thread_count(void);

/* Installed physical memory in bytes; 0 when unknown or unsupported. */
u64 platform_system_memory_bytes(void);

#ifdef __cplusplus
}
#endif
