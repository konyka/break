# QNX P8 wiring contract for the CPU readback -> Screen post path in
# rhi_vk.c: the post runs before vkQueuePresentKHR, the present outcome is
# merged by severity, the readback waits are bounded and the module is
# compiled into the QNX Vulkan backend.
foreach(required_var RHI_VK_SOURCE ENGINE_CMAKE)
    if(NOT DEFINED ${required_var})
        message(FATAL_ERROR "${required_var} is required")
    endif()
endforeach()

file(READ "${RHI_VK_SOURCE}" vk_text)
file(READ "${ENGINE_CMAKE}" cmake_text)

foreach(token
        "#include <rhi/rhi_vk_present_recovery.h>"
        "#include <rhi/rhi_vk_screen_post.h>"
        "platform_vk_screen_post_requested()"
        "rhi_vk_screen_post_init("
        "rhi_vk_screen_post_shutdown("
        "rhi_vk_present_classify("
        "rhi_vk_present_merge("
        "rhi_vk_present_needs_recreate("
        "rhi_vk_screen_readback_status("
        "VK_SCREEN_READBACK_TIMEOUT_NS"
        "_Static_assert(VK_SUBOPTIMAL_KHR == 1000001003"
        "_Static_assert(VK_TIMEOUT == 2"
        "rhi_vk_screen_pixel_layout("
        "rhi_vk_screen_convert_pixels("
        "rhi_vk_present_wait_source("
        "rhi_vk_present_wait_index("
        "VK_RETIRE_PRESENT(vk, VK_OBJECT_TYPE_SEMAPHORE, vk->readback_semaphores[i])"
        "vk->readback_semaphores[vk->image_index]"
        "screen_post_result != vk->screen_post_last_result")
    string(FIND "${vk_text}" "${token}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "rhi_vk.c missing Screen post wiring: ${token}")
    endif()
endforeach()

string(FIND "${vk_text}" "void rhi_present(RHIDevice *dev) {" present_begin)
if(present_begin EQUAL -1)
    message(FATAL_ERROR "rhi_present not found")
endif()
string(SUBSTRING "${vk_text}" ${present_begin} -1 present_text)
string(FIND "${present_text}" "\n}\n" present_end)
string(SUBSTRING "${present_text}" 0 ${present_end} present_text)
string(FIND "${present_text}" "rhi_vk_screen_post_present(" post_offset)
string(FIND "${present_text}" "vkQueuePresentKHR(" queue_present_offset)
if(post_offset EQUAL -1 OR queue_present_offset EQUAL -1 OR
   NOT post_offset LESS queue_present_offset)
    message(FATAL_ERROR
        "rhi_present must post to Screen before vkQueuePresentKHR and still present")
endif()
string(FIND "${present_text}" "return;" early_return)
string(FIND "${present_text}" "rhi_vk_screen_post_present(" first_post)
string(SUBSTRING "${present_text}" ${first_post} -1 after_post)
string(FIND "${after_post}" "return;" return_after_post)
if(NOT return_after_post EQUAL -1)
    message(FATAL_ERROR
        "rhi_present must not return early after a Screen post failure")
endif()

string(FIND "${vk_text}" "static RHIVkScreenReadbackStatus vk_screen_readback(" rb_begin)
if(rb_begin EQUAL -1)
    message(FATAL_ERROR "vk_screen_readback not found")
endif()
string(SUBSTRING "${vk_text}" ${rb_begin} -1 rb_text)
string(FIND "${rb_text}" "\n}\n" rb_end)
string(SUBSTRING "${rb_text}" 0 ${rb_end} rb_text)
foreach(forbidden "UINT64_MAX" "vkDeviceWaitIdle" "vkQueueWaitIdle" "vk_wait_fence(")
    string(FIND "${rb_text}" "${forbidden}" bad)
    if(NOT bad EQUAL -1)
        message(FATAL_ERROR "Screen readback must use bounded waits, found ${forbidden}")
    endif()
endforeach()

# One readback-done semaphore per swapchain image, owned by the swapchain:
# the readback resources (buffer/fence/command buffer) never own one.
string(FIND "${vk_text}" "static void vk_screen_readback_release(" rel_begin)
string(SUBSTRING "${vk_text}" ${rel_begin} -1 rel_text)
string(FIND "${rel_text}" "\n}\n" rel_end)
string(SUBSTRING "${rel_text}" 0 ${rel_end} rel_text)
string(FIND "${rel_text}" "vkDestroySemaphore" rel_sem)
if(NOT rel_sem EQUAL -1)
    message(FATAL_ERROR "readback release must not destroy a present-wait semaphore")
endif()
string(FIND "${vk_text}" "static VkResult vk_screen_readback_prepare(" prep_begin)
string(SUBSTRING "${vk_text}" ${prep_begin} -1 prep_text)
string(FIND "${prep_text}" "\n}\n" prep_end)
string(SUBSTRING "${prep_text}" 0 ${prep_end} prep_text)
foreach(forbidden "vkCreateSemaphore" "vkDestroySemaphore")
    string(FIND "${prep_text}" "${forbidden}" bad)
    if(NOT bad EQUAL -1)
        message(FATAL_ERROR "readback prepare must not manage semaphores: ${forbidden}")
    endif()
endforeach()

# Barrier chain: the layout barrier starts at the semaphore wait stage
# (TRANSFER, no source access) and the copy is made host-visible.
foreach(token
        "barrier.srcAccessMask = 0;"
        "vkCmdPipelineBarrier(vk->screen_readback.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,\n                         VK_PIPELINE_STAGE_TRANSFER_BIT,"
        "VK_ACCESS_HOST_READ_BIT"
        "VK_PIPELINE_STAGE_HOST_BIT")
    string(FIND "${rb_text}" "${token}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Screen readback barrier missing: ${token}")
    endif()
endforeach()
string(FIND "${rb_text}" "VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT" color_stage)
if(NOT color_stage EQUAL -1)
    message(FATAL_ERROR
        "Screen readback layout barrier must chain with the TRANSFER semaphore wait stage")
endif()

string(FIND "${cmake_text}" "target_sources(engine_rhi_vulkan PRIVATE src/rhi/rhi_vk_screen_post.c)" src_offset)
if(src_offset EQUAL -1)
    message(FATAL_ERROR "engine_rhi_vulkan must compile rhi_vk_screen_post.c on QNX")
endif()

# rhi_screenshot (shared path) makes its copy host-visible before mapping.
string(FIND "${vk_text}" "bool rhi_screenshot(RHIDevice *dev," shot_begin)
if(shot_begin EQUAL -1)
    message(FATAL_ERROR "rhi_screenshot not found")
endif()
string(SUBSTRING "${vk_text}" ${shot_begin} -1 shot_text)
string(FIND "${shot_text}" "\n}\n" shot_end)
string(SUBSTRING "${shot_text}" 0 ${shot_end} shot_text)
foreach(token "VK_ACCESS_HOST_READ_BIT" "VK_PIPELINE_STAGE_HOST_BIT")
    string(FIND "${shot_text}" "${token}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "rhi_screenshot readback barrier missing: ${token}")
    endif()
endforeach()
