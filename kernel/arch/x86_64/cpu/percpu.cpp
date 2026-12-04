#include <arch/x86_64/cpu/percpu.hpp>

namespace nord::arch::cpu {

PerCpu g_cpu0{};

static_assert(__builtin_offsetof(PerCpu, syscall_user_rsp) == 0);
static_assert(__builtin_offsetof(PerCpu, syscall_stack_top) == 8);
static_assert(__builtin_offsetof(PerCpu, nmi_probe) == 16);

PerCpu& current() {
    return g_cpu0;
}

PerCpu& at(usize index) {
    (void)index;
    return g_cpu0;
}

usize count() {
    return MAX_CPUS;
}

}
