#pragma once
#include <core/types.h>

#ifdef ANIMATION_TESTING
void anim_queue_test_reset(void);
void anim_queue_test_fail_next_realloc(void);
usize anim_queue_test_realloc_calls(void);
#endif
