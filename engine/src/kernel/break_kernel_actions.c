#include <kernel/break_kernel_internal.h>

BreakKernelError break_kernel_bind_actions(BreakKernel *kernel,
                                           const BreakKernelActionDesc *actions, u32 count) {
    if (!kernel || (count > 0u && !actions)) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    return break_kernel_action_map_bind(kernel->action_map, actions, count);
}

BreakKernelError break_kernel_eval_actions(BreakKernel *kernel, const InputState *input,
                                           BreakKernelActionValue *out, u32 cap) {
    if (!kernel || !input || (cap > 0u && !out)) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    return break_kernel_action_map_eval(kernel->action_map, input, out, cap);
}
