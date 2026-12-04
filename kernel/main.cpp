#include <nord/types.hpp>
#include <nord/limine.hpp>
#include <arch/x86_64/io.hpp>
#include <arch/x86_64/cpu/fpu.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/cpu/idt.hpp>
#include <arch/x86_64/cpu/isr.hpp>
#include <arch/x86_64/cpu/nx.hpp>
#include <arch/x86_64/cpu/pic.hpp>
#include <arch/x86_64/cpu/scheduler.hpp>
#include <arch/x86_64/cpu/syscall.hpp>
#include <arch/x86_64/dev/serial.hpp>
#include <arch/x86_64/dev/keyboard.hpp>
#include <arch/x86_64/dev/timer.hpp>
#include <drivers/video/framebuffer.hpp>
#include <mm/pmm.hpp>
#include <mm/heap.hpp>
#include <mm/address_space.hpp>
#include <mm/elf_loader.hpp>
#include <lib/print.hpp>
#include <process/process.hpp>
#include <shell/custom_shell.hpp>
#include <fs/nvmfs.hpp>
#include <ipc/ipc.hpp>
#include <storage/persistence.hpp>

using namespace nord;

static u64 g_worker_iterations;

using InitFn = void (*)();
extern "C" {
extern InitFn __init_array_start[];
extern InitFn __init_array_end[];
}

static void run_global_constructors() {
    for (InitFn* fn = __init_array_start; fn < __init_array_end; ++fn) {
        if (*fn) (*fn)();
    }
}

static void shell_task() {
    shell::custom_shell_run();
}

static void worker_task() {
    for (;;) __atomic_add_fetch(&g_worker_iterations, 1, __ATOMIC_RELAXED);
}

namespace {
LIMINE_REQ volatile limine::MemmapRequest        g_memmap  = { LIMINE_MEMMAP_REQUEST, 0, nullptr };
LIMINE_REQ volatile limine::HhdmRequest          g_hhdm    = { LIMINE_HHDM_REQUEST, 0, nullptr };
LIMINE_REQ volatile limine::FramebufferRequest   g_fb      = { LIMINE_FRAMEBUFFER_REQUEST, 0, nullptr };
LIMINE_REQ volatile limine::KernelAddressRequest g_kaddr   = { LIMINE_KERNEL_ADDRESS_REQUEST, 0, nullptr };
LIMINE_REQ volatile limine::RsdpRequest          g_rsdp    = { LIMINE_RSDP_REQUEST, 0, nullptr };
}

static const char* BANNER =
    "\n"
    "   ____   ___   _   _  ____  \n"
    "  / ___| / _ \\ | \\ | ||  _ \\ \n"
    " | |    | | | ||  \\| || | | |\n"
    " | |___ | |_| || |\\  || |_| |\n"
    "  \\____| \\___/ |_| \\_||____/ \n"
    "\n C.O.N.D.R. x86_64 kernel booting...\n\n";

static void test_subsystems() {
    void* a = mm::heap::kmalloc(128);
    void* b = mm::heap::kmalloc(4096);
    kprintf("[test] kmalloc(128) = %p, kmalloc(4096) = %p\n", a, b);
    mm::heap::kfree(a);
    mm::heap::kfree(b);

    u64 used, cap;
    mm::heap::stats(used, cap);
    kprintf("[test] heap: %lu of %lu bytes used\n", used, cap);

    kprintf("[test] triggering int3...\n");
    asm volatile("int3");
    kprintf("[test] returned from handler; IDT is working\n");
}

static void on_breakpoint(arch::Registers* r) {
    kprintf("[isr] breakpoint @ %p\n", (void*)r->rip);
}

extern "C" [[noreturn]] void kernel_main() {
    arch::serial::init();
    log_add_sink(arch::serial::putc);
    kprintf("%s", BANNER);

    run_global_constructors();

    if (!g_hhdm.response)   panic("bootloader did not provide HHDM");
    if (!g_memmap.response) panic("bootloader did not provide a memory map");

    if (g_kaddr.response) {
        kprintf("[boot] kernel: phys %p, virt %p\n",
                (void*)g_kaddr.response->physical_base,
                (void*)g_kaddr.response->virtual_base);
    }
    kprintf("[boot] HHDM offset = %p\n", (void*)g_hhdm.response->offset);
    kprintf("[boot] ACPI RSDP = %p\n", g_rsdp.response ? g_rsdp.response->address : nullptr);

    arch::gdt::init();
    arch::idt::init();
    arch::fpu::init();
    kprintf("[cpu] SYSCALL/SYSRET %s\n", arch::syscall::init() ? "enabled" : "unsupported");
    kprintf("[cpu] NX %s\n", arch::init_nx() ? "enabled" : "unsupported");
    arch::pic::init();
    arch::idt::set_handler(2, arch::handle_nmi);
    arch::idt::set_handler(3, on_breakpoint);
    arch::idt::allow_user(0x80);

    mm::pmm::init(g_memmap.response, g_hhdm.response->offset);
    mm::heap::init();
    mm::address_space::set_kernel_root(arch::read_cr3() & 0x000FFFFFFFFFF000ULL);
    nvmfs::init();
    ipc::init();

    if (g_fb.response && g_fb.response->framebuffer_count > 0) {
        if (video::init(g_fb.response->framebuffers[0])) {
            video::console_init();
            log_add_sink(video::console_putc);
            kprintf("C.O.N.D.R. framebuffer console\n");
        }
    } else {
        kprintf("[fb] framebuffer unavailable\n");
    }

    arch::timer::init();
    arch::keyboard::init();
    arch::pic::unmask(0);
    arch::pic::unmask(1);
    arch::sti();
    storage::persistence::init();
    process::install_builtins();

    test_subsystems();

    arch::scheduler::Config scheduler_config;
    scheduler_config.initial_capacity = 8;
    scheduler_config.tasks_per_slab = 8;
    scheduler_config.stack_size = 16 * 1024;
    arch::scheduler::configure(scheduler_config);
    arch::scheduler::init();
    u32 shell_id;
    u32 worker_id;
    u32 user_id;

    if (!arch::scheduler::create("shell", shell_task, shell_id)) panic("scheduler: cannot create shell task");
    if (!arch::scheduler::create("worker", worker_task, worker_id)) panic("scheduler: cannot create worker task");

    mm::address_space::AddressSpace user_space{};
    if (!mm::address_space::create(user_space)) panic("vm: user PML4 slot unavailable");
    kprintf("[vm] user PML4 slot=%u base=%p\n", user_space.pml4_index,
            reinterpret_cast<void*>(user_space.user_base));
    u64 user_entry;
    u64 user_stack;
    if (!mm::elf_loader::load_demo(user_space, user_entry, user_stack)) {
        mm::address_space::destroy(user_space);
        panic("elf: failed to load user demo");
    }
    if (!arch::scheduler::create_user("user-elf", user_space, user_entry, user_stack, user_id)) {
        mm::address_space::destroy(user_space);
        panic("scheduler: cannot create user task");
    }
    kprintf("\n[boot] initialization complete. Starting scheduler.\n");
    arch::scheduler::run();
}