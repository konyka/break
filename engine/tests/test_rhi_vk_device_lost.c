/* Real-device Vulkan failure propagation, bounded teardown, and retry seams.
 * Return 77 only when no native window/device can be created. */
#include "engine.h"
#include "rhi/rhi.h"
#include "rhi/rhi_native_vulkan.h"
#include "platform/platform.h"
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    Platform *platform;
    RHIDevice *device;
} Fixture;

typedef struct {
    u64 mip;
    u64 one_shots;
    u64 retire_fallback;
} PendingCounts;

static void expect_true(int condition, const char *message, int *failures) {
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        ++*failures;
    }
}

static RHIVkTestCounts test_counts(void) {
    RHIVkTestCounts counts;
    rhi_vk_test_counts(&counts);
    return counts;
}

static PendingCounts pending_counts(void) {
    PendingCounts counts;
    rhi_vk_test_pending_counts(&counts.mip, &counts.one_shots,
                               &counts.retire_fallback);
    return counts;
}

static void reset_result_hooks(void) {
    rhi_vk_set_present_result_for_test(VK_SUCCESS);
    rhi_vk_set_acquire_result_for_test(VK_SUCCESS);
    rhi_vk_set_end_command_buffer_result_for_test(VK_SUCCESS);
    rhi_vk_set_device_wait_result_for_test(VK_SUCCESS);
    rhi_vk_set_fence_wait_result_for_test(VK_SUCCESS);
    rhi_vk_set_queue_wait_result_for_test(VK_SUCCESS);
    rhi_vk_set_queue_submit_result_for_test(VK_SUCCESS);
    rhi_vk_set_retire_alloc_failure_for_test(false);
    rhi_vk_set_retire_node_alloc_failure_after_for_test(UINT32_MAX);
    rhi_vk_test_destroy_order_reset();
}

static int fixture_create(Fixture *fixture, const char *title) {
    PlatformConfig cfg = { 64u, 64u, title, NULL, NULL, false, false, false, 0.0f };
    u32 w = 0u, h = 0u;
    memset(fixture, 0, sizeof(*fixture));
    reset_result_hooks();
    fixture->platform = platform_create(&cfg);
    if (fixture->platform == NULL) return 77;
    platform_get_drawable_size(fixture->platform, &w, &h);
    fixture->device = rhi_device_create(
        RHI_BACKEND_VULKAN, platform_surface_native(fixture->platform),
        platform_display_native(fixture->platform), w, h);
    if (fixture->device == NULL) {
        platform_destroy(fixture->platform);
        fixture->platform = NULL;
        return 77;
    }
    return 0;
}

static void expect_zero_live_resources(int *failures) {
    u64 buffers = 0u, memories = 0u;
    rhi_vk_test_resource_counts(&buffers, &memories);
    expect_true(buffers == 0u && memories == 0u,
                "device destroy leaked buffer or memory objects", failures);
}

static void fixture_destroy(Fixture *fixture) {
    if (fixture->device != NULL) {
        rhi_device_destroy(fixture->device);
        fixture->device = NULL;
    }
    if (fixture->platform != NULL) {
        platform_destroy(fixture->platform);
        fixture->platform = NULL;
    }
    reset_result_hooks();
}

static RHIResult fixture_destroy_ex(Fixture *fixture) {
    if (fixture->device == NULL) return RHI_RESULT_INVALID_ARGUMENT;
    RHIResult result = rhi_device_destroy_ex(fixture->device);
    if (result == RHI_RESULT_OK) {
        fixture->device = NULL;
        platform_destroy(fixture->platform);
        fixture->platform = NULL;
    }
    reset_result_hooks();
    return result;
}

static void expect_lost(RHIDevice *device, const char *site, int *failures) {
    char message[160];
    snprintf(message, sizeof(message), "%s DEVICE_LOST was not latched", site);
    expect_true(rhi_device_lost(device), message, failures);
    snprintf(message, sizeof(message), "%s left public device status READY", site);
    expect_true(rhi_device_get_status(device) == RHI_DEVICE_STATUS_LOST,
                message, failures);
}

static void expect_no_new_waits(RHIVkTestCounts before, RHIVkTestCounts after,
                                const char *site, int *failures) {
    if (before.device_idle != after.device_idle ||
        before.fence_wait != after.fence_wait ||
        before.command_reset != after.command_reset) {
        fprintf(stderr,
                "%s: idle %llu -> %llu, fences %llu -> %llu, resets %llu -> %llu\n",
                site,
                (unsigned long long)before.device_idle,
                (unsigned long long)after.device_idle,
                (unsigned long long)before.fence_wait,
                (unsigned long long)after.fence_wait,
                (unsigned long long)before.command_reset,
                (unsigned long long)after.command_reset);
        ++*failures;
    }
}

static void expect_lost_followups(RHIDevice *device, const char *site,
                                  int *failures) {
    RHIVkTestCounts before = test_counts();
    RHIVkTestCounts after;
    RHICmdBuffer *cmd;
    RHIResult begin_result = RHI_RESULT_ERROR;
    expect_true(!rhi_device_idle(device), "lost device idle returned success",
                failures);
    cmd = rhi_frame_begin_ex(device, &begin_result);
    expect_true(cmd == NULL && begin_result == RHI_RESULT_DEVICE_LOST,
                "begin after loss was not sticky DEVICE_LOST", failures);
    expect_true(rhi_frame_end_ex(device) == RHI_RESULT_DEVICE_LOST,
                "end after loss was not sticky DEVICE_LOST", failures);
    expect_true(rhi_present_ex(device) == RHI_RESULT_DEVICE_LOST,
                "present after loss was not sticky DEVICE_LOST", failures);
    after = test_counts();
    expect_no_new_waits(before, after, site, failures);
    expect_true(after.queue_present == before.queue_present &&
                after.queue_submit == before.queue_submit &&
                after.acquire == before.acquire &&
                after.end_command_buffer == before.end_command_buffer,
                "lost followups reached acquire/end/submit/present", failures);
    expect_lost(device, site, failures);
}

static int drain_native_device(RHIDevice *device, int *failures) {
    RHINativeDevice native;
    if (!rhi_device_get_native_device(device, &native)) {
        expect_true(0, "native Vulkan device was unavailable", failures);
        return 0;
    }
    VkResult drain = vkDeviceWaitIdle((VkDevice)native.device);
    expect_true(drain == VK_SUCCESS, "test GPU drain failed", failures);
    return drain == VK_SUCCESS;
}

static RHICmdBuffer *begin_frame(RHIDevice *device, int *failures) {
    RHIResult result = RHI_RESULT_ERROR;
    RHICmdBuffer *cmd = rhi_frame_begin_ex(device, &result);
    expect_true(cmd != NULL && result == RHI_RESULT_OK,
                "baseline frame begin failed", failures);
    return cmd;
}

static int end_frame(RHIDevice *device, int *failures) {
    RHIResult result = rhi_frame_end_ex(device);
    expect_true(result == RHI_RESULT_OK, "baseline frame end failed", failures);
    return result == RHI_RESULT_OK;
}

static int case_present(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-present-device-lost");
    if (created != 0) return created;
    RHIDevice *device = fixture.device;
    RHIVkTestCounts before = test_counts();
    RHIVkTestCounts after;
    expect_true(rhi_device_idle(device), "baseline device idle failed", &failures);
    after = test_counts();
    expect_true(after.device_idle == before.device_idle + 1u,
                "baseline device idle did not reach the Vulkan driver", &failures);

    RHICmdBuffer *cmd = begin_frame(device, &failures);
    if (cmd != NULL) {
        rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
        if (end_frame(device, &failures)) {
            RHIVkTestCounts present_before = test_counts();
            rhi_vk_set_present_result_for_test(VK_ERROR_DEVICE_LOST);
            RHIResult result = rhi_present_ex(device);
            rhi_vk_set_present_result_for_test(VK_SUCCESS);
            expect_true(result == RHI_RESULT_DEVICE_LOST,
                        "present DEVICE_LOST was not propagated", &failures);
            expect_lost(device, "present", &failures);
            expect_lost_followups(device, "present followups", &failures);
            after = test_counts();
            expect_true(after.queue_present == present_before.queue_present + 1u &&
                        after.queue_submit == present_before.queue_submit,
                        "repeated present issued another present or signal submission",
                        &failures);
        }
    }
    drain_native_device(device, &failures);
    before = test_counts();
    fixture_destroy(&fixture);
    after = test_counts();
    expect_no_new_waits(before, after, "present-lost destroy", &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_acquire(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-acquire-device-lost");
    if (created != 0) return created;
    RHIDevice *device = fixture.device;
    RHIResult result = RHI_RESULT_ERROR;
    rhi_vk_set_acquire_result_for_test(VK_ERROR_DEVICE_LOST);
    RHICmdBuffer *cmd = rhi_frame_begin_ex(device, &result);
    expect_true(cmd == NULL && result == RHI_RESULT_DEVICE_LOST,
                "acquire DEVICE_LOST was not propagated", &failures);
    expect_lost(device, "acquire", &failures);
    if (rhi_device_lost(device))
        expect_lost_followups(device, "acquire followups", &failures);

    /* On the broken path the acquire failure leaves a reset, unsubmitted fence.
     * Make teardown observe loss as well so RED exits instead of hanging. */
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_DEVICE_LOST);
    RHIVkTestCounts before = test_counts();
    fixture_destroy(&fixture);
    expect_no_new_waits(before, test_counts(), "acquire-lost destroy", &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_end(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-end-device-lost");
    if (created != 0) return created;
    RHIDevice *device = fixture.device;
    RHICmdBuffer *cmd = begin_frame(device, &failures);
    if (cmd != NULL) {
        rhi_vk_set_end_command_buffer_result_for_test(VK_ERROR_DEVICE_LOST);
        RHIResult result = rhi_frame_end_ex(device);
        expect_true(result == RHI_RESULT_DEVICE_LOST,
                    "end DEVICE_LOST was not propagated", &failures);
        expect_lost(device, "end", &failures);
        if (rhi_device_lost(device))
            expect_lost_followups(device, "end followups", &failures);
    }
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_DEVICE_LOST);
    RHIVkTestCounts before = test_counts();
    fixture_destroy(&fixture);
    expect_no_new_waits(before, test_counts(), "end-lost destroy", &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_destroy_device_wait(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-destroy-device-wait-lost");
    if (created != 0) return created;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_DEVICE_LOST);
    fixture_destroy(&fixture);
    RHIVkTestCounts after = test_counts();
    expect_true(after.device_idle == before.device_idle + 1u,
                "destroy did not perform its initial device wait", &failures);
    expect_true(after.fence_wait == before.fence_wait &&
                after.command_reset == before.command_reset,
                "destroy's first DEVICE_LOST did not skip fence waits/resets",
                &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_destroy_frame_wait(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-destroy-frame-wait-lost");
    if (created != 0) return created;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_DEVICE_LOST);
    fixture_destroy(&fixture);
    RHIVkTestCounts after = test_counts();
    expect_true(after.device_idle == before.device_idle + 1u,
                "frame-fence loss did not skip the later shutdown device wait",
                &failures);
    expect_true(after.fence_wait == before.fence_wait + 1u &&
                after.driver_fence_wait == before.driver_fence_wait,
                "destroy did not stop after the first injected fence loss",
                &failures);
    expect_true(after.command_reset == before.command_reset,
                "destroy reset a command buffer after fence DEVICE_LOST",
                &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_layout_submit(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-layout-submit-device-lost");
    if (created != 0) return created;
    RHIDevice *device = fixture.device;
    RHIOffscreenFBODesc desc = {
        16u, 16u, RHI_FORMAT_R8G8B8A8_UNORM, 1u
    };
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(device, &desc);
    expect_true(rhi_handle_valid(fbo.fb) && rhi_handle_valid(fbo.color_tex),
                "layout test FBO creation failed", &failures);
    RHICmdBuffer *cmd = begin_frame(device, &failures);
    if (cmd != NULL) {
        RHIVkTestCounts before = test_counts();
        rhi_vk_set_queue_submit_result_for_test(VK_ERROR_DEVICE_LOST);
        RHIResult result = rhi_frame_end_ex(device);
        RHIVkTestCounts after = test_counts();
        expect_true(result == RHI_RESULT_DEVICE_LOST,
                    "layout submit DEVICE_LOST was not propagated", &failures);
        expect_lost(device, "layout submit", &failures);
        expect_true(after.queue_submit == before.queue_submit + 1u,
                    "layout test did not reach the submit injection", &failures);
        expect_true(after.queue_wait_idle == before.queue_wait_idle,
                    "lost layout submit issued a real queue wait", &failures);
        if (rhi_device_lost(device))
            expect_lost_followups(device, "layout submit followups", &failures);
        before = test_counts();
        fixture_destroy(&fixture);
        expect_no_new_waits(before, test_counts(), "layout-lost destroy", &failures);
    } else {
        fixture_destroy(&fixture);
    }
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_buffer_wait_retry(void) {
    static const char vs_source[] =
        "#version 460\n"
        "layout(location = 0) in vec3 a_pos;\n"
        "void main() { gl_Position = vec4(a_pos, 1.0); }\n";
    static const char fs_source[] =
        "#version 460\n"
        "layout(location = 0) out vec4 out_color;\n"
        "void main() { out_color = vec4(1.0); }\n";
    static const f32 vertices[9] = {
        -0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f
    };
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-buffer-wait-retry");
    if (created != 0) return created;
    RHIDevice *device = fixture.device;
    RHIShader vs = rhi_shader_create(device, vs_source, sizeof(vs_source) - 1u, false);
    RHIShader fs = rhi_shader_create(device, fs_source, sizeof(fs_source) - 1u, true);
    RHIPipelineDesc pipeline_desc;
    memset(&pipeline_desc, 0, sizeof(pipeline_desc));
    pipeline_desc.vert = vs;
    pipeline_desc.frag = fs;
    pipeline_desc.vertex_stride = 3u * sizeof(f32);
    pipeline_desc.disable_culling = true;
    RHIPipeline pipeline = rhi_pipeline_create(device, &pipeline_desc);
    RHIBufferDesc buffer_desc = {
        RHI_BUFFER_USAGE_VERTEX, sizeof(vertices), vertices
    };
    RHIBuffer buffer = rhi_buffer_create(device, &buffer_desc);
    expect_true(rhi_handle_valid(vs) && rhi_handle_valid(fs) &&
                rhi_handle_valid(pipeline) && rhi_handle_valid(buffer),
                "buffer wait test setup failed", &failures);

    int submitted = 0;
    if (failures == 0) {
        RHICmdBuffer *cmd = begin_frame(device, &failures);
        if (cmd != NULL) {
            rhi_cmd_bind_pipeline(cmd, pipeline);
            rhi_cmd_bind_vertex_buffer(cmd, buffer, 0u);
            rhi_cmd_draw(cmd, 3u, 1u);
            submitted = end_frame(device, &failures);
        }
    }
    if (submitted) {
        u32 used_before = 0u, used_after = 0u, capacity = 0u;
        u64 buffers_before = 0u, memories_before = 0u;
        u64 buffers_after = 0u, memories_after = 0u;
        rhi_device_resource_usage(device, &used_before, &capacity);
        rhi_vk_test_resource_counts(&buffers_before, &memories_before);
        RHIVkTestCounts before = test_counts();
        rhi_vk_set_fence_wait_result_for_test(VK_ERROR_INITIALIZATION_FAILED);
        rhi_buffer_destroy(device, buffer);
        RHIVkTestCounts after = test_counts();
        rhi_device_resource_usage(device, &used_after, &capacity);
        rhi_vk_test_resource_counts(&buffers_after, &memories_after);
        expect_true(after.fence_wait == before.fence_wait + 1u &&
                    after.driver_fence_wait == before.driver_fence_wait,
                    "non-lost fence fault was not injected before the real wait",
                    &failures);
        expect_true(used_after == used_before &&
                    buffers_after == buffers_before && memories_after == memories_before &&
                    after.buffer_destroy == before.buffer_destroy &&
                    after.memory_free == before.memory_free,
                    "non-lost wait failure released the in-flight buffer",
                    &failures);
        expect_true(!rhi_device_lost(device) &&
                    rhi_device_get_status(device) == RHI_DEVICE_STATUS_READY,
                    "non-lost fence error latched device loss", &failures);

        if (used_after == used_before && buffers_after == buffers_before &&
            memories_after == memories_before) {
            rhi_buffer_destroy(device, buffer);
            RHIVkTestCounts retry = test_counts();
            rhi_device_resource_usage(device, &used_after, &capacity);
            rhi_vk_test_resource_counts(&buffers_after, &memories_after);
            expect_true(used_after + 1u == used_before &&
                        buffers_after + 1u == buffers_before &&
                        memories_after + 1u == memories_before &&
                        retry.buffer_destroy == before.buffer_destroy + 1u &&
                        retry.memory_free == before.memory_free + 1u &&
                        retry.driver_fence_wait > before.driver_fence_wait,
                        "successful retry did not wait and release exactly once",
                        &failures);
            RHIVkTestCounts released = test_counts();
            rhi_buffer_destroy(device, buffer);
            expect_true(test_counts().buffer_destroy == released.buffer_destroy &&
                        test_counts().memory_free == released.memory_free,
                        "repeated destroy released the same buffer twice", &failures);
        }
        expect_true(rhi_present_ex(device) == RHI_RESULT_OK,
                    "buffer retry frame present failed", &failures);
        if (used_after != used_before) drain_native_device(device, &failures);
    }
    if (rhi_handle_valid(pipeline)) rhi_pipeline_destroy(device, pipeline);
    if (rhi_handle_valid(vs)) rhi_shader_destroy(device, vs);
    if (rhi_handle_valid(fs)) rhi_shader_destroy(device, fs);
    if (!submitted && rhi_handle_valid(buffer)) rhi_buffer_destroy(device, buffer);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_mip_wait_retry(void) {
    static const u8 pixels[2u * 2u * 4u] = {
        10u, 20u, 30u, 255u, 11u, 21u, 31u, 255u,
        12u, 22u, 32u, 255u, 13u, 23u, 33u, 255u
    };
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-mip-wait-retry");
    if (created != 0) return created;
    RHIDevice *device = fixture.device;
    RHITextureDesc desc = {
        8u, 8u, RHI_FORMAT_R8G8B8A8_UNORM, 4u, NULL
    };
    RHITexture texture = rhi_texture_create(device, &desc);
    expect_true(rhi_handle_valid(texture), "mip retry texture creation failed",
                &failures);
    if (rhi_handle_valid(texture)) {
        rhi_texture_upload_mip(device, texture, 2u, 2u, 2u,
                               pixels, sizeof(pixels));
        u64 buffers_before = 0u, memories_before = 0u;
        u64 buffers_after = 0u, memories_after = 0u;
        rhi_vk_test_resource_counts(&buffers_before, &memories_before);
        RHIVkTestCounts before = test_counts();
        rhi_vk_set_fence_wait_result_for_test(VK_ERROR_INITIALIZATION_FAILED);
        rhi_texture_upload_mip(device, texture, 2u, 2u, 2u,
                               pixels, sizeof(pixels));
        RHIVkTestCounts after = test_counts();
        rhi_vk_test_resource_counts(&buffers_after, &memories_after);
        expect_true(after.fence_wait == before.fence_wait + 1u &&
                    after.driver_fence_wait == before.driver_fence_wait,
                    "mip fault was not injected before the pending wait", &failures);
        expect_true(buffers_after == buffers_before && memories_after == memories_before &&
                    after.buffer_destroy == before.buffer_destroy &&
                    after.memory_free == before.memory_free &&
                    after.queue_submit == before.queue_submit,
                    "non-lost mip wait failure cleared or replaced pending upload",
                    &failures);
        expect_true(!rhi_device_lost(device) &&
                    rhi_device_get_status(device) == RHI_DEVICE_STATUS_READY,
                    "non-lost mip fence error latched device loss", &failures);

        int early_release = after.buffer_destroy != before.buffer_destroy ||
                            after.memory_free != before.memory_free ||
                            after.queue_submit != before.queue_submit;
        if (early_release) {
            /* The old path already freed live GPU objects; even an immediate
             * native drain can crash MoltenVK after those validation errors.
             * Stop the already-failing case instead of issuing more calls. */
            return failures;
        } else {
            RHICmdBuffer *cmd = begin_frame(device, &failures);
            RHIVkTestCounts retry = test_counts();
            PendingCounts retry_pending = pending_counts();
            expect_true(retry.buffer_destroy == before.buffer_destroy + 1u &&
                        retry.memory_free == before.memory_free + 1u &&
                        retry.driver_fence_wait > before.driver_fence_wait &&
                        retry_pending.mip == 0u,
                        "successful mip reclaim did not clear pending exactly once",
                        &failures);
            if (cmd != NULL) {
                end_frame(device, &failures);
                expect_true(rhi_present_ex(device) == RHI_RESULT_OK,
                            "mip retry frame present failed", &failures);
            }
            rhi_texture_destroy(device, texture);
            RHIVkTestCounts destroyed = test_counts();
            PendingCounts destroyed_pending = pending_counts();
            expect_true(destroyed.buffer_destroy == retry.buffer_destroy &&
                        destroyed_pending.mip == 0u,
                        "texture destroy released the reclaimed mip staging buffer again",
                        &failures);
            /* A completed frame lets the driver reclaim the texture's own
             * memory here; that release is distinct from the mip staging. */
            expect_true(destroyed.memory_free == retry.memory_free ||
                        destroyed.memory_free == retry.memory_free + 1u,
                        "texture/mip memory release count was not bounded by ownership",
                        &failures);
        }
    }
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static RHITexture create_pending_mip_texture(RHIDevice *device) {
    static const u8 pixels[2u * 2u * 4u] = {
        10u, 20u, 30u, 255u, 11u, 21u, 31u, 255u,
        12u, 22u, 32u, 255u, 13u, 23u, 33u, 255u
    };
    RHITextureDesc desc = {
        8u, 8u, RHI_FORMAT_R8G8B8A8_UNORM, 4u, NULL
    };
    RHITexture texture = rhi_texture_create(device, &desc);
    if (rhi_handle_valid(texture))
        rhi_texture_upload_mip(device, texture, 2u, 2u, 2u,
                               pixels, sizeof(pixels));
    return texture;
}

static int case_destroy_device_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-destroy-device-wait-retry");
    if (created != 0) return created;
    RHITexture texture = create_pending_mip_texture(fixture.device);
    expect_true(rhi_handle_valid(texture), "destroy retry texture setup failed",
                &failures);
    u32 used_before = 0u, capacity = 0u;
    u64 buffers_before = 0u, memories_before = 0u;
    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    rhi_vk_test_resource_counts(&buffers_before, &memories_before);
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHIResult result = fixture_destroy_ex(&fixture);
    expect_true(result == RHI_RESULT_SYNC_FAILED,
                "destroy_ex hid non-lost device wait failure", &failures);
    if (result == RHI_RESULT_OK) return failures;
    u32 used_after = 0u;
    u64 buffers_after = 0u, memories_after = 0u;
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    rhi_vk_test_resource_counts(&buffers_after, &memories_after);
    RHIVkTestCounts after = test_counts();
    expect_true(used_after == used_before && buffers_after == buffers_before &&
                memories_after == memories_before &&
                after.buffer_destroy == before.buffer_destroy &&
                after.memory_free == before.memory_free,
                "failed device wait entered terminal slot cleanup", &failures);
    expect_true(pending_counts().mip == 1u &&
                rhi_device_get_status(fixture.device) == RHI_DEVICE_STATUS_READY &&
                !rhi_device_frame_active(fixture.device),
                "failed destroy did not leave a retryable pending device", &failures);
    result = fixture_destroy_ex(&fixture);
    expect_true(result == RHI_RESULT_OK, "destroy retry did not succeed", &failures);
    after = test_counts();
    expect_true(pending_counts().mip == 0u &&
                after.buffer_destroy == before.buffer_destroy + buffers_before &&
                after.memory_free == before.memory_free + memories_before,
                "destroy retry did not release each live resource exactly once",
                &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_destroy_frame_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-destroy-frame-wait-retry");
    if (created != 0) return created;
    RHIBufferDesc desc = { RHI_BUFFER_USAGE_VERTEX, 16u, NULL };
    RHIBuffer buffer = rhi_buffer_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(buffer), "frame destroy buffer setup failed",
                &failures);
    u32 used_before = 0u, capacity = 0u;
    u64 buffers_before = 0u, memories_before = 0u;
    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    rhi_vk_test_resource_counts(&buffers_before, &memories_before);
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHIResult result = fixture_destroy_ex(&fixture);
    expect_true(result == RHI_RESULT_SYNC_FAILED,
                "destroy_ex hid non-lost frame fence failure", &failures);
    if (result == RHI_RESULT_OK) return failures;
    u32 used_after = 0u;
    u64 buffers_after = 0u, memories_after = 0u;
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    rhi_vk_test_resource_counts(&buffers_after, &memories_after);
    RHIVkTestCounts after = test_counts();
    expect_true(after.fence_wait == before.fence_wait + 1u &&
                after.driver_fence_wait == before.driver_fence_wait,
                "destroy frame fault was not injected before the real wait",
                &failures);
    expect_true(used_after == used_before && buffers_after == buffers_before &&
                memories_after == memories_before &&
                after.buffer_destroy == before.buffer_destroy &&
                after.memory_free == before.memory_free,
                "failed frame wait entered terminal slot cleanup", &failures);
    expect_true(!rhi_device_frame_active(fixture.device),
                "failed frame destroy left the device DESTROYING", &failures);
    result = fixture_destroy_ex(&fixture);
    expect_true(result == RHI_RESULT_OK, "frame destroy retry did not succeed",
                &failures);
    after = test_counts();
    expect_true(after.buffer_destroy == before.buffer_destroy + buffers_before &&
                after.memory_free == before.memory_free + memories_before,
                "frame destroy retry released resources more than once", &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_destroy_mip_retry_next_device(void) {
    Fixture first;
    int failures = 0;
    int created = fixture_create(&first, "rhi-destroy-mip-retry-a");
    if (created != 0) return created;
    RHITexture texture = create_pending_mip_texture(first.device);
    expect_true(rhi_handle_valid(texture), "cross-device mip setup failed",
                &failures);
    u64 buffers_before = 0u, memories_before = 0u;
    rhi_vk_test_resource_counts(&buffers_before, &memories_before);
    rhi_vk_set_fence_wait_result_after_for_test(2u, VK_ERROR_OUT_OF_HOST_MEMORY);
    RHIResult result = fixture_destroy_ex(&first);
    expect_true(result == RHI_RESULT_SYNC_FAILED,
                "mip shutdown failure was reported as successful destroy", &failures);
    if (result != RHI_RESULT_OK) {
        u64 buffers_after = 0u, memories_after = 0u;
        rhi_vk_test_resource_counts(&buffers_after, &memories_after);
        expect_true(pending_counts().mip == 1u &&
                    buffers_after == buffers_before && memories_after == memories_before,
                    "mip shutdown failure released its owner or resources", &failures);
        result = fixture_destroy_ex(&first);
        expect_true(result == RHI_RESULT_OK, "device A mip destroy retry failed",
                    &failures);
        expect_true(pending_counts().mip == 0u,
                    "device A retry did not clear mip pending", &failures);
    } else {
        expect_true(pending_counts().mip == 0u,
                    "broken destroy left a stale global mip owner", &failures);
    }
    expect_zero_live_resources(&failures);

    Fixture second;
    created = fixture_create(&second, "rhi-destroy-mip-retry-b");
    if (created != 0) {
        expect_true(0, "device B creation failed after device A teardown", &failures);
        return failures;
    }
    PendingCounts before_b = pending_counts();
    RHIVkTestCounts calls_before_b = test_counts();
    texture = create_pending_mip_texture(second.device);
    expect_true(rhi_handle_valid(texture) && pending_counts().mip == before_b.mip + 1u &&
                test_counts().queue_submit > calls_before_b.queue_submit,
                "device B mip upload was rejected by stale device A state", &failures);
    fixture_destroy(&second);
    expect_true(pending_counts().mip == 0u,
                "device B did not reclaim its own mip upload", &failures);
    expect_zero_live_resources(&failures);
    return failures;
}

static int texture_create_wait_retry(int with_data) {
    static const u8 pixels[2u * 2u * 4u] = {
        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u,
        9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u
    };
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture,
        with_data ? "rhi-texture-upload-wait-retry" : "rhi-texture-layout-wait-retry");
    if (created != 0) return created;
    u64 buffers_before = 0u, memories_before = 0u;
    rhi_vk_test_resource_counts(&buffers_before, &memories_before);
    RHITextureDesc desc = {
        2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, with_data ? pixels : NULL
    };
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHITexture texture = rhi_texture_create(fixture.device, &desc);
    RHIVkTestCounts after = test_counts();
    u64 buffers_after = 0u, memories_after = 0u;
    rhi_vk_test_resource_counts(&buffers_after, &memories_after);
    expect_true(!rhi_handle_valid(texture), "failed texture wait returned a handle",
                &failures);
    expect_true(after.fence_wait == before.fence_wait + 1u &&
                after.driver_fence_wait == before.driver_fence_wait,
                "texture fault was not injected after submit and before real wait",
                &failures);
    expect_true(pending_counts().one_shots == 1u &&
                buffers_after >= buffers_before &&
                memories_after > memories_before,
                "texture wait failure did not retain a pending cleanup owner",
                &failures);
    expect_true(after.buffer_destroy == before.buffer_destroy &&
                after.memory_free == before.memory_free,
                "texture wait failure immediately freed submitted resources", &failures);
    if (pending_counts().one_shots != 1u ||
        after.buffer_destroy != before.buffer_destroy ||
        after.memory_free != before.memory_free) {
        return failures;
    }
    texture = rhi_texture_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(texture) && pending_counts().one_shots == 0u &&
                test_counts().driver_fence_wait > before.driver_fence_wait,
                "texture retry did not reclaim pending and recreate successfully",
                &failures);
    if (rhi_handle_valid(texture)) rhi_texture_destroy(fixture.device, texture);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_texture_upload_wait_retry(void) {
    return texture_create_wait_retry(1);
}

static int case_texture_layout_wait_retry(void) {
    return texture_create_wait_retry(0);
}

static int case_texture_sync_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-texture-sync-wait-retry");
    if (created != 0) return created;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHITexture texture = rhi_texture_array_create(
        fixture.device, 2u, 2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM);
    RHIVkTestCounts after = test_counts();
    expect_true(!rhi_handle_valid(texture) && pending_counts().one_shots == 1u &&
                after.fence_wait == before.fence_wait + 1u &&
                after.driver_fence_wait == before.driver_fence_wait &&
                after.memory_free == before.memory_free,
                "texture sync failure did not retain its submitted image cleanup",
                &failures);
    if (pending_counts().one_shots != 1u ||
        after.memory_free != before.memory_free) {
        return failures;
    }
    texture = rhi_texture_array_create(
        fixture.device, 2u, 2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM);
    expect_true(rhi_handle_valid(texture) && pending_counts().one_shots == 0u &&
                test_counts().driver_fence_wait > before.driver_fence_wait,
                "texture sync retry did not drain and recreate", &failures);
    if (rhi_handle_valid(texture)) rhi_texture_destroy(fixture.device, texture);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_buffer_upload_queue_wait_retry(void) {
    static const u8 initial[4] = { 1u, 2u, 3u, 4u };
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-buffer-upload-queue-retry");
    if (created != 0) return created;
    RHIBufferDesc desc = { RHI_BUFFER_USAGE_VERTEX, sizeof(initial), initial };
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_queue_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHIBuffer buffer = rhi_buffer_create(fixture.device, &desc);
    RHIVkTestCounts after = test_counts();
    expect_true(!rhi_handle_valid(buffer) && pending_counts().one_shots == 1u &&
                after.queue_wait_idle == before.queue_wait_idle + 1u &&
                after.driver_queue_wait_idle == before.driver_queue_wait_idle &&
                after.buffer_destroy == before.buffer_destroy &&
                after.memory_free == before.memory_free,
                "buffer upload queue failure released submitted resources", &failures);
    if (pending_counts().one_shots != 1u ||
        after.buffer_destroy != before.buffer_destroy ||
        after.memory_free != before.memory_free) {
        return failures;
    }
    buffer = rhi_buffer_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(buffer) && pending_counts().one_shots == 0u &&
                test_counts().driver_queue_wait_idle > before.driver_queue_wait_idle,
                "buffer upload retry did not drain and recreate", &failures);
    if (rhi_handle_valid(buffer)) rhi_buffer_destroy(fixture.device, buffer);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_buffer_download_queue_wait_retry(void) {
    static const u8 initial[4] = { 21u, 22u, 23u, 24u };
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-buffer-download-queue-retry");
    if (created != 0) return created;
    RHIBufferDesc desc = { RHI_BUFFER_USAGE_VERTEX, sizeof(initial), initial };
    RHIBuffer buffer = rhi_buffer_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(buffer), "download retry buffer setup failed",
                &failures);
    if (!rhi_handle_valid(buffer)) {
        fixture_destroy(&fixture);
        return failures;
    }
    u8 output[4] = { 0xA5u, 0xA5u, 0xA5u, 0xA5u };
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_queue_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    bool ok = rhi_buffer_read(fixture.device, buffer, output, 0u, sizeof(output));
    RHIVkTestCounts after = test_counts();
    expect_true(!ok && memcmp(output, (u8[]){0xA5u, 0xA5u, 0xA5u, 0xA5u}, 4u) == 0,
                "download wait failure read data or returned success", &failures);
    expect_true(pending_counts().one_shots == 1u &&
                after.queue_wait_idle == before.queue_wait_idle + 1u &&
                after.driver_queue_wait_idle == before.driver_queue_wait_idle &&
                after.buffer_destroy == before.buffer_destroy &&
                after.memory_free == before.memory_free,
                "download wait failure released its submitted staging", &failures);
    if (!ok && pending_counts().one_shots == 1u &&
        after.buffer_destroy == before.buffer_destroy &&
        after.memory_free == before.memory_free) {
        ok = rhi_buffer_read(fixture.device, buffer, output, 0u, sizeof(output));
        expect_true(ok && memcmp(output, initial, sizeof(initial)) == 0 &&
                    pending_counts().one_shots == 0u &&
                    test_counts().driver_queue_wait_idle > before.driver_queue_wait_idle,
                    "download retry did not drain, resubmit, and read completed data",
                    &failures);
    }
    if (!ok) return failures;
    rhi_buffer_destroy(fixture.device, buffer);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_cubemap_create_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-cubemap-create-wait-retry");
    if (created != 0) return created;
    RHICubemapDesc desc = {0};
    desc.size = 2u;
    desc.format = RHI_FORMAT_R8G8B8A8_UNORM;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHICubemap cube = rhi_cubemap_create(fixture.device, &desc);
    RHIVkTestCounts after = test_counts();
    expect_true(!rhi_handle_valid(cube) && pending_counts().one_shots == 1u &&
                after.fence_wait == before.fence_wait + 1u &&
                after.driver_fence_wait == before.driver_fence_wait &&
                after.memory_free == before.memory_free,
                "cubemap create wait failure freed its submitted image", &failures);
    if (pending_counts().one_shots != 1u ||
        after.memory_free != before.memory_free) return failures;
    cube = rhi_cubemap_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(cube) && pending_counts().one_shots == 0u &&
                test_counts().driver_fence_wait > before.driver_fence_wait,
                "cubemap create retry did not reclaim and recreate", &failures);
    if (rhi_handle_valid(cube)) rhi_cubemap_destroy(fixture.device, cube);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_transition_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-transition-wait-retry");
    if (created != 0) return created;
    RHITextureDesc texture_desc = {
        2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, NULL
    };
    RHITexture texture = rhi_texture_create(fixture.device, &texture_desc);
    RHICubemapDesc cube_desc = {0};
    cube_desc.size = 2u;
    cube_desc.format = RHI_FORMAT_R8G8B8A8_UNORM;
    RHICubemap cube = rhi_cubemap_create(fixture.device, &cube_desc);
    expect_true(rhi_handle_valid(texture) && rhi_handle_valid(cube),
                "transition test setup failed", &failures);
    if (!rhi_handle_valid(texture) || !rhi_handle_valid(cube)) {
        if (rhi_handle_valid(texture)) rhi_texture_destroy(fixture.device, texture);
        if (rhi_handle_valid(cube)) rhi_cubemap_destroy(fixture.device, cube);
        fixture_destroy(&fixture);
        return failures;
    }

    static const char cs_source[] =
        "#version 460\nlayout(local_size_x = 1) in;\nvoid main() {}\n";
    RHIShader cs = rhi_shader_create_compute(
        fixture.device, cs_source, sizeof(cs_source) - 1u);
    RHIPipelineDesc compute_desc = {0};
    compute_desc.is_compute = true;
    compute_desc.frag = cs;
    RHIPipeline compute = rhi_pipeline_create(fixture.device, &compute_desc);
    expect_true(rhi_handle_valid(cs) && rhi_handle_valid(compute),
                "transition compute setup failed", &failures);
    if (rhi_handle_valid(compute)) {
        RHICmdBuffer *setup_cmd = begin_frame(fixture.device, &failures);
        if (setup_cmd != NULL) {
            rhi_cmd_bind_pipeline(setup_cmd, compute);
            rhi_cmd_bind_image_texture(setup_cmd, texture, 0u, 0u, true);
            end_frame(fixture.device, &failures);
            expect_true(rhi_present_ex(fixture.device) == RHI_RESULT_OK,
                        "texture GENERAL setup present failed", &failures);
        }
        setup_cmd = begin_frame(fixture.device, &failures);
        if (setup_cmd != NULL) {
            rhi_cmd_bind_pipeline(setup_cmd, compute);
            for (u32 face = 0u; face < 6u; ++face)
                rhi_cmd_bind_image_cubemap_face(setup_cmd, cube, face, 0u, 0u, true);
            end_frame(fixture.device, &failures);
            expect_true(rhi_present_ex(fixture.device) == RHI_RESULT_OK,
                        "cubemap GENERAL setup present failed", &failures);
        }
    }
    if (failures != 0) return failures;

    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_texture_transition_to_read(fixture.device, texture);
    RHIVkTestCounts after = test_counts();
    expect_true(pending_counts().one_shots == 1u &&
                after.driver_fence_wait == before.driver_fence_wait,
                "texture transition failure did not retain pending work", &failures);
    if (pending_counts().one_shots != 1u) return failures;
    expect_true(rhi_device_idle(fixture.device) && pending_counts().one_shots == 0u &&
                test_counts().driver_fence_wait > before.driver_fence_wait,
                "texture transition retry did not reclaim exactly once", &failures);

    before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_cubemap_transition_to_read(fixture.device, cube);
    after = test_counts();
    expect_true(pending_counts().one_shots == 1u &&
                after.driver_fence_wait == before.driver_fence_wait,
                "cubemap transition failure did not retain pending work", &failures);
    if (pending_counts().one_shots != 1u) return failures;
    expect_true(rhi_device_idle(fixture.device) && pending_counts().one_shots == 0u &&
                test_counts().driver_fence_wait > before.driver_fence_wait,
                "cubemap transition retry did not reclaim exactly once", &failures);
    rhi_pipeline_destroy(fixture.device, compute);
    rhi_shader_destroy(fixture.device, cs);
    rhi_texture_destroy(fixture.device, texture);
    rhi_cubemap_destroy(fixture.device, cube);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_screenshot_queue_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-screenshot-queue-retry");
    if (created != 0) return created;
    RHICmdBuffer *cmd = begin_frame(fixture.device, &failures);
    if (cmd != NULL) {
        rhi_cmd_clear_color(cmd, 1.0f, 0.0f, 0.0f, 1.0f);
        end_frame(fixture.device, &failures);
    }
    u8 pixel[4] = { 0xA5u, 0xA5u, 0xA5u, 0xA5u };
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_queue_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    bool ok = rhi_screenshot(fixture.device, 0u, 0u, 1u, 1u,
                             pixel, sizeof(pixel));
    RHIVkTestCounts after = test_counts();
    expect_true(!ok && pending_counts().one_shots == 1u &&
                pixel[0] == 0xA5u && pixel[1] == 0xA5u &&
                pixel[2] == 0xA5u && pixel[3] == 0xA5u &&
                after.driver_queue_wait_idle == before.driver_queue_wait_idle &&
                after.buffer_destroy == before.buffer_destroy &&
                after.memory_free == before.memory_free,
                "screenshot queue failure read or freed incomplete work", &failures);
    if (ok || pending_counts().one_shots != 1u ||
        after.buffer_destroy != before.buffer_destroy ||
        after.memory_free != before.memory_free) return failures;
    ok = rhi_screenshot(fixture.device, 0u, 0u, 1u, 1u,
                        pixel, sizeof(pixel));
    expect_true(ok && pending_counts().one_shots == 0u &&
                test_counts().driver_queue_wait_idle > before.driver_queue_wait_idle &&
                pixel[0] == 255u && pixel[1] == 0u &&
                pixel[2] == 0u && pixel[3] == 255u,
                "screenshot retry did not drain and read completed pixels", &failures);
    expect_true(rhi_present_ex(fixture.device) == RHI_RESULT_OK,
                "screenshot retry frame present failed", &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static void prepare_cubemap_general(RHIDevice *device, RHICubemap cube,
                                    int *failures) {
    static const char source[] =
        "#version 460\nlayout(local_size_x = 1) in;\nvoid main() {}\n";
    RHIShader shader = rhi_shader_create_compute(device, source, sizeof(source) - 1u);
    RHIPipelineDesc desc = {0};
    desc.is_compute = true;
    desc.frag = shader;
    RHIPipeline pipeline = rhi_pipeline_create(device, &desc);
    expect_true(rhi_handle_valid(shader) && rhi_handle_valid(pipeline),
                "cubemap GENERAL setup failed", failures);
    if (rhi_handle_valid(pipeline)) {
        RHICmdBuffer *cmd = begin_frame(device, failures);
        if (cmd != NULL) {
            rhi_cmd_bind_pipeline(cmd, pipeline);
            for (u32 face = 0u; face < 6u; ++face)
                rhi_cmd_bind_image_cubemap_face(cmd, cube, face, 0u, 0u, true);
            end_frame(device, failures);
            expect_true(rhi_present_ex(device) == RHI_RESULT_OK,
                        "cubemap destroy GENERAL setup present failed", failures);
        }
    }
    if (rhi_handle_valid(pipeline)) rhi_pipeline_destroy(device, pipeline);
    if (rhi_handle_valid(shader)) rhi_shader_destroy(device, shader);
}

static int case_cubemap_destroy_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-cubemap-destroy-retry");
    if (created != 0) return created;
    RHICubemapDesc desc = {0};
    desc.size = 2u;
    desc.format = RHI_FORMAT_R8G8B8A8_UNORM;
    RHICubemap cube = rhi_cubemap_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(cube), "cubemap destroy setup failed", &failures);
    if (!rhi_handle_valid(cube)) {
        fixture_destroy(&fixture);
        return failures;
    }
    prepare_cubemap_general(fixture.device, cube, &failures);
    if (failures != 0) return failures;
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_cubemap_transition_to_read(fixture.device, cube);
    u32 used_before = 0u, capacity = 0u;
    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_cubemap_destroy(fixture.device, cube);
    RHIVkTestCounts after = test_counts();
    u32 used_after = 0u;
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    expect_true(used_after == used_before &&
                after.memory_free == before.memory_free,
                "cubemap destroy released a slot after non-lost device failure",
                &failures);
    if (used_after != used_before || after.memory_free != before.memory_free)
        return failures;
    expect_true(pending_counts().one_shots == 0u,
                "cubemap destroy did not drain its pending transition", &failures);
    rhi_cubemap_destroy(fixture.device, cube);
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    expect_true(used_after + 1u == used_before &&
                test_counts().memory_free == before.memory_free + 1u,
                "cubemap destroy retry did not release exactly once", &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_aux_destroy_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-aux-destroy-retry");
    if (created != 0) return created;
    RHIShadowMap shadow = rhi_shadow_map_create(fixture.device, 8u, 8u);
    RHICubemapDepthFBO depth = rhi_cubemap_depth_fbo_create(fixture.device, 8u);
    expect_true(rhi_handle_valid(shadow.fbo) && rhi_handle_valid(depth.fb),
                "aux destroy setup failed", &failures);
    u32 used_before = 0u, used_after = 0u, capacity = 0u;
    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_shadow_map_destroy(fixture.device, &shadow);
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    expect_true(rhi_handle_valid(shadow.fbo) && used_after == used_before &&
                test_counts().memory_free == before.memory_free,
                "shadow destroy released resources after non-lost failure", &failures);
    if (rhi_handle_valid(shadow.fbo)) {
        rhi_shadow_map_destroy(fixture.device, &shadow);
        rhi_device_resource_usage(fixture.device, &used_after, &capacity);
        expect_true(!rhi_handle_valid(shadow.fbo) && used_after + 2u == used_before,
                    "shadow destroy retry did not release both slots once", &failures);
    }

    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    before = test_counts();
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_cubemap_depth_fbo_destroy(fixture.device, &depth);
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    expect_true(rhi_handle_valid(depth.fb) && used_after == used_before &&
                test_counts().memory_free == before.memory_free,
                "depth FBO destroy released resources after non-lost failure",
                &failures);
    if (rhi_handle_valid(depth.fb)) {
        rhi_cubemap_depth_fbo_destroy(fixture.device, &depth);
        rhi_device_resource_usage(fixture.device, &used_after, &capacity);
        expect_true(!rhi_handle_valid(depth.fb) && used_after + 2u == used_before,
                    "depth FBO destroy retry did not release both slots once", &failures);
    }
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_retire_oom_wait_retry(void) {
    static const char vs_source[] =
        "#version 460\n"
        "void main() {\n"
        "  vec2 p[3] = vec2[3](vec2(-1.0,-1.0), vec2(3.0,-1.0), vec2(-1.0,3.0));\n"
        "  gl_Position = vec4(p[gl_VertexIndex], 0.0, 1.0);\n"
        "}\n";
    static const char fs_source[] =
        "#version 460\n"
        "layout(set = 0, binding = 0) uniform sampler2D u_tex;\n"
        "layout(location = 0) out vec4 out_color;\n"
        "void main() {\n"
        "  vec4 c = vec4(0.0);\n"
        "  for (int i = 0; i < 16; ++i) c += texture(u_tex, vec2(0.5));\n"
        "  out_color = c / 16.0;\n"
        "}\n";
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-retire-oom-wait-retry");
    if (created != 0) return created;
    RHIShader vs = rhi_shader_create(fixture.device, vs_source, sizeof(vs_source) - 1u, false);
    RHIShader fs = rhi_shader_create(fixture.device, fs_source, sizeof(fs_source) - 1u, true);
    RHIPipelineDesc pipeline_desc;
    memset(&pipeline_desc, 0, sizeof(pipeline_desc));
    pipeline_desc.vert = vs;
    pipeline_desc.frag = fs;
    pipeline_desc.no_vertex_input = true;
    pipeline_desc.uses_textures = true;
    pipeline_desc.disable_culling = true;
    pipeline_desc.depth_write_disable = true;
    RHIPipeline pipeline = rhi_pipeline_create(fixture.device, &pipeline_desc);
    RHISamplerDesc sampler_desc = {
        RHI_FILTER_NEAREST, RHI_FILTER_NEAREST,
        RHI_WRAP_CLAMP_TO_EDGE, RHI_WRAP_CLAMP_TO_EDGE, RHI_WRAP_CLAMP_TO_EDGE
    };
    RHISampler sampler = rhi_sampler_create(fixture.device, &sampler_desc);
    RHITextureDesc texture_desc = {
        1u, 1u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, NULL
    };
    RHITexture texture = rhi_texture_create(fixture.device, &texture_desc);
    expect_true(rhi_handle_valid(pipeline) && rhi_handle_valid(sampler) &&
                rhi_handle_valid(texture),
                "retire OOM pipeline/texture setup failed", &failures);
    if (failures != 0) return failures;

    RHICmdBuffer *cmd = begin_frame(fixture.device, &failures);
    if (cmd != NULL) {
        rhi_cmd_bind_pipeline(cmd, pipeline);
        rhi_cmd_bind_texture(cmd, texture, sampler, 0u);
        rhi_cmd_draw(cmd, 3u, 128u);
        end_frame(fixture.device, &failures);
        expect_true(rhi_present_ex(fixture.device) == RHI_RESULT_OK,
                    "retire OOM draw present failed", &failures);
    }
    RHIOffscreenFBODesc fbo_desc = {
        8u, 8u, RHI_FORMAT_R8G8B8A8_UNORM, 1u
    };
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(fixture.device, &fbo_desc);
    expect_true(rhi_handle_valid(fbo.fb),
                "retire OOM layout-blocker creation failed", &failures);

    RHIVkTestCounts before = test_counts();
    rhi_vk_set_retire_alloc_failure_for_test(true);
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_texture_destroy(fixture.device, texture);
    texture = RHI_HANDLE_NULL;
    rhi_vk_set_retire_alloc_failure_for_test(false);
    RHIVkTestCounts after = test_counts();
    expect_true(pending_counts().retire_fallback == 1u &&
                after.image_view_destroy == before.image_view_destroy,
                "retire OOM plus wait failure destroyed the draw-referenced view",
                &failures);
    if (pending_counts().retire_fallback != 1u ||
        after.image_view_destroy != before.image_view_destroy) return failures;
    expect_true(rhi_device_idle(fixture.device) &&
                pending_counts().retire_fallback == 0u &&
                test_counts().image_view_destroy == before.image_view_destroy + 1u,
                "retire fallback retry did not release the record exactly once",
                &failures);
    if (rhi_handle_valid(fbo.fb)) rhi_offscreen_fbo_destroy(fixture.device, &fbo);
    rhi_pipeline_destroy(fixture.device, pipeline);
    rhi_shader_destroy(fixture.device, vs);
    rhi_shader_destroy(fixture.device, fs);
    rhi_sampler_destroy(fixture.device, sampler);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static void prepare_texture_general_for_commit(RHIDevice *device, RHITexture texture,
                                               int *failures) {
    RHITextureNativeInfo image;
    expect_true(rhi_texture_get_native_info(device, texture, &image),
                "texture commit native image query failed", failures);
    static const char source[] =
        "#version 460\nlayout(local_size_x = 1) in;\nvoid main() {}\n";
    RHIShader shader = rhi_shader_create_compute(device, source, sizeof(source) - 1u);
    RHIPipelineDesc desc = {0};
    desc.is_compute = true;
    desc.frag = shader;
    RHIPipeline pipeline = rhi_pipeline_create(device, &desc);
    expect_true(rhi_handle_valid(shader) && rhi_handle_valid(pipeline),
                "texture commit compute setup failed", failures);
    RHICmdBuffer *cmd = begin_frame(device, failures);
    if (cmd != NULL) {
        rhi_cmd_bind_pipeline(cmd, pipeline);
        rhi_cmd_dispatch(cmd, 1u, 1u, 1u);
        RHICmdBufferNativeInfo native_cmd;
        expect_true(rhi_cmd_buffer_get_native_info(device, cmd, &native_cmd),
                    "texture commit native command query failed", failures);
        VkImageMemoryBarrier barrier = {0};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = (VkImage)(uintptr_t)image.image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
        barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
        vkCmdPipelineBarrier((VkCommandBuffer)(uintptr_t)native_cmd.command_buffer,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, NULL, 0, NULL, 1, &barrier);
        end_frame(device, failures);
        expect_true(rhi_present_ex(device) == RHI_RESULT_OK,
                    "texture commit GENERAL present failed", failures);
    }
    if (rhi_handle_valid(pipeline)) rhi_pipeline_destroy(device, pipeline);
    if (rhi_handle_valid(shader)) rhi_shader_destroy(device, shader);
}

static int case_transition_commit_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-transition-commit-retry");
    if (created != 0) return created;
    RHITextureDesc desc = {
        2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, NULL
    };
    RHITexture texture = rhi_texture_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(texture), "transition commit texture setup failed",
                &failures);
    if (!rhi_handle_valid(texture)) return failures;
    prepare_texture_general_for_commit(fixture.device, texture, &failures);
    if (failures != 0) return failures;

    RHITextureNativeInfo native;
    expect_true(rhi_texture_get_native_info(fixture.device, texture, &native),
                "transition commit native query failed", &failures);
    u32 initial_layout = native.image_layout;
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_texture_transition_to_read(fixture.device, texture);
    expect_true(pending_counts().one_shots == 1u,
                "transition commit did not create pending work", &failures);
    expect_true(rhi_texture_get_native_info(fixture.device, texture, &native) &&
                native.image_layout == initial_layout,
                "pending transition committed CPU layout before completion", &failures);
    if (pending_counts().one_shots != 1u) return failures;
    expect_true(rhi_device_idle(fixture.device) && pending_counts().one_shots == 0u,
                "transition commit reclaim failed", &failures);
    expect_true(rhi_texture_get_native_info(fixture.device, texture, &native) &&
                native.image_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                "completed pending transition did not publish native layout", &failures);
    u8 pixels[16];
    expect_true(rhi_texture_read_pixels(fixture.device, texture, pixels, sizeof(pixels)),
                "readback used stale layout after transition commit", &failures);

    prepare_texture_general_for_commit(fixture.device, texture, &failures);
    if (failures == 0) {
        rhi_texture_transition_to_read(fixture.device, texture);
        expect_true(rhi_texture_get_native_info(fixture.device, texture, &native) &&
                    native.image_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    "second transition did not publish completed layout", &failures);
        expect_true(rhi_texture_read_pixels(fixture.device, texture,
                                            pixels, sizeof(pixels)),
                    "readback after second transition failed", &failures);
    }
    rhi_texture_destroy(fixture.device, texture);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_retire_fallback_fifo(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-retire-fallback-fifo");
    if (created != 0) return created;
    RHITextureDesc desc = {
        2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, NULL
    };
    RHITexture texture = rhi_texture_create(fixture.device, &desc);
    RHIOffscreenFBODesc fbo_desc = {
        8u, 8u, RHI_FORMAT_R8G8B8A8_UNORM, 1u
    };
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(fixture.device, &fbo_desc);
    expect_true(rhi_handle_valid(texture) && rhi_handle_valid(fbo.fb),
                "retire FIFO setup failed", &failures);
    if (failures != 0) return failures;
    rhi_vk_test_destroy_order_reset();
    rhi_vk_set_retire_alloc_failure_for_test(true);
    rhi_vk_set_retire_node_alloc_failure_after_for_test(1u);
    rhi_vk_set_device_wait_result_count_for_test(3u, VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_texture_destroy(fixture.device, texture);
    rhi_vk_set_retire_alloc_failure_for_test(false);
    u32 order[3] = {0u, 0u, 0u};
    expect_true(pending_counts().retire_fallback == 3u &&
                rhi_vk_test_destroy_order(order, 3u) == 0u,
                "three failed retire waits did not retain the full dependency chain",
                &failures);
    if (pending_counts().retire_fallback != 3u) return failures;
    expect_true(rhi_device_idle(fixture.device) && pending_counts().retire_fallback == 0u,
                "retire FIFO reclaim failed", &failures);
    expect_true(rhi_vk_test_destroy_order(order, 3u) == 3u &&
                order[0] == VK_OBJECT_TYPE_IMAGE_VIEW &&
                order[1] == VK_OBJECT_TYPE_IMAGE &&
                order[2] == VK_OBJECT_TYPE_DEVICE_MEMORY,
                "dynamic and inline fallback records were not destroyed FIFO",
                &failures);
    if (rhi_handle_valid(fbo.fb)) rhi_offscreen_fbo_destroy(fixture.device, &fbo);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_retire_oom_recording(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-retire-oom-recording");
    if (created != 0) return created;
    RHITextureDesc desc = {
        2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, NULL
    };
    RHITexture texture = rhi_texture_create(fixture.device, &desc);
    expect_true(rhi_handle_valid(texture), "recording OOM texture setup failed",
                &failures);
    RHICmdBuffer *cmd = begin_frame(fixture.device, &failures);
    if (cmd == NULL) return failures;
    rhi_vk_test_destroy_order_reset();
    rhi_vk_set_retire_alloc_failure_for_test(true);
    rhi_texture_destroy(fixture.device, texture);
    rhi_vk_set_retire_alloc_failure_for_test(false);
    u32 order[3] = {0u, 0u, 0u};
    expect_true(pending_counts().retire_fallback == 3u &&
                rhi_vk_test_destroy_order(order, 3u) == 0u,
                "recording-frame retire OOM leaked the dependency chain", &failures);
    end_frame(fixture.device, &failures);
    expect_true(rhi_present_ex(fixture.device) == RHI_RESULT_OK,
                "recording OOM frame present failed", &failures);
    if (pending_counts().retire_fallback != 3u) {
        fixture_destroy(&fixture);
        return failures;
    }
    expect_true(rhi_device_idle(fixture.device) && pending_counts().retire_fallback == 0u &&
                rhi_vk_test_destroy_order(order, 3u) == 3u &&
                order[0] == VK_OBJECT_TYPE_IMAGE_VIEW &&
                order[1] == VK_OBJECT_TYPE_IMAGE &&
                order[2] == VK_OBJECT_TYPE_DEVICE_MEMORY,
                "recording-frame OOM records were not reclaimed FIFO", &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_layout_submit_wait_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-layout-submit-wait-retry");
    if (created != 0) return created;
    RHIOffscreenFBODesc desc = {
        16u, 16u, RHI_FORMAT_R8G8B8A8_UNORM, 1u
    };
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(fixture.device, &desc);
    expect_true(rhi_handle_valid(fbo.fb), "layout double-fault setup failed", &failures);
    RHICmdBuffer *cmd = begin_frame(fixture.device, &failures);
    if (cmd == NULL) return failures;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_queue_submit_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_vk_set_queue_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    RHIResult result = rhi_frame_end_ex(fixture.device);
    RHIVkTestCounts after = test_counts();
    expect_true(result == RHI_RESULT_SYNC_FAILED && !rhi_device_lost(fixture.device) &&
                pending_counts().one_shots == 1u &&
                after.command_free == before.command_free,
                "layout submit+wait failure lost the internal command buffer",
                &failures);
    expect_true(rhi_device_idle(fixture.device) && pending_counts().one_shots == 0u &&
                test_counts().command_free == before.command_free + 1u,
                "layout pending command buffer was not reclaimed exactly once",
                &failures);
    /* frame_end failed after its fence reset, so terminal cleanup deliberately
     * uses the already-tested explicit-lost path instead of an unsubmitted wait. */
    rhi_vk_set_device_wait_result_for_test(VK_ERROR_DEVICE_LOST);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_offscreen_pending_destroy_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-offscreen-pending-destroy");
    if (created != 0) return created;
    RHIOffscreenFBODesc desc = {
        8u, 8u, RHI_FORMAT_R8G8B8A8_UNORM, 1u
    };
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(fixture.device, &desc);
    expect_true(rhi_handle_valid(fbo.fb) && rhi_handle_valid(fbo.color_tex),
                "offscreen pending destroy setup failed", &failures);
    if (!rhi_handle_valid(fbo.fb)) return failures;
    prepare_texture_general_for_commit(fixture.device, fbo.color_tex, &failures);
    if (failures != 0) return failures;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_texture_transition_to_read(fixture.device, fbo.color_tex);
    expect_true(pending_counts().one_shots == 1u &&
                test_counts().one_shot_commit == before.one_shot_commit,
                "offscreen transition did not remain uncommitted", &failures);
    u32 used_before = 0u, capacity = 0u;
    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_offscreen_fbo_destroy(fixture.device, &fbo);
    rhi_vk_set_fence_wait_result_for_test(VK_SUCCESS);
    u32 used_after = 0u;
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    RHIVkTestCounts after = test_counts();
    expect_true(rhi_handle_valid(fbo.fb) && rhi_handle_valid(fbo.color_tex) &&
                rhi_handle_valid(fbo.depth_tex) && used_after == used_before &&
                pending_counts().one_shots == 1u &&
                after.one_shot_commit == before.one_shot_commit,
                "offscreen non-lost reclaim failure released the aggregate",
                &failures);
    if (!rhi_handle_valid(fbo.fb)) {
        /* The old path has freed commit_context; this idle is the intentional
         * RED/ASan use-after-free probe. */
        (void)rhi_device_idle(fixture.device);
        fixture_destroy(&fixture);
        return failures;
    }
    rhi_offscreen_fbo_destroy(fixture.device, &fbo);
    expect_true(!rhi_handle_valid(fbo.fb) && pending_counts().one_shots == 0u &&
                test_counts().one_shot_commit == before.one_shot_commit + 1u,
                "offscreen retry did not commit and destroy exactly once", &failures);
    u64 committed = test_counts().one_shot_commit;
    expect_true(rhi_device_idle(fixture.device) &&
                test_counts().one_shot_commit == committed,
                "offscreen post-destroy idle committed a dangling callback",
                &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_mrt_pending_destroy_retry(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-mrt-pending-destroy");
    if (created != 0) return created;
    RHIFormat formats[2] = {
        RHI_FORMAT_R8G8B8A8_UNORM, RHI_FORMAT_R8G8B8A8_UNORM
    };
    RHIMRTFBO fbo = rhi_mrt_fbo_create(fixture.device, 8u, 8u, formats, 2u);
    expect_true(rhi_handle_valid(fbo.fb) && rhi_handle_valid(fbo.color_tex[0]),
                "MRT pending destroy setup failed", &failures);
    if (!rhi_handle_valid(fbo.fb)) return failures;
    prepare_texture_general_for_commit(fixture.device, fbo.color_tex[0], &failures);
    if (failures != 0) return failures;
    RHIVkTestCounts before = test_counts();
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_texture_transition_to_read(fixture.device, fbo.color_tex[0]);
    expect_true(pending_counts().one_shots == 1u &&
                test_counts().one_shot_commit == before.one_shot_commit,
                "MRT transition did not remain uncommitted", &failures);
    u32 used_before = 0u, capacity = 0u;
    rhi_device_resource_usage(fixture.device, &used_before, &capacity);
    rhi_vk_set_fence_wait_result_for_test(VK_ERROR_OUT_OF_HOST_MEMORY);
    rhi_mrt_fbo_destroy(fixture.device, &fbo);
    rhi_vk_set_fence_wait_result_for_test(VK_SUCCESS);
    u32 used_after = 0u;
    rhi_device_resource_usage(fixture.device, &used_after, &capacity);
    RHIVkTestCounts after = test_counts();
    expect_true(rhi_handle_valid(fbo.fb) && rhi_handle_valid(fbo.color_tex[0]) &&
                rhi_handle_valid(fbo.color_tex[1]) && rhi_handle_valid(fbo.depth_tex) &&
                used_after == used_before && pending_counts().one_shots == 1u &&
                after.one_shot_commit == before.one_shot_commit,
                "MRT non-lost reclaim failure released the aggregate", &failures);
    if (!rhi_handle_valid(fbo.fb)) {
        (void)rhi_device_idle(fixture.device);
        fixture_destroy(&fixture);
        return failures;
    }
    rhi_mrt_fbo_destroy(fixture.device, &fbo);
    expect_true(!rhi_handle_valid(fbo.fb) && pending_counts().one_shots == 0u &&
                test_counts().one_shot_commit == before.one_shot_commit + 1u,
                "MRT retry did not commit and destroy exactly once", &failures);
    u64 committed = test_counts().one_shot_commit;
    expect_true(rhi_device_idle(fixture.device) &&
                test_counts().one_shot_commit == committed,
                "MRT post-destroy idle committed a dangling callback", &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static void expect_attachment_destroy_count(RHIVkTestCounts before, u32 views,
                                            u32 memories, int *failures) {
    RHIVkTestCounts after = test_counts();
    expect_true(after.image_view_destroy == before.image_view_destroy + views &&
                after.memory_free == before.memory_free + memories,
                "attachment/aggregate alias was destroyed more than once", failures);
}

static void finish_attachment_reclaim(Fixture *fixture, int *failures) {
    static const char source[] =
        "#version 460\nlayout(local_size_x = 1) in;\nvoid main() {}\n";
    RHIShader shader = rhi_shader_create_compute(fixture->device, source, sizeof(source) - 1u);
    RHIPipelineDesc desc = {0};
    desc.is_compute = true;
    desc.frag = shader;
    RHIPipeline pipeline = rhi_pipeline_create(fixture->device, &desc);
    expect_true(rhi_handle_valid(shader) && rhi_handle_valid(pipeline),
                "attachment reclaim compute setup failed", failures);
    for (u32 i = 0u; i < 2u; ++i) {
        RHICmdBuffer *cmd = begin_frame(fixture->device, failures);
        if (cmd != NULL) {
            rhi_cmd_bind_pipeline(cmd, pipeline);
            rhi_cmd_dispatch(cmd, 1u, 1u, 1u);
            end_frame(fixture->device, failures);
            expect_true(rhi_present_ex(fixture->device) == RHI_RESULT_OK,
                        "attachment reclaim present failed", failures);
        }
    }
    if (rhi_handle_valid(pipeline)) rhi_pipeline_destroy(fixture->device, pipeline);
    if (rhi_handle_valid(shader)) rhi_shader_destroy(fixture->device, shader);
    expect_true(rhi_device_idle(fixture->device), "attachment reclaim idle failed", failures);
    RHICmdBuffer *final_cmd = begin_frame(fixture->device, failures);
    if (final_cmd != NULL) {
        end_frame(fixture->device, failures);
        expect_true(rhi_present_ex(fixture->device) == RHI_RESULT_OK,
                    "attachment reclaim final present failed", failures);
    }
    expect_true(rhi_device_idle(fixture->device), "attachment reclaim final idle failed", failures);
}

static int case_shadow_attachment_first_destroy(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-shadow-attachment-first-destroy");
    if (created != 0) return created;
    RHIShadowMap sm = rhi_shadow_map_create(fixture.device, 8u, 8u);
    expect_true(rhi_handle_valid(sm.fbo), "shadow attachment setup failed", &failures);
    finish_attachment_reclaim(&fixture, &failures);
    RHIVkTestCounts before = test_counts();
    if (rhi_handle_valid(sm.fbo)) {
        expect_true(rhi_device_idle(fixture.device), "shadow attachment idle failed", &failures);
        rhi_texture_destroy(fixture.device, sm.depth_tex);
        rhi_shadow_map_destroy(fixture.device, &sm);
        finish_attachment_reclaim(&fixture, &failures);
    }
    expect_attachment_destroy_count(before, 1u, 1u, &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_offscreen_attachment_first_destroy(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-offscreen-attachment-first-destroy");
    if (created != 0) return created;
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create(fixture.device, 8u, 8u);
    expect_true(rhi_handle_valid(fbo.fb), "offscreen attachment setup failed", &failures);
    finish_attachment_reclaim(&fixture, &failures);
    RHIVkTestCounts before = test_counts();
    if (rhi_handle_valid(fbo.fb)) {
        expect_true(rhi_device_idle(fixture.device), "offscreen attachment idle failed", &failures);
        expect_true(rhi_handle_valid(fbo.depth_tex), "offscreen depth handle is invalid", &failures);
        rhi_texture_destroy(fixture.device, fbo.color_tex);
        rhi_texture_destroy(fixture.device, fbo.depth_tex);
        rhi_offscreen_fbo_destroy(fixture.device, &fbo);
        finish_attachment_reclaim(&fixture, &failures);
        expect_attachment_destroy_count(before, 2u, 2u, &failures);
    }
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_mrt_attachment_first_destroy(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-mrt-attachment-first-destroy");
    if (created != 0) return created;
    RHIFormat formats[2] = {
        RHI_FORMAT_R8G8B8A8_UNORM, RHI_FORMAT_R8G8B8A8_UNORM
    };
    RHIMRTFBO fbo = rhi_mrt_fbo_create(fixture.device, 8u, 8u, formats, 2u);
    expect_true(rhi_handle_valid(fbo.fb), "MRT attachment setup failed", &failures);
    finish_attachment_reclaim(&fixture, &failures);
    RHIVkTestCounts before = test_counts();
    if (rhi_handle_valid(fbo.fb)) {
        expect_true(rhi_device_idle(fixture.device), "MRT attachment idle failed", &failures);
        rhi_texture_destroy(fixture.device, fbo.color_tex[0]);
        rhi_texture_destroy(fixture.device, fbo.depth_tex);
        rhi_mrt_fbo_destroy(fixture.device, &fbo);
        finish_attachment_reclaim(&fixture, &failures);
    }
    expect_attachment_destroy_count(before, 3u, 3u, &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

static int case_cubemap_depth_attachment_first_destroy(void) {
    Fixture fixture;
    int failures = 0;
    int created = fixture_create(&fixture, "rhi-cubemap-depth-attachment-first-destroy");
    if (created != 0) return created;
    RHICubemapDepthFBO fbo = rhi_cubemap_depth_fbo_create(fixture.device, 8u);
    expect_true(rhi_handle_valid(fbo.fb), "cubemap depth attachment setup failed", &failures);
    finish_attachment_reclaim(&fixture, &failures);
    RHIVkTestCounts before = test_counts();
    if (rhi_handle_valid(fbo.fb)) {
        expect_true(rhi_device_idle(fixture.device), "cubemap attachment idle failed", &failures);
        rhi_texture_destroy(fixture.device, fbo.depth_tex);
        rhi_cubemap_depth_fbo_destroy(fixture.device, &fbo);
        finish_attachment_reclaim(&fixture, &failures);
    }
    expect_attachment_destroy_count(before, 7u, 1u, &failures);
    fixture_destroy(&fixture);
    expect_zero_live_resources(&failures);
    return failures;
}

typedef int (*CaseFn)(void);
typedef struct {
    const char *name;
    CaseFn run;
} TestCase;

int main(int argc, char **argv) {
#ifndef ENGINE_VULKAN
    (void)argc;
    (void)argv;
    return 77;
#else
    static const TestCase cases[] = {
        { "present", case_present },
        { "acquire", case_acquire },
        { "end", case_end },
        { "destroy_device_wait", case_destroy_device_wait },
        { "destroy_frame_wait", case_destroy_frame_wait },
        { "layout_submit", case_layout_submit },
        { "buffer_wait_retry", case_buffer_wait_retry },
        { "mip_wait_retry", case_mip_wait_retry },
        { "destroy_device_wait_retry", case_destroy_device_wait_retry },
        { "destroy_frame_wait_retry", case_destroy_frame_wait_retry },
        { "destroy_mip_retry_next_device", case_destroy_mip_retry_next_device },
        { "texture_upload_wait_retry", case_texture_upload_wait_retry },
        { "texture_layout_wait_retry", case_texture_layout_wait_retry },
        { "texture_sync_wait_retry", case_texture_sync_wait_retry },
        { "buffer_upload_queue_wait_retry", case_buffer_upload_queue_wait_retry },
        { "buffer_download_queue_wait_retry", case_buffer_download_queue_wait_retry },
        { "cubemap_create_wait_retry", case_cubemap_create_wait_retry },
        { "transition_wait_retry", case_transition_wait_retry },
        { "screenshot_queue_wait_retry", case_screenshot_queue_wait_retry },
        { "cubemap_destroy_retry", case_cubemap_destroy_retry },
        { "aux_destroy_retry", case_aux_destroy_retry },
        { "retire_oom_wait_retry", case_retire_oom_wait_retry },
        { "transition_commit_retry", case_transition_commit_retry },
        { "retire_fallback_fifo", case_retire_fallback_fifo },
        { "retire_oom_recording", case_retire_oom_recording },
        { "layout_submit_wait_retry", case_layout_submit_wait_retry },
        { "offscreen_pending_destroy_retry", case_offscreen_pending_destroy_retry },
        { "mrt_pending_destroy_retry", case_mrt_pending_destroy_retry },
        { "shadow_attachment_first_destroy", case_shadow_attachment_first_destroy },
        { "offscreen_attachment_first_destroy", case_offscreen_attachment_first_destroy },
        { "mrt_attachment_first_destroy", case_mrt_attachment_first_destroy },
        { "cubemap_depth_attachment_first_destroy", case_cubemap_depth_attachment_first_destroy },
    };
    const char *selected = argc > 1 ? argv[1] : NULL;
    int failures = 0;
    int ran = 0;
    int skipped = 0;
    int matched = 0;
    for (u32 i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (selected != NULL && strcmp(selected, cases[i].name) != 0) continue;
        ++matched;
        int result = cases[i].run();
        if (result == 77) {
            ++skipped;
            continue;
        }
        ++ran;
        failures += result;
        fprintf(stderr, "CASE %s: %d failure(s)\n", cases[i].name, result);
        if (result != 0) break;
    }
    if (selected != NULL && matched == 0) return 2;
    if (failures != 0 || (ran != 0 && skipped != 0)) return 1;
    return ran == 0 ? 77 : 0;
#endif
}
