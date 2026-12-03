#ifndef FUZZ_CORE_APP_CHECKPOINT_MUTATOR_H
#define FUZZ_CORE_APP_CHECKPOINT_MUTATOR_H

#include <stddef.h>
#include <stdint.h>

size_t core_app_checkpoint_mutate(uint8_t *data, size_t size,
                                  size_t max_size, unsigned int seed);

#endif
