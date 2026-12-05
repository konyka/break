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
        "_Static_assert(VK_TIMEOUT == 2")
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

string(FIND "${cmake_text}" "target_sources(engine_rhi_vulkan PRIVATE src/rhi/rhi_vk_screen_post.c)" src_offset)
if(src_offset EQUAL -1)
    message(FATAL_ERROR "engine_rhi_vulkan must compile rhi_vk_screen_post.c on QNX")
endif()
