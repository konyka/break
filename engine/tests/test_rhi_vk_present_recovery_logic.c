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

TEST(screen_layout_accepts_only_8bit_rgba_bgra) {
    ASSERT_EQ(rhi_vk_screen_pixel_layout(44u), RHI_VK_SCREEN_PIXELS_BGRA);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(50u), RHI_VK_SCREEN_PIXELS_BGRA);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(37u), RHI_VK_SCREEN_PIXELS_RGBA);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(43u), RHI_VK_SCREEN_PIXELS_RGBA);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(0u), RHI_VK_SCREEN_PIXELS_UNSUPPORTED);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(64u), RHI_VK_SCREEN_PIXELS_UNSUPPORTED);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(97u), RHI_VK_SCREEN_PIXELS_UNSUPPORTED);
    ASSERT_EQ(rhi_vk_screen_pixel_layout(38u), RHI_VK_SCREEN_PIXELS_UNSUPPORTED);
}

TEST(screen_convert_copies_bgra_and_swizzles_rgba) {
    const u8 src[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    u8 out[8] = { 0 };
    ASSERT_TRUE(rhi_vk_screen_convert_pixels(RHI_VK_SCREEN_PIXELS_BGRA, src, out, 2u));
    for (u32 i = 0; i < 8u; i++) ASSERT_EQ(out[i], src[i]);
    ASSERT_TRUE(rhi_vk_screen_convert_pixels(RHI_VK_SCREEN_PIXELS_RGBA, src, out, 2u));
    ASSERT_EQ(out[0], 3);
    ASSERT_EQ(out[1], 2);
    ASSERT_EQ(out[2], 1);
    ASSERT_EQ(out[3], 4);
    ASSERT_EQ(out[4], 7);
    ASSERT_EQ(out[5], 6);
    ASSERT_EQ(out[6], 5);
    ASSERT_EQ(out[7], 8);
}

TEST(screen_convert_rejects_unsupported_and_null) {
    const u8 src[4] = { 1, 2, 3, 4 };
    u8 out[4] = { 9, 9, 9, 9 };
    ASSERT_FALSE(rhi_vk_screen_convert_pixels(RHI_VK_SCREEN_PIXELS_UNSUPPORTED, src, out, 1u));
    ASSERT_EQ(out[0], 9);
    ASSERT_FALSE(rhi_vk_screen_convert_pixels(RHI_VK_SCREEN_PIXELS_BGRA, NULL, out, 1u));
    ASSERT_FALSE(rhi_vk_screen_convert_pixels(RHI_VK_SCREEN_PIXELS_BGRA, src, NULL, 1u));
}

TEST(present_waits_on_readback_semaphore_only_after_submission) {
    ASSERT_EQ(rhi_vk_present_wait_source(false, false), RHI_VK_PRESENT_WAIT_RENDER);
    ASSERT_EQ(rhi_vk_present_wait_source(true, false), RHI_VK_PRESENT_WAIT_RENDER);
    ASSERT_EQ(rhi_vk_present_wait_source(true, true), RHI_VK_PRESENT_WAIT_READBACK);
    ASSERT_EQ(rhi_vk_present_wait_source(false, true), RHI_VK_PRESENT_WAIT_RENDER);
}

TEST(present_wait_index_uses_the_presented_image) {
    ASSERT_EQ(rhi_vk_present_wait_index(0u, 3u), 0u);
    ASSERT_EQ(rhi_vk_present_wait_index(2u, 3u), 2u);
    ASSERT_EQ(rhi_vk_present_wait_index(3u, 3u), UINT32_MAX);
    ASSERT_EQ(rhi_vk_present_wait_index(0u, 0u), UINT32_MAX);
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
    RUN_TEST(screen_layout_accepts_only_8bit_rgba_bgra);
    RUN_TEST(screen_convert_copies_bgra_and_swizzles_rgba);
    RUN_TEST(screen_convert_rejects_unsupported_and_null);
    RUN_TEST(present_waits_on_readback_semaphore_only_after_submission);
    RUN_TEST(present_wait_index_uses_the_presented_image);
TEST_MAIN_END()
