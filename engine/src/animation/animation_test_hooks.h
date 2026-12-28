#pragma once
#include <core/types.h>

#ifdef ANIMATION_TESTING
void anim_queue_test_reset(void);
void anim_queue_test_fail_next_realloc(void);
void anim_queue_test_set_byte_limit(usize limit);
usize anim_queue_test_realloc_calls(void);
#endif
