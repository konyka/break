#include "test_framework.h"
#include "rhi/rhi.h"
#include "rhi/rhi_vk_present_recovery.h"

/* Pure present-outcome logic for the Vulkan backend (QNX P8 recovery):
 * classification of vkQueuePresentKHR, severity merge with the Screen post
 * outcome, and readback wait status. VkResult values are pinned by the
 * _Static_assert group in rhi_vk.c. */

TEST(present_classify_maps_vk_results) {
    ASSERT_EQ(rhi_vk_present_classify(0), RHI_RESULT_OK);
    ASSERT_EQ(rhi_vk_present_classify(-4), RHI_RESULT_DEVICE_LOST);
    ASSERT_EQ(rhi_vk_present_classify(-1000001004), RHI_RESULT_OUT_OF_DATE);
    ASSERT_EQ(rhi_vk_present_classify(1000001003), RHI_RESULT_OUT_OF_DATE);
    ASSERT_EQ(rhi_vk_present_classify(-1), RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_present_classify(-1000000000), RHI_RESULT_ERROR);
}

TEST(present_needs_recreate_only_for_out_of_date_and_suboptimal) {
    ASSERT_TRUE(rhi_vk_present_needs_recreate(-1000001004));
    ASSERT_TRUE(rhi_vk_present_needs_recreate(1000001003));
    ASSERT_FALSE(rhi_vk_present_needs_recreate(0));
    ASSERT_FALSE(rhi_vk_present_needs_recreate(-4));
    ASSERT_FALSE(rhi_vk_present_needs_recreate(-1));
}

TEST(merge_keeps_error_over_out_of_date) {
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_OUT_OF_DATE, RHI_RESULT_ERROR),
              RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_ERROR, RHI_RESULT_OUT_OF_DATE),
              RHI_RESULT_ERROR);
}

TEST(merge_device_lost_outranks_everything) {
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_DEVICE_LOST, RHI_RESULT_ERROR),
              RHI_RESULT_DEVICE_LOST);
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_OUT_OF_DATE, RHI_RESULT_DEVICE_LOST),
              RHI_RESULT_DEVICE_LOST);
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_UNAVAILABLE, RHI_RESULT_DEVICE_LOST),
              RHI_RESULT_DEVICE_LOST);
}

TEST(merge_recreate_failure_replaces_out_of_date) {
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_OUT_OF_DATE, RHI_RESULT_UNAVAILABLE),
              RHI_RESULT_UNAVAILABLE);
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_ERROR, RHI_RESULT_UNAVAILABLE),
              RHI_RESULT_UNAVAILABLE);
}

TEST(merge_ok_is_identity) {
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_OK, RHI_RESULT_OK), RHI_RESULT_OK);
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_OK, RHI_RESULT_OUT_OF_DATE),
              RHI_RESULT_OUT_OF_DATE);
    ASSERT_EQ(rhi_vk_present_merge(RHI_RESULT_SYNC_FAILED, RHI_RESULT_OK),
              RHI_RESULT_SYNC_FAILED);
}

TEST(readback_wait_status_maps_timeout_and_device_lost) {
    ASSERT_EQ(rhi_vk_screen_readback_status(0), RHI_VK_SCREEN_READBACK_OK);
    ASSERT_EQ(rhi_vk_screen_readback_status(2), RHI_VK_SCREEN_READBACK_TIMEOUT);
    ASSERT_EQ(rhi_vk_screen_readback_status(-4), RHI_VK_SCREEN_READBACK_DEVICE_LOST);
    ASSERT_EQ(rhi_vk_screen_readback_status(-1), RHI_VK_SCREEN_READBACK_FAILED);
    ASSERT_EQ(rhi_vk_screen_readback_status(-2), RHI_VK_SCREEN_READBACK_FAILED);
}

TEST(readback_status_maps_to_post_result) {
    ASSERT_EQ(rhi_vk_screen_readback_result(RHI_VK_SCREEN_READBACK_OK), RHI_RESULT_OK);
    ASSERT_EQ(rhi_vk_screen_readback_result(RHI_VK_SCREEN_READBACK_TIMEOUT),
              RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_readback_result(RHI_VK_SCREEN_READBACK_FAILED),
              RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_readback_result(RHI_VK_SCREEN_READBACK_DEVICE_LOST),
              RHI_RESULT_DEVICE_LOST);
}

TEST_MAIN_BEGIN()
    RUN_TEST(present_classify_maps_vk_results);
    RUN_TEST(present_needs_recreate_only_for_out_of_date_and_suboptimal);
    RUN_TEST(merge_keeps_error_over_out_of_date);
    RUN_TEST(merge_device_lost_outranks_everything);
    RUN_TEST(merge_recreate_failure_replaces_out_of_date);
    RUN_TEST(merge_ok_is_identity);
    RUN_TEST(readback_wait_status_maps_timeout_and_device_lost);
    RUN_TEST(readback_status_maps_to_post_result);
TEST_MAIN_END()
