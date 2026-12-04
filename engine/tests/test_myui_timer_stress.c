#include "test_framework.h"

#include <inttypes.h>
#include <time.h>

#include "mypal/my_timer.h"

#define PENDING_STRESS_TIMER_COUNT 10000u
#define PENDING_STRESS_SAMPLE_COUNT 7u

static uint64_t g_timer_now;

static uint64_t timer_test_now(void* context) {
  (void)context;
  return g_timer_now;
}

typedef struct pending_stress_test_t {
  my_timer_manager_t* manager;
  size_t created_count;
  size_t callback_count;
  bool add_failed;
} pending_stress_test_t;

static my_ret_t pending_stress_callback(void* context) {
  pending_stress_test_t* state = (pending_stress_test_t*)context;
  state->callback_count++;
  return MY_RET_FAIL;
}

static my_ret_t pending_stress_producer(void* context) {
  pending_stress_test_t* state = (pending_stress_test_t*)context;
  size_t i;
  for (i = 0u; i < PENDING_STRESS_TIMER_COUNT; ++i) {
    if (my_timer_add(state->manager, pending_stress_callback, state, 1u) == 0u) {
      state->add_failed = true;
    } else {
      state->created_count++;
    }
  }
  return MY_RET_FAIL;
}

static uint64_t elapsed_microseconds(struct timespec start,
                                     struct timespec end) {
  int64_t elapsed = (int64_t)(end.tv_sec - start.tv_sec) * INT64_C(1000000) +
                    (int64_t)(end.tv_nsec - start.tv_nsec) / INT64_C(1000);
  return elapsed > 0 ? (uint64_t)elapsed : 0u;
}

static bool run_pending_stress_sample(uint64_t* elapsed_us) {
  pending_stress_test_t state = {0};
  my_timer_manager_t* manager;
  struct timespec start;
  struct timespec end;
  uint32_t first_fire_count;
  uint32_t pending_fire_count;
  bool complete;

  g_timer_now = 100u;
  manager = my_timer_manager_create(NULL, timer_test_now, NULL);
  if (manager == NULL) return false;
  state.manager = manager;
  if (my_timer_add(manager, pending_stress_producer, &state, 10u) == 0u) {
    my_timer_manager_destroy(manager);
    return false;
  }

  g_timer_now = 110u;
  if (timespec_get(&start, TIME_UTC) != TIME_UTC) {
    my_timer_manager_destroy(manager);
    return false;
  }
  first_fire_count = my_timer_manager_fire(manager);
  if (timespec_get(&end, TIME_UTC) != TIME_UTC) {
    my_timer_manager_destroy(manager);
    return false;
  }
  *elapsed_us = elapsed_microseconds(start, end);

  g_timer_now = 111u;
  pending_fire_count = my_timer_manager_fire(manager);
  complete = first_fire_count == 1u && !state.add_failed &&
             state.created_count == PENDING_STRESS_TIMER_COUNT &&
             pending_fire_count == PENDING_STRESS_TIMER_COUNT &&
             state.callback_count == PENDING_STRESS_TIMER_COUNT;
  my_timer_manager_destroy(manager);
  return complete;
}

static int compare_u64(const void* left, const void* right) {
  uint64_t a = *(const uint64_t*)left;
  uint64_t b = *(const uint64_t*)right;
  return (a > b) - (a < b);
}

TEST(timer_pending_10000_complete_and_report_median)
{
  uint64_t samples[PENDING_STRESS_SAMPLE_COUNT];
  size_t i;
  for (i = 0u; i < PENDING_STRESS_SAMPLE_COUNT; ++i) {
    ASSERT_TRUE(run_pending_stress_sample(&samples[i]));
  }
  qsort(samples, PENDING_STRESS_SAMPLE_COUNT, sizeof(samples[0]), compare_u64);
  printf("\n  10k pending commit median: %" PRIu64
         " us (%u samples; completeness gate only)\n",
         samples[PENDING_STRESS_SAMPLE_COUNT / 2u],
         PENDING_STRESS_SAMPLE_COUNT);
}

TEST_MAIN_BEGIN()
RUN_TEST(timer_pending_10000_complete_and_report_median);
TEST_MAIN_END()
