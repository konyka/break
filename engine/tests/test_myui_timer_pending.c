#include "test_framework.h"

#include "myc/my_darray.h"
#include "mypal/my_timer.h"

#define PENDING_TIMER_COUNT 64u

static uint64_t g_timer_now;
static size_t pending_remove_at_calls;
static bool probe_pending_removal;

my_ret_t __real_my_darray_remove_at(my_darray_t* array, size_t index);

my_ret_t __wrap_my_darray_remove_at(my_darray_t* array, size_t index) {
  if (probe_pending_removal) pending_remove_at_calls++;
  return __real_my_darray_remove_at(array, index);
}

static uint64_t timer_test_now(void* context) {
  (void)context;
  return g_timer_now;
}

typedef struct pending_commit_test_t pending_commit_test_t;

typedef struct pending_timer_t {
  pending_commit_test_t* owner;
  uint32_t id;
  uint64_t deadline;
} pending_timer_t;

typedef struct pending_trace_entry_t {
  uint32_t id;
  uint64_t deadline;
} pending_trace_entry_t;

struct pending_commit_test_t {
  my_timer_manager_t* manager;
  pending_timer_t timers[PENDING_TIMER_COUNT];
  pending_trace_entry_t trace[PENDING_TIMER_COUNT];
  size_t created_count;
  size_t callback_count;
  bool add_failed;
};

static my_ret_t pending_record_callback(void* context) {
  pending_timer_t* timer = (pending_timer_t*)context;
  pending_commit_test_t* state = timer->owner;
  if (state->callback_count < PENDING_TIMER_COUNT) {
    state->trace[state->callback_count].id = timer->id;
    state->trace[state->callback_count].deadline = timer->deadline;
  }
  state->callback_count++;
  return MY_RET_FAIL;
}

static my_ret_t pending_producer_callback(void* context) {
  pending_commit_test_t* state = (pending_commit_test_t*)context;
  size_t i;
  for (i = 0u; i < PENDING_TIMER_COUNT; ++i) {
    uint32_t interval = i % 4u == 0u ? 2u : 1u;
    uint32_t id = my_timer_add(state->manager, pending_record_callback,
                               &state->timers[i], interval);
    if (id == 0u) {
      state->add_failed = true;
      continue;
    }
    state->timers[i].owner = state;
    state->timers[i].id = id;
    state->timers[i].deadline = g_timer_now + interval;
    state->created_count++;
  }
  return MY_RET_FAIL;
}

static bool ids_are_in_deadline_then_id_order(
    const pending_trace_entry_t* trace, size_t count) {
  size_t i;
  for (i = 1u; i < count; ++i) {
    if (trace[i - 1u].deadline > trace[i].deadline) return false;
    if (trace[i - 1u].deadline == trace[i].deadline &&
        trace[i - 1u].id > trace[i].id) {
      return false;
    }
  }
  return true;
}

TEST(timer_outer_fire_compacts_pending_without_remove_at)
{
  my_timer_manager_t* manager;
  pending_commit_test_t state = {0};
  uint32_t producer_id;
  uint32_t first_fire_count;
  uint32_t first_deadline_count;
  uint32_t second_deadline_count;
  size_t observed_remove_calls;
  size_t trace_index = 0u;
  size_t i;

  g_timer_now = 100u;
  manager = my_timer_manager_create(NULL, timer_test_now, NULL);
  ASSERT_NOT_NULL(manager);
  state.manager = manager;
  producer_id = my_timer_add(manager, pending_producer_callback, &state, 10u);
  ASSERT_TRUE(producer_id != 0u);

  g_timer_now = 110u;
  pending_remove_at_calls = 0u;
  probe_pending_removal = true;
  first_fire_count = my_timer_manager_fire(manager);
  probe_pending_removal = false;
  observed_remove_calls = pending_remove_at_calls;

  g_timer_now = 111u;
  first_deadline_count = my_timer_manager_fire(manager);
  g_timer_now = 112u;
  second_deadline_count = my_timer_manager_fire(manager);
  my_timer_manager_destroy(manager);

  ASSERT_EQ(first_fire_count, 1u);
  ASSERT_FALSE(state.add_failed);
  ASSERT_EQ(state.created_count, PENDING_TIMER_COUNT);
  ASSERT_EQ(first_deadline_count, 48u);
  ASSERT_EQ(second_deadline_count, 16u);
  ASSERT_EQ(state.callback_count, PENDING_TIMER_COUNT);
  ASSERT_TRUE(ids_are_in_deadline_then_id_order(state.trace,
                                                state.callback_count));

  for (i = 0u; i < PENDING_TIMER_COUNT; ++i) {
    if (i % 4u != 0u) {
      ASSERT_EQ(state.trace[trace_index++].id, state.timers[i].id);
    }
  }
  for (i = 0u; i < PENDING_TIMER_COUNT; ++i) {
    if (i % 4u == 0u) {
      ASSERT_EQ(state.trace[trace_index++].id, state.timers[i].id);
    }
  }
  ASSERT_EQ(trace_index, PENDING_TIMER_COUNT);
  printf("\n  pending remove_at calls during outer fire: %zu\n",
         observed_remove_calls);
  ASSERT_EQ(observed_remove_calls, 0u);
}

TEST_MAIN_BEGIN()
RUN_TEST(timer_outer_fire_compacts_pending_without_remove_at);
TEST_MAIN_END()
