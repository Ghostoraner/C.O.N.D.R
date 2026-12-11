#include <test/test.hpp>
#include <arch/x86_64/dev/keyboard.hpp>
#include <arch/x86_64/dev/timer.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/cpu/isr.hpp>
#include <arch/x86_64/cpu/nx.hpp>
#include <arch/x86_64/cpu/percpu.hpp>
#include <arch/x86_64/cpu/syscall.hpp>
#include <arch/x86_64/cpu/scheduler.hpp>
#include <fs/fd.hpp>
#include <fs/nvmfs.hpp>
#include <nord/errno.hpp>
#include <ipc/ipc.hpp>
#include <lib/print.hpp>
#include <lib/string.hpp>
#include <mm/address_space.hpp>
#include <mm/heap.hpp>
#include <mm/pmm.hpp>
#include <mm/task_stack.hpp>
#include <process/process.hpp>
#include <process/signals.hpp>
#include <storage/persistence.hpp>

namespace nord::test {

// Static global variables
static bool g_tests_registered = false;
static usize g_test_count = 0;
static TestInfo g_tests[72];

bool TestSuite::register_test(const char* name, usize iterations, bool (*fn)(usize)) {
    if (g_tests_registered) return false;
    if (g_test_count >= sizeof(g_tests) / sizeof(g_tests[0])) return false;
    TestInfo& info = g_tests[g_test_count];
    info.name = name;
    info.iterations = iterations;
    info.fn = fn;
    info.result = TestResult::skipped;
    info.failures = 0;
    info.total_checks = 0;
    g_test_count++;
    return true;
}

bool TestSuite::run_all() {
    if (g_test_count == 0) return true;
    bool all_passed = true;
    for (usize i = 0; i < g_test_count; ++i) {
        TestInfo& info = g_tests[i];
        info.result = TestResult::passed;
        info.failures = 0;
        info.total_checks = 0;

        kprintf("[test] %s (iter: %u) ... ", info.name, info.iterations);

        for (usize iter = 0; iter < info.iterations; ++iter) {
            if (!info.fn(iter)) {
                info.result = TestResult::failed;
                info.failures++;
                all_passed = false;
                break;
            }
            info.total_checks++;
        }

        if (info.result == TestResult::passed) {
            kprintf("PASSED\n");
        } else {
            kprintf("FAILED\n");
        }
    }
    return all_passed;
}

const TestInfo* TestSuite::get_results() { return g_tests; }
usize TestSuite::get_count() { return g_test_count; }

static bool memory_heap_allocate_deallocate(usize) {
    void* p1 = mm::heap::kmalloc(64);
    if (!p1) return false;
    mm::heap::kfree(p1);
    void* p2 = mm::heap::kmalloc(4096);
    if (!p2) return false;
    mm::heap::kfree(p2);
    return true;
}

static bool memory_pmm_allocate_page(usize) {
    paddr_t p = mm::pmm::alloc_page();
    if (!p) return false;
    mm::pmm::free_page(p);
    return true;
}

static bool memory_pmm_boundaries(usize) {
    if (mm::pmm::alloc_pages(0) != 0) return false;

    const u64 before = mm::pmm::used_bytes();
    const paddr_t pages = mm::pmm::alloc_pages(4);
    if (!pages || (pages & (PAGE_SIZE - 1))) return false;
    for (usize i = 0; i < 4; ++i) {
        auto* page = mm::pmm::phys_to_virt<volatile u64>(pages + i * PAGE_SIZE);
        const u64 pattern = 0xA5A5A5A500000000ULL | i;
        *page = pattern;
        if (*page != pattern) {
            mm::pmm::free_pages(pages, 4);
            return false;
        }
    }
    mm::pmm::free_pages(pages, 4);
    if (mm::pmm::used_bytes() != before) return false;

    if (mm::pmm::alloc_pages(~static_cast<usize>(0))) return false;
    return mm::pmm::used_bytes() == before;
}

static bool memory_heap_boundaries(usize) {
    if (mm::heap::kmalloc(0)) return false;
    if (mm::heap::kmalloc(~static_cast<usize>(0))) return false;
    if (mm::heap::kmalloc(~static_cast<usize>(0) - 1)) return false;
    if (mm::heap::kmalloc(~static_cast<usize>(0) - 15)) return false;
    if (mm::heap::kcalloc(~static_cast<usize>(0) / 2 + 1, 2)) return false;

    u64 used_before = 0;
    u64 capacity = 0;
    mm::heap::stats(used_before, capacity);

    void* small = mm::heap::kmalloc(1);
    void* block = mm::heap::kmalloc(1024);
    void* grown = mm::heap::krealloc(nullptr, 32);
    if (!small || !block || !grown) {
        mm::heap::kfree(small);
        mm::heap::kfree(block);
        mm::heap::kfree(grown);
        return false;
    }
    memset(small, 0xA5, 1);
    memset(block, 0x5A, 1024);
    if (mm::heap::krealloc(grown, 0)) {
        mm::heap::kfree(small);
        mm::heap::kfree(block);
        return false;
    }
    mm::heap::kfree(small);
    mm::heap::kfree(block);

    u64 used_after = 0;
    u64 capacity_after = 0;
    mm::heap::stats(used_after, capacity_after);
    return used_after == used_before && capacity_after >= capacity;
}

static bool ipc_queue_boundaries(usize) {
    u32 checks = 0;
    ipc::Error error;
    return ipc::selftest(checks, error) && checks >= 17;
}

static bool nvmfs_snapshot_corruption(usize) {
    static constexpr char probe_name[] = "snapshot-corruption-probe";
    static constexpr char probe_data[] = "snapshot-corruption-data";
    nvmfs::NodeId id = 0;
    nvmfs::Error error;
    if (!nvmfs::create(nvmfs::NodeType::file, probe_name, 0, id, error)) return false;
    bool ok = nvmfs::write(id, probe_data, sizeof(probe_data) - 1, false, error);

    usize capacity = 0;
    if (!nvmfs::snapshot_size(capacity)) ok = false;
    auto* snapshot = ok ? static_cast<u8*>(mm::heap::kmalloc(capacity)) : nullptr;
    auto* copy = ok ? static_cast<u8*>(mm::heap::kmalloc(capacity)) : nullptr;
    usize size = 0;
    if (!snapshot || !copy || !nvmfs::serialize(snapshot, capacity, size)
        || size < 32) ok = false;

    if (ok && !nvmfs::deserialize(snapshot, size)) ok = false;

    if (ok) {
        const usize offsets[] = {0, 4, 8, 12, 16};
        for (usize i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
            memcpy(copy, snapshot, size);
            copy[offsets[i]] ^= 0xFF;
            if (nvmfs::deserialize(copy, size)) { ok = false; break; }
        }
    }
    if (ok && nvmfs::deserialize(snapshot, size - 1)) ok = false;

    if (ok) {
        nvmfs::Lock guard;
        nvmfs::NodeInfo node{};
        ok = nvmfs::find(id, node) && node.stream_size == sizeof(probe_data) - 1
            && memcmp(node.stream, probe_data, sizeof(probe_data) - 1) == 0;
    }

    mm::heap::kfree(snapshot);
    mm::heap::kfree(copy);
    nvmfs::erase(id, error);
    return ok;
}

static bool storage_snapshot_corruption(usize) {
    u32 checks = 0;
    return nord::storage::persistence::selftest(checks) && checks >= 5;
}

static bool memory_address_space_create(usize) {
    mm::address_space::AddressSpace space;
    if (!mm::address_space::create(space)) return false;
    const paddr_t physical = mm::pmm::alloc_page();
    if (!physical) {
        mm::address_space::destroy(space);
        return false;
    }
    if (!mm::address_space::map_page(space, space.user_base + 0x1000, physical, true)) {
        mm::pmm::free_page(physical);
        mm::address_space::destroy(space);
        return false;
    }
    mm::address_space::destroy(space);
    return true;
}

static bool scheduler_switch_count(usize) {
    return nord::arch::scheduler::count() != 0;
}

namespace {

constexpr usize MANY_TASK_COUNT = 20;
volatile u64 g_many_task_done;

void many_task_run() {
    __atomic_add_fetch(&g_many_task_done, 1, __ATOMIC_RELAXED);
    nord::arch::scheduler::exit_current(0);
}

} // namespace

static bool scheduler_many_tasks(usize) {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::yield;

    if (current_id() == 0) return true;
    g_many_task_done = 0;

    u32 ids[MANY_TASK_COUNT]{};
    usize created = 0;
    while (created < MANY_TASK_COUNT) {
        u32 id = 0;
        if (!create("many-task", &many_task_run, id)) break;
        ids[created++] = id;
    }

    bool ok = created == MANY_TASK_COUNT;
    ok = ok && nord::arch::scheduler::capacity() >= created;
    ok = ok && nord::arch::scheduler::slab_capacity() >= created;
    for (u64 spin = 0; spin < 1000000 && g_many_task_done < created; ++spin) yield();
    ok = ok && g_many_task_done == created;

    for (usize i = 0; i < created; ++i) {
        i32 status = -1;
        u32 child = 0;
        if (!nord::arch::scheduler::wait(static_cast<i32>(ids[i]), status, child)
            || child != ids[i] || status != 0) ok = false;
    }
    return ok;
}

namespace {

constexpr i32 LIFECYCLE_STATUS = 42;

void lifecycle_child() {
    nord::arch::scheduler::exit_current(LIFECYCLE_STATUS);
}

bool lifecycle_cycle(u64& pmm_after) {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::wait;

    u32 id = 0;
    if (!create("lifecycle-child", &lifecycle_child, id)) return false;
    i32 status = 0;
    u32 child = 0;
    if (!wait(static_cast<i32>(id), status, child)) return false;
    if (child != id || status != LIFECYCLE_STATUS) return false;
    pmm_after = mm::pmm::used_bytes();
    return true;
}

} // namespace

// A child exits with a status that wait() collects. Repeating the cycle must
// leave the task table and the page allocator at the same level, proving the
// PML4, pages and kernel stack were reclaimed.
static bool process_lifecycle(usize) {
    using nord::arch::scheduler::count;
    using nord::arch::scheduler::current_id;

    if (current_id() == 0) return true;
    const usize tasks_before = count();

    // The first cycle may grow the task table and stack page tables; take the
    // baseline after that warm-up so the measured cycles must be leak-free.
    u64 baseline = 0;
    u64 after_first = 0;
    u64 after_second = 0;
    if (!lifecycle_cycle(baseline)) return false;
    if (!lifecycle_cycle(after_first)) return false;
    if (!lifecycle_cycle(after_second)) return false;
    if (count() != tasks_before) return false;
    return baseline == after_first && after_first == after_second;
}

// spawn() loads an ELF stream from NVMFS and builds a System V initial stack.
// The args program prints argv/envp and exits with argc, so status == 3 proves
// the pointer arrays were laid out correctly. Repeated cycles must not leak
// physical pages.
static bool process_spawn_argv(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* argv[] = {"args", "hello", "world", nullptr};
    const char* envp[] = {"MODE=test", nullptr};

    u32 pid = 0;
    if (!process::spawn("args", argv, envp, pid) || !pid) return false;
    i32 status = -1;
    u32 child = 0;
    if (!wait(static_cast<i32>(pid), status, child) || child != pid || status != 3)
        return false;

    u32 missing = 0;
    if (process::spawn("no-such-elf", argv, envp, missing)) return false;

    const u64 baseline = mm::pmm::used_bytes();
    for (usize i = 0; i < 2; ++i) {
        if (!process::spawn("args", argv, envp, pid)) return false;
        if (!wait(static_cast<i32>(pid), status, child) || child != pid || status != 3)
            return false;
    }
    return mm::pmm::used_bytes() == baseline;
}

// The mem program exercises brk/mmap through the syscall and page-fault paths,
// including invalid flag/prot requests and bad user pointers. Repeating it
// proves that every user page, page table and kernel stack is reclaimed.
static bool process_spawn_mem(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* argv[] = {"mem", nullptr};
    const char* envp[] = {nullptr};

    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    if (!process::spawn("mem", argv, envp, pid) || !pid) return false;
    if (!wait(static_cast<i32>(pid), status, child) || child != pid || status != 0)
        return false;

    const u64 baseline = mm::pmm::used_bytes();
    for (usize i = 0; i < 2; ++i) {
        if (!process::spawn("mem", argv, envp, pid) || !pid) return false;
        status = -1;
        child = 0;
        if (!wait(static_cast<i32>(pid), status, child) || child != pid || status != 0)
            return false;
    }
    return mm::pmm::used_bytes() == baseline;
}

// Real Ring 3 execution attempts: PROT_EXEC must run, while instruction fetch
// from PROT_READ/PROT_NONE and a write to PROT_READ must fault. A faulting
// child exits with 128 + 14 and must not leak pages or take down the kernel.
static bool process_spawn_exec(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* envp[] = {nullptr};
    auto run = [&](const char* mode, i32 expected) -> bool {
        const char* argv[] = {"exec", mode, nullptr};
        u32 pid = 0;
        i32 status = -1;
        u32 child = 0;
        if (!process::spawn("exec", argv, envp, pid) || !pid) return false;
        if (!wait(static_cast<i32>(pid), status, child) || child != pid) return false;
        return status == expected;
    };

    if (!run("exec", 0)) return false;
    const u64 baseline = mm::pmm::used_bytes();
    if (!run("read", 128 + 14)) return false;
    if (!run("none", 128 + 14)) return false;
    if (!run("write", 128 + 14)) return false;
    if (!run("prnone", 128 + 14)) return false;
    if (!run("exec", 0)) return false;
    return mm::pmm::used_bytes() == baseline;
}

namespace {

constexpr u64 SLEEP_TEST_MS = 30;
volatile u64 g_sleep_start_tick;
volatile u64 g_sleep_wake_tick;

void sleep_test_task() {
    g_sleep_start_tick = nord::arch::timer::ticks();
    nord::arch::scheduler::sleep_ms(SLEEP_TEST_MS);
    g_sleep_wake_tick = nord::arch::timer::ticks();
    nord::arch::scheduler::exit_current(0);
}

} // namespace

// A child blocks in sleep_ms and must be woken by a later PIT tick rather than
// spinning. The parent sleeps past the deadline, then verifies both the
// observed tick gap and the child's collected exit status.
static bool scheduler_sleep_wake(usize) {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::sleep_ms;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    g_sleep_start_tick = 0;
    g_sleep_wake_tick = 0;

    u32 id = 0;
    if (!create("sleep-test", &sleep_test_task, id)) return false;
    sleep_ms(SLEEP_TEST_MS * 2 + 40);

    const u64 frequency = nord::arch::timer::frequency();
    const u64 minimum = frequency ? (SLEEP_TEST_MS * frequency) / 1000 : 1;
    bool ok = g_sleep_start_tick != 0
        && g_sleep_wake_tick >= g_sleep_start_tick + minimum;

    i32 status = -1;
    u32 child = 0;
    if (!wait(static_cast<i32>(id), status, child) || child != id || status != 0) ok = false;
    return ok;
}

namespace {

constexpr char IPC_BLOCK_SERVICE[] = "ipc-block-test";
constexpr u64 IPC_BLOCK_CLIENT_MS = 60;
volatile u64 g_ipc_block_ready;
volatile u64 g_ipc_block_go;
volatile u64 g_ipc_block_start_tick;
volatile u64 g_ipc_block_wake_tick;

void ipc_block_client() {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::exit_current;
    using nord::arch::scheduler::sleep_ms;
    using nord::arch::scheduler::yield;

    ipc::Handle handle = 0;
    ipc::Error error;
    bool connected = false;
    for (u64 spin = 0; spin < 200000 && !connected; ++spin) {
        connected = ipc::connect(current_id(), IPC_BLOCK_SERVICE, handle, error);
        if (!connected) yield();
    }
    if (!connected) exit_current(1);

    g_ipc_block_ready = 1;
    for (u64 spin = 0; spin < 200000 && !g_ipc_block_go; ++spin) yield();
    if (!g_ipc_block_go) exit_current(2);

    sleep_ms(IPC_BLOCK_CLIENT_MS);
    if (!ipc::send(current_id(), handle, "ping", 4, error)) exit_current(3);
    exit_current(0);
}

void ipc_block_server() {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::exit_current;
    using nord::arch::scheduler::wait;
    using nord::arch::scheduler::yield;

    const u32 self = current_id();
    nvmfs::NodeId node_id = 0;
    nvmfs::Error fs_error;
    if (!nvmfs::create(nvmfs::NodeType::service, IPC_BLOCK_SERVICE, 0, node_id, fs_error))
        exit_current(1);

    ipc::Handle listener = 0;
    ipc::Error error;
    if (!ipc::register_service(self, IPC_BLOCK_SERVICE, node_id, listener, error)) {
        nvmfs::erase(node_id, fs_error);
        exit_current(2);
    }

    g_ipc_block_ready = 0;
    g_ipc_block_go = 0;
    g_ipc_block_start_tick = 0;
    g_ipc_block_wake_tick = 0;

    u32 client_id = 0;
    if (!create("ipc-block-client", &ipc_block_client, client_id)) exit_current(3);

    for (u64 spin = 0; spin < 200000 && !g_ipc_block_ready; ++spin) yield();
    if (!g_ipc_block_ready) exit_current(4);

    ipc::Handle connection = 0;
    bool accepted = false;
    for (u64 spin = 0; spin < 200000 && !accepted; ++spin) {
        accepted = ipc::accept(self, listener, connection, error);
        if (!accepted) yield();
    }
    if (!accepted) exit_current(5);

    g_ipc_block_go = 1;
    g_ipc_block_start_tick = nord::arch::timer::ticks();
    ipc::Message message{};
    if (!ipc::receive_blocking(self, connection, message, error)) exit_current(6);
    g_ipc_block_wake_tick = nord::arch::timer::ticks();

    const u64 frequency = nord::arch::timer::frequency();
    const u64 minimum = frequency ? (2 * frequency) / 1000 + 1 : 1;
    bool ok = message.size == 4 && memcmp(message.bytes, "ping", 4) == 0
        && g_ipc_block_wake_tick >= g_ipc_block_start_tick + minimum;

    i32 status = -1;
    u32 child = 0;
    if (!wait(static_cast<i32>(client_id), status, child)
        || child != client_id || status != 0) ok = false;
    exit_current(ok ? 0 : 7);
}

} // namespace

// The server registers a service and blocks in ipc_receive; a client wakes it
// by sending a message after sleeping, so the receiver must have transitioned
// to blocked and then been made ready by the IPC send path.
static bool ipc_blocking_receive(usize) {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    u32 id = 0;
    if (!create("ipc-block-server", &ipc_block_server, id)) return false;
    i32 status = -1;
    u32 child = 0;
    if (!wait(static_cast<i32>(id), status, child) || child != id) return false;
    return status == 0;
}

static bool nvmfs_node_capacity(usize) {
    static constexpr usize PROBE_COUNT = 160;
    nvmfs::NodeId ids[PROBE_COUNT];
    nvmfs::Error error;
    usize created = 0;
    while (created < PROBE_COUNT) {
        if (!nvmfs::create(nvmfs::NodeType::file, "capacity-probe", 0,
                           ids[created], error)) break;
        ++created;
    }

    bool ok = created == PROBE_COUNT;
    for (usize i = 0; i < created; ++i) {
        nvmfs::Error erase_error;
        if (!nvmfs::erase(ids[i], erase_error)) ok = false;
    }
    return ok;
}

static bool memory_task_stack_guard(usize) {
    void* first = mm::task_stack::allocate();
    if (!first) return false;
    void* second = mm::task_stack::allocate();
    if (!second) {
        mm::task_stack::release(first);
        return false;
    }

    volatile u64* slot = static_cast<volatile u64*>(first);
    *slot = 0x5A5A5A5A5A5A5A5AULL;
    const bool mapped = *slot == 0x5A5A5A5A5A5A5A5AULL;
    const bool distinct = first != second
        && mm::task_stack::top(first) > reinterpret_cast<u64>(first);

    mm::task_stack::release(second);
    mm::task_stack::release(first);
    return mapped && distinct;
}

namespace {

constexpr usize XMM_TEST_ITERATIONS = 8;
constexpr u64 XMM_TEST_WAIT_YIELDS = 200000;

struct alignas(16) XmmTaskState {
    u8 pattern[16];
    volatile u64 progress;
    volatile u64 mismatches;
    volatile bool done;
    volatile bool stop;
};

XmmTaskState g_xmm_tasks[2];

// Load a pattern into xmm0, let the scheduler switch away and back, then
// capture xmm0. The yield stub itself does not touch SSE registers, so any
// value other than the pattern means the kernel failed to preserve XMM state.
bool xmm_yield_roundtrip(const u8* expected) {
    alignas(16) u8 observed[16];
    void (*const yield_fn)() = &nord::arch::scheduler::yield;
    asm volatile(
        "movdqu (%[pattern]), %%xmm0\n\t"
        "call *%[yield]\n\t"
        "movdqu %%xmm0, (%[observed])\n\t"
        :
        : [pattern] "r"(expected), [observed] "r"(observed), [yield] "r"(yield_fn)
        // The kernel is built with -mno-sse, so the compiler never keeps live
        // values in XMM registers and they need not appear in the clobber list.
        : "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11",
          "memory", "cc");
    return memcmp(observed, expected, sizeof(observed)) == 0;
}

void xmm_task_run(XmmTaskState& state) {
    for (usize i = 0; i < XMM_TEST_ITERATIONS; ++i) {
        if (state.stop) break;
        if (!xmm_yield_roundtrip(state.pattern)) state.mismatches = state.mismatches + 1;
        state.progress = state.progress + 1;
    }
    state.done = true;
    nord::arch::scheduler::exit_current(0);
}

void xmm_task_a() { xmm_task_run(g_xmm_tasks[0]); }
void xmm_task_b() { xmm_task_run(g_xmm_tasks[1]); }

} // namespace

static bool fpu_xmm_context_switch(usize) {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::yield;

    // The test needs the scheduler to be running, otherwise it is skipped.
    if (current_id() == 0) return true;

    static constexpr u8 pattern_a[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    static constexpr u8 pattern_b[16] = {
        0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x99, 0x88,
        0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00};

    XmmTaskState& a = g_xmm_tasks[0];
    XmmTaskState& b = g_xmm_tasks[1];
    memcpy(a.pattern, pattern_a, sizeof(a.pattern));
    memcpy(b.pattern, pattern_b, sizeof(b.pattern));
    a.progress = 0;
    a.mismatches = 0;
    a.done = false;
    a.stop = false;
    b.progress = 0;
    b.mismatches = 0;
    b.done = false;
    b.stop = false;

    u32 id_a = 0;
    u32 id_b = 0;
    if (!create("fpu-xmm-a", &xmm_task_a, id_a)) return false;
    if (!create("fpu-xmm-b", &xmm_task_b, id_b)) {
        a.stop = true;
        for (usize i = 0; i < 64; ++i) yield();
        return false;
    }

    for (u64 spin = 0; spin < XMM_TEST_WAIT_YIELDS && !(a.done && b.done); ++spin) {
        yield();
    }

    const bool completed = a.done && b.done;
    if (!completed) {
        a.stop = true;
        b.stop = true;
    }

    // Collect both children even on timeout so the task table stays clean.
    i32 status_a = -1;
    i32 status_b = -1;
    u32 child_a = 0;
    u32 child_b = 0;
    const bool reaped = nord::arch::scheduler::wait(static_cast<i32>(id_a), status_a, child_a)
        && nord::arch::scheduler::wait(static_cast<i32>(id_b), status_b, child_b)
        && child_a == id_a && child_b == id_b && status_a == 0 && status_b == 0;

    if (!completed) return false;

    return reaped && a.mismatches == 0 && b.mismatches == 0
        && a.progress == XMM_TEST_ITERATIONS && b.progress == XMM_TEST_ITERATIONS;
}

static bool keyboard_queue_order(usize) {
    using nord::arch::keyboard::Event;
    using nord::arch::keyboard::Key;
    using nord::arch::keyboard::test_enqueue;
    using nord::arch::keyboard::try_get_event;

    Event first{Key::character, 'a'};
    Event second{Key::character, 'b'};
    if (!test_enqueue(first)) return false;
    if (!test_enqueue(second)) return false;

    Event out{};
    if (!try_get_event(out) || out.key != Key::character || out.character != 'a') return false;
    if (!try_get_event(out) || out.key != Key::character || out.character != 'b') return false;
    if (try_get_event(out)) return false; // queue must be empty now
    return true;
}

static bool keyboard_full_queue_drops(usize) {
    using nord::arch::keyboard::Event;
    using nord::arch::keyboard::Key;
    using nord::arch::keyboard::test_dropped_count;
    using nord::arch::keyboard::test_enqueue;
    using nord::arch::keyboard::try_get_event;

    const u64 before = test_dropped_count();
    Event event{Key::character, 'x'};

    usize queued = 0;
    while (test_enqueue(event)) ++queued;
    if (queued == 0) return false;

    // The ring keeps one slot free. The enqueue that filled the last slot
    // already counted one drop; another attempt must count one more.
    const u64 after_fill = test_dropped_count();
    if (after_fill != before + 1) return false;
    if (test_enqueue(event)) return false;
    if (test_dropped_count() != after_fill + 1) return false;

    // Drain the queue so later tests start from a clean state.
    while (try_get_event(event)) {}
    return true;
}

static bool keyboard_waiter_list(usize) {
    using nord::arch::keyboard::test_add_waiter;
    using nord::arch::keyboard::test_remove_waiter;
    using nord::arch::keyboard::test_waiter_count;

    // More than the old fixed eight-slot array: every waiter must be accepted.
    constexpr u32 WAITERS = 16;
    u32 ids[WAITERS];
    for (u32 i = 0; i < WAITERS; ++i) ids[i] = 0xF001 + i;

    const u64 before = test_waiter_count();
    bool ok = true;
    for (u32 i = 0; i < WAITERS; ++i) ok = ok && test_add_waiter(ids[i]);
    ok = ok && test_waiter_count() == before + WAITERS;
    ok = ok && test_add_waiter(ids[0]);         // idempotent
    ok = ok && test_waiter_count() == before + WAITERS;

    for (u32 i = 0; i < WAITERS; ++i) test_remove_waiter(ids[i]);
    return ok && test_waiter_count() == before;
}

static bool keyboard_focus_rules(usize) {
    using nord::arch::keyboard::focus_owner;
    using nord::arch::keyboard::release_focus;
    using nord::arch::keyboard::request_focus;

    // A user program holds the keyboard right now (for example kbd-demo):
    // skip, because this test needs the console to own focus.
    if (focus_owner() != 0) return true;

    const u32 a = 0xF101;
    const u32 b = 0xF102;

    bool ok = request_focus(a);
    ok = ok && focus_owner() == a;
    ok = ok && !request_focus(b);      // second owner rejected
    ok = ok && !release_focus(b);      // non-owner cannot release
    ok = ok && release_focus(a);
    ok = ok && focus_owner() == 0;

    if (focus_owner() == a) release_focus(a); // cleanup on failure
    return ok;
}

namespace {

volatile u64 g_kbd_cycle_started;
volatile u64 g_kbd_cycle_char;

void keyboard_cycle_child() {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::exit_current;

    const u32 self = current_id();
    if (!nord::arch::keyboard::request_focus(self)) exit_current(1);
    g_kbd_cycle_started = 1;

    char character = 0;
    if (!nord::arch::keyboard::read_char_for_task(self, character)) {
        nord::arch::keyboard::release_focus(self);
        exit_current(2);
    }
    g_kbd_cycle_char = static_cast<u8>(character);
    nord::arch::keyboard::release_focus(self);
    exit_current(character == 'z' ? 0 : 3);
}

} // namespace

// Full read_char lifecycle: a child takes keyboard focus, blocks in
// read_char_for_task, an injected IRQ-path event wakes it, and it consumes the
// character before returning focus and exiting.
static bool keyboard_read_char_blocking(usize) {
    using nord::arch::keyboard::Event;
    using nord::arch::keyboard::Key;
    using nord::arch::keyboard::focus_owner;
    using nord::arch::keyboard::test_inject_event;
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    if (focus_owner() != 0) return true;

    g_kbd_cycle_started = 0;
    g_kbd_cycle_char = 0;

    u32 id = 0;
    if (!create("kbd-cycle", &keyboard_cycle_child, id)) return false;
    for (u64 spin = 0; spin < 200000 && !g_kbd_cycle_started; ++spin)
        nord::arch::scheduler::yield();

    bool blocked = false;
    for (u64 spin = 0; spin < 200000 && !blocked; ++spin) {
        for (usize i = 0; i < nord::arch::scheduler::count(); ++i) {
            nord::arch::scheduler::TaskInfo info{};
            if (nord::arch::scheduler::at(i, info) && info.id == id
                && info.state == nord::arch::scheduler::State::blocked) {
                blocked = true;
                break;
            }
        }
        if (!blocked) nord::arch::scheduler::yield();
    }

    const bool injected = test_inject_event(Event{Key::character, 'z'});
    i32 status = -1;
    u32 child = 0;
    const bool reaped = wait(static_cast<i32>(id), status, child) && child == id;
    return blocked && injected && reaped && status == 0 && g_kbd_cycle_char == 'z';
}

namespace {

volatile u64 g_stdin_cycle_started;
volatile u64 g_stdin_cycle_result;
volatile bool g_stdin_cycle_expect_eagain;

void stdin_cycle_child() {
    using namespace nord::arch;
    using namespace nord::fs;

    auto* table = fd::create(true);
    if (!table) scheduler::exit_current(1);
    const u32 self = scheduler::current_id();
    if (!keyboard::request_focus(self)) {
        fd::destroy(table);
        scheduler::exit_current(2);
    }
    g_stdin_cycle_started = 1;
    char character = 0;
    const i64 result = fd::read(table, 0, &character, 1);
    g_stdin_cycle_result = static_cast<u64>(result);
    keyboard::release_focus(self);
    fd::destroy(table);
    const bool ok = g_stdin_cycle_expect_eagain
        ? result == nord::errno::make(nord::errno::EAGAIN)
        : (result == 1 && character == 'q');
    scheduler::exit_current(ok ? 0 : 3);
}

bool wait_for_stdin_child(u32 id, bool& blocked) {
    namespace scheduler = nord::arch::scheduler;
    for (u64 spin = 0; spin < 200000 && !g_stdin_cycle_started; ++spin)
        scheduler::yield();
    if (!g_stdin_cycle_started) return false;
    blocked = false;
    for (u64 spin = 0; spin < 200000 && !blocked; ++spin) {
        for (usize i = 0; i < scheduler::count(); ++i) {
            scheduler::TaskInfo info{};
            if (scheduler::at(i, info) && info.id == id
                && info.state == scheduler::State::blocked) {
                blocked = true;
                break;
            }
        }
        if (!blocked) scheduler::yield();
    }
    return blocked;
}

} // namespace

static bool fd_stdin_semantics(usize) {
    using nord::arch::keyboard::Event;
    using nord::arch::keyboard::Key;
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;

    auto* table = nord::fs::fd::create(true);
    if (!table) return false;
    char character = 0;
    const bool no_focus_eagain =
        nord::fs::fd::read(table, 0, &character, 1)
        == nord::errno::make(nord::errno::EAGAIN);
    nord::fs::fd::destroy(table);
    if (!no_focus_eagain) return false;

    g_stdin_cycle_started = 0;
    g_stdin_cycle_result = 0;
    g_stdin_cycle_expect_eagain = false;
    u32 id = 0;
    if (!create("stdin-cycle", &stdin_cycle_child, id)) return false;
    bool blocked = false;
    if (!wait_for_stdin_child(id, blocked)) {
        nord::arch::keyboard::release_focus(id);
        return false;
    }
    if (!nord::arch::keyboard::test_inject_event(Event{Key::character, 'q'})) {
        nord::arch::keyboard::release_focus(id);
        return false;
    }
    i32 status = -1;
    u32 child = 0;
    if (!(wait(static_cast<i32>(id), status, child) && child == id && status == 0))
        return false;
    if (g_stdin_cycle_result != 1) return false;

    g_stdin_cycle_started = 0;
    g_stdin_cycle_result = 0;
    g_stdin_cycle_expect_eagain = true;
    id = 0;
    if (!create("stdin-cycle-loss", &stdin_cycle_child, id)) return false;
    if (!wait_for_stdin_child(id, blocked)) {
        nord::arch::keyboard::release_focus(id);
        return false;
    }
    if (!nord::arch::keyboard::release_focus(id)) return false;
    status = -1;
    child = 0;
    if (!(wait(static_cast<i32>(id), status, child) && child == id && status == 0))
        return false;
    return g_stdin_cycle_result
        == static_cast<u64>(nord::errno::make(nord::errno::EAGAIN));
}

static bool syscall_return_context(usize) {
    using nord::arch::Registers;
    namespace gdt = nord::arch::gdt;
    using nord::arch::syscall::sanitize_user_rflags;
    using nord::arch::syscall::syscall_return_check;
    using nord::arch::syscall::user_return_context_valid;

    mm::address_space::AddressSpace space;
    if (!mm::address_space::create(space)) return false;

    Registers frame{};
    frame.cs = gdt::USER_CODE;
    frame.ss = gdt::USER_DATA;
    frame.rip = space.user_base + 0x1000;
    frame.rsp = space.user_base + 0x8000;

    bool ok = user_return_context_valid(space, frame);
    frame.rip = 0x0000800000000000ULL;
    ok = ok && !user_return_context_valid(space, frame);
    frame.rip = space.user_base + 0x1000;
    frame.rsp = 0x0000800000000000ULL;
    ok = ok && !user_return_context_valid(space, frame);
    frame.rsp = space.user_base + 0x8000;
    frame.rip = space.user_base - 1;
    ok = ok && !user_return_context_valid(space, frame);
    frame.rip = space.user_limit;
    ok = ok && !user_return_context_valid(space, frame);
    frame.rip = space.user_base + 0x1000;
    frame.rsp = space.user_base;
    ok = ok && !user_return_context_valid(space, frame);
    frame.rsp = space.user_limit;
    ok = ok && !user_return_context_valid(space, frame);
    frame.rsp = space.user_base + 0x8000;
    frame.cs = gdt::KERNEL_CODE;
    ok = ok && !user_return_context_valid(space, frame);
    frame.cs = gdt::USER_CODE;
    frame.ss = gdt::KERNEL_DATA;
    ok = ok && !user_return_context_valid(space, frame);

    Registers flags{};
    flags.rflags = 0x0000000000070FD7ULL
        | (1ULL << 12) | (1ULL << 13) | (1ULL << 14)
        | (1ULL << 16) | (1ULL << 17) | (1ULL << 18);
    sanitize_user_rflags(flags);
    constexpr u64 DANGEROUS = (1ULL << 12) | (1ULL << 13) | (1ULL << 14)
        | (1ULL << 16) | (1ULL << 17) | (1ULL << 18);
    ok = ok && (flags.rflags & 0x400) != 0;
    ok = ok && (flags.rflags & 0x2) != 0;
    ok = ok && (flags.rflags & DANGEROUS) == 0;

    Registers kernel{};
    ok = ok && syscall_return_check(nullptr) == 0;
    ok = ok && syscall_return_check(&kernel) == 0;

    mm::address_space::destroy(space);
    return ok;
}

// The shared header must expose the frozen ABI version and syscall IDs. This
// mirrors scripts/check-abi.py at runtime so a bad header fails the on-target
// test suite as well as the host-side compile check.
static bool syscall_abi_version_and_ids(usize) {
    if (SYSCALL_ABI_VERSION_MAJOR != 1 || SYSCALL_ABI_VERSION_MINOR != 0)
        return false;
    if (SYSCALL_ABI_VERSION != ((1 << 16) | 0)) return false;

    struct Entry { const char* name; u64 id; };
    const Entry entries[] = {
        {"SYS_WRITE", SYS_WRITE},
        {"SYS_EXIT", SYS_EXIT},
        {"SYS_SERVICE_REGISTER", SYS_SERVICE_REGISTER},
        {"SYS_SERVICE_CONNECT", SYS_SERVICE_CONNECT},
        {"SYS_SERVICE_ACCEPT", SYS_SERVICE_ACCEPT},
        {"SYS_IPC_SEND", SYS_IPC_SEND},
        {"SYS_IPC_RECEIVE", SYS_IPC_RECEIVE},
        {"SYS_READ_CHAR", SYS_READ_CHAR},
        {"SYS_KBD_FOCUS", SYS_KBD_FOCUS},
        {"SYS_WAIT", SYS_WAIT},
        {"SYS_SLEEP_MS", SYS_SLEEP_MS},
        {"SYS_SPAWN", SYS_SPAWN},
        {"SYS_BRK", SYS_BRK},
        {"SYS_MMAP", SYS_MMAP},
        {"SYS_OPEN", SYS_OPEN},
        {"SYS_CLOSE", SYS_CLOSE},
        {"SYS_READ", SYS_READ},
        {"SYS_FD_WRITE", SYS_FD_WRITE},
        {"SYS_DUP", SYS_DUP},
        {"SYS_KILL", SYS_KILL},
    };
    const usize count = sizeof(entries) / sizeof(entries[0]);
    if (count != static_cast<usize>(SYS_ID_LAST_ASSIGNED - SYS_ID_FIRST + 1))
        return false;
    for (usize i = 0; i < count; ++i) {
        if (entries[i].id < SYS_ID_FIRST || entries[i].id > SYS_ID_LAST_ASSIGNED)
            return false;
        if (entries[i].id >= SYS_ID_RESERVED_FIRST
            && entries[i].id <= SYS_ID_RESERVED_LAST) return false;
        for (usize j = i + 1; j < count; ++j) {
            if (entries[i].id == entries[j].id) return false;
        }
    }
    // Spot-check the documented IDs so a silent renumbering is rejected.
    return SYS_WRITE == 1 && SYS_EXIT == 2 && SYS_WAIT == 10
        && SYS_SPAWN == 12 && SYS_BRK == 13 && SYS_MMAP == 14
        && SYS_OPEN == 15 && SYS_CLOSE == 16 && SYS_READ == 17
        && SYS_FD_WRITE == 18 && SYS_DUP == 19 && SYS_KILL == 20;
}

// Kernel convenience constants must be derived from the shared public header.
static bool syscall_abi_shared_constants(usize) {
    namespace fd = nord::fs::fd;
    namespace sig = nord::process::signals;
    namespace err = nord::errno;
    if (fd::MAX_FDS != CONDR_MAX_FDS) return false;
    if (fd::O_RDONLY != CONDR_O_RDONLY || fd::O_WRONLY != CONDR_O_WRONLY
        || fd::O_RDWR != CONDR_O_RDWR || fd::O_CREAT != CONDR_O_CREAT
        || fd::O_EXCL != CONDR_O_EXCL || fd::O_TRUNC != CONDR_O_TRUNC
        || fd::O_APPEND != CONDR_O_APPEND) return false;
    if (sig::SIGINT != CONDR_SIGINT || sig::SIGKILL != CONDR_SIGKILL
        || sig::SIGTERM != CONDR_SIGTERM) return false;
    if (err::EBADF != CONDR_EBADF || err::EAGAIN != CONDR_EAGAIN
        || err::EFAULT != CONDR_EFAULT || err::ECHILD != CONDR_ECHILD
        || err::EMSGSIZE != CONDR_EMSGSIZE || err::ENOSYS != CONDR_ENOSYS)
        return false;
    return sizeof(i32) == 4 && sizeof(u64) == 8 && sizeof(i64) == 8;
}

// An unknown syscall ID must fall through to -ENOSYS. The dispatcher reads the
// shared SYS_* constants, so this also exercises the header wiring.
static bool syscall_abi_unknown_id(usize) {
    nord::arch::Registers registers{};
    registers.rax = 0x7FFFFFFFULL;
    nord::arch::syscall::dispatch(&registers);
    return registers.rax == static_cast<u64>(nord::errno::make(nord::errno::ENOSYS));
}

static bool address_space_copy_invalid(usize) {
    mm::address_space::AddressSpace space;
    if (!mm::address_space::create(space)) return false;
    if (!mm::address_space::allocate_page(space, space.user_base + 0x1000, true)) {
        mm::address_space::destroy(space);
        return false;
    }

    char buffer = 'x';
    const vaddr_t mapped = space.user_base + 0x1000;
    const vaddr_t unmapped = space.user_base + 0x2000;

    // A kernel destination must be rejected.
    if (mm::address_space::copy_to_user(space, reinterpret_cast<vaddr_t>(&buffer), &buffer, 1)) {
        mm::address_space::destroy(space);
        return false;
    }
    // An unmapped user destination must be rejected.
    if (mm::address_space::copy_to_user(space, unmapped, &buffer, 1)) {
        mm::address_space::destroy(space);
        return false;
    }
    // A mapped user destination must succeed.
    if (!mm::address_space::copy_to_user(space, mapped, &buffer, 1)) {
        mm::address_space::destroy(space);
        return false;
    }

    mm::address_space::destroy(space);
    return true;
}

// validate_user_* must accept only fully reachable ranges and must not weaken
// permissions while materializing demand pages.
static bool address_space_user_validation(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    auto fail = [&]() {
        destroy(space);
        return false;
    };

    vaddr_t writable = 0;
    if (!mmap(space, 0, PAGE_SIZE, 3, 0x22, writable)) return fail();
    if (!validate_user_write(space, writable, PAGE_SIZE)) return fail();
    if (!validate_user_read(space, writable, PAGE_SIZE)) return fail();

    vaddr_t read_only = 0;
    if (!mmap(space, 0, PAGE_SIZE, 1, 0x22, read_only)) return fail();
    if (validate_user_write(space, read_only, PAGE_SIZE)) return fail();
    if (!validate_user_read(space, read_only, PAGE_SIZE)) return fail();

    vaddr_t none = 0;
    if (!mmap(space, 0, PAGE_SIZE, 0, 0x22, none)) return fail();
    if (validate_user_write(space, none, 1)) return fail();
    if (validate_user_read(space, none, 1)) return fail();

    if (validate_user_write(space, space.user_base, 1)) return fail();
    if (validate_user_read(space, space.user_limit - 4, 8)) return fail();
    if (validate_user_write(space, ~static_cast<vaddr_t>(0) - 3, 8)) return fail();

    // A range that is writable up to the end of its mapping, then continues
    // into a read-only mapping, is rejected as a whole.
    vaddr_t first = 0;
    vaddr_t second = 0;
    if (!mmap(space, 0, PAGE_SIZE, 3, 0x22, first)) return fail();
    if (!mmap(space, 0, PAGE_SIZE, 1, 0x22, second)) return fail();
    if (second != first + PAGE_SIZE) return fail();
    if (validate_user_write(space, first + PAGE_SIZE - 4, 8)) return fail();

    destroy(space);
    return true;
}

static bool address_space_user_memory(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    bool ok = true;

    vaddr_t base = 0;
    if (!brk(space, 0, base) || base < space.brk_start) {
        destroy(space);
        return false;
    }

    vaddr_t grown = 0;
    if (!brk(space, base + 3 * PAGE_SIZE, grown) || grown < base + 3 * PAGE_SIZE)
        ok = false;

    if (ok) {
        u64 value = ~static_cast<u64>(0);
        if (!copy_from_user(space, &value, base, sizeof(value)) || value != 0)
            ok = false;
        const u64 pattern = 0x1122334455667788ULL;
        if (!copy_to_user(space, base + 2 * PAGE_SIZE, &pattern, sizeof(pattern)))
            ok = false;
        value = 0;
        if (!copy_from_user(space, &value, base + 2 * PAGE_SIZE, sizeof(value))
            || value != pattern)
            ok = false;
    }

    // Shrinking the break unmaps and frees the pages above the new break.
    vaddr_t shrunk = 0;
    if (!brk(space, base, shrunk) || shrunk != base) ok = false;
    if (contains(space, base, 1)) ok = false;

    vaddr_t ignored = 0;
    if (brk(space, space.user_base, ignored)) ok = false;
    if (brk(space, space.mmap_limit + PAGE_SIZE, ignored)) ok = false;

    vaddr_t mapping = 0;
    if (!mmap(space, 0, 2 * PAGE_SIZE, 3, 0x22, mapping)) {
        ok = false;
    } else {
        if (mapping < space.mmap_base || (mapping & (PAGE_SIZE - 1))) ok = false;
        u64 value = ~static_cast<u64>(0);
        if (!copy_from_user(space, &value, mapping, sizeof(value)) || value != 0)
            ok = false;
        const u64 pattern = 0xDEADBEEFCAFEBABEULL;
        if (!copy_to_user(space, mapping + PAGE_SIZE, &pattern, sizeof(pattern)))
            ok = false;
        value = 0;
        if (!copy_from_user(space, &value, mapping + PAGE_SIZE, sizeof(value))
            || value != pattern)
            ok = false;
    }

    vaddr_t second = 0;
    if (!mmap(space, 0, PAGE_SIZE, 3, 0x22, second) || second == mapping)
        ok = false;
    if (mmap(space, 0, 0, 3, 0x22, second)) ok = false;
    if (mmap(space, 0, space.user_limit, 3, 0x22, second)) ok = false;

    // A read-only anonymous mapping can be read but not written through the
    // user-copy helpers.
    vaddr_t read_only = 0;
    if (!mmap(space, 0, PAGE_SIZE, 1, 0x22, read_only)) {
        ok = false;
    } else {
        u64 value = ~static_cast<u64>(0);
        if (!copy_from_user(space, &value, read_only, sizeof(value)) || value != 0)
            ok = false;
        value = 1;
        if (copy_to_user(space, read_only, &value, sizeof(value))) ok = false;
    }

    // A user page fault materializes a fresh anonymous page; an address
    // outside every region is rejected.
    vaddr_t faulted = 0;
    if (!mmap(space, 0, 2 * PAGE_SIZE, 3, 0x22, faulted)) {
        ok = false;
    } else {
        if (!handle_fault(space, faulted + PAGE_SIZE, FaultAccess::write)) ok = false;
        u64 value = ~static_cast<u64>(0);
        if (!copy_from_user(space, &value, faulted + PAGE_SIZE, sizeof(value))
            || value != 0)
            ok = false;
    }
    if (handle_fault(space, space.user_base + 0x2000, FaultAccess::write)) ok = false;

    destroy(space);
    return ok;
}

// brk() must remember the exact byte address. Growing the heap alone allocates
// no physical pages, and shrinking only releases pages that lie entirely above
// the new break so neighbouring regions are never touched.
static bool address_space_brk_semantics(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    auto fail = [&]() {
        destroy(space);
        return false;
    };

    vaddr_t base = 0;
    if (!brk(space, 0, base) || base != space.brk_start) return fail();

    const u64 before_grow = mm::pmm::used_bytes();
    const vaddr_t unaligned = base + PAGE_SIZE + 123;
    vaddr_t got = 0;
    if (!brk(space, unaligned, got) || got != unaligned) return fail();
    if (mm::pmm::used_bytes() != before_grow) return fail();

    // Querying returns the exact byte, not a page-rounded value.
    if (!brk(space, 0, got) || got != unaligned) return fail();

    const u64 pattern = 0x1122334455667788ULL;
    if (!copy_to_user(space, base, &pattern, sizeof(pattern))) return fail();
    if (!copy_to_user(space, base + PAGE_SIZE, &pattern, sizeof(pattern))) return fail();

    // Shrinking into the first page releases only the fully covered page.
    const vaddr_t partial = base + 1;
    if (!brk(space, partial, got) || got != partial) return fail();
    if (!brk(space, 0, got) || got != partial) return fail();
    if (contains(space, base + PAGE_SIZE, 1)) return fail();
    u64 value = 0;
    if (!copy_from_user(space, &value, base, sizeof(value)) || value != pattern)
        return fail();

    // Re-growing the heap materializes fresh zero-filled pages.
    if (!brk(space, unaligned, got) || got != unaligned) return fail();
    value = ~static_cast<u64>(0);
    if (!copy_from_user(space, &value, base + PAGE_SIZE, sizeof(value)) || value != 0)
        return fail();

    // Out-of-range and overflow requests are rejected without moving the break.
    vaddr_t ignored = 0;
    if (brk(space, space.brk_start - 1, ignored)) return fail();
    if (brk(space, space.brk_limit + 1, ignored)) return fail();
    if (brk(space, ~static_cast<vaddr_t>(0), ignored)) return fail();
    if (!brk(space, 0, got) || got != unaligned) return fail();

    destroy(space);
    return true;
}

// mmap() permissions are enforced before and after a page is materialized:
// read-only pages reject writes, PROT_NONE rejects every access and allocates
// nothing, and unsupported prot/flag bits are rejected rather than ignored.
static bool address_space_mmap_protections(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    auto fail = [&]() {
        destroy(space);
        return false;
    };

    // An instruction fetch into a not-present PROT_READ page must be rejected
    // without materializing it, independent of NX support.
    vaddr_t read_exec_denied = 0;
    const u64 before_exec_denied = mm::pmm::used_bytes();
    u64 value = 0;
    if (!mmap(space, 0, PAGE_SIZE, 1, 0x22, read_exec_denied)) return fail();
    if (handle_fault(space, read_exec_denied, FaultAccess::execute)) return fail();
    if (mm::pmm::used_bytes() != before_exec_denied) return fail();

    vaddr_t read_only = 0;
    const u64 before_map = mm::pmm::used_bytes();
    if (!mmap(space, 0, PAGE_SIZE, 1, 0x22, read_only)) return fail();
    // Creating the mapping must not allocate a physical page yet.
    if (mm::pmm::used_bytes() != before_map) return fail();
    // A write before the page exists is rejected without materializing it.
    value = 0x12345678;
    if (copy_to_user(space, read_only, &value, sizeof(value))) return fail();
    if (mm::pmm::used_bytes() != before_map) return fail();
    // The first read materializes a zero-filled read-only page.
    value = ~static_cast<u64>(0);
    if (!copy_from_user(space, &value, read_only, sizeof(value)) || value != 0)
        return fail();
    if (mm::pmm::used_bytes() <= before_map) return fail();
    if (copy_to_user(space, read_only, &value, sizeof(value))) return fail();
    if (handle_fault(space, read_only, FaultAccess::write)) return fail();
    value = ~static_cast<u64>(0);
    if (!copy_from_user(space, &value, read_only, sizeof(value)) || value != 0)
        return fail();
    // With NX a present read-only page must reject instruction fetch; without
    // NX the hardware cannot enforce data/code separation.
    if (arch::nx_enabled()) {
        if (handle_fault(space, read_only, FaultAccess::execute)) return fail();
    } else if (!handle_fault(space, read_only, FaultAccess::execute)) {
        return fail();
    }

    vaddr_t none = 0;
    if (!mmap(space, 0, PAGE_SIZE, 0, 0x22, none)) return fail();
    const u64 before_none = mm::pmm::used_bytes();
    value = 0;
    if (handle_fault(space, none, FaultAccess::read)) return fail();
    if (handle_fault(space, none, FaultAccess::write)) return fail();
    if (copy_from_user(space, &value, none, sizeof(value))) return fail();
    if (copy_to_user(space, none, &value, sizeof(value))) return fail();
    if (mm::pmm::used_bytes() != before_none) return fail();

    vaddr_t executable = 0;
    if (!mmap(space, 0, PAGE_SIZE, 4, 0x22, executable)) return fail();
    if (!handle_fault(space, executable, FaultAccess::execute)) return fail();
    // The materialized PROT_EXEC page is executable but not writable.
    if (!handle_fault(space, executable, FaultAccess::execute)) return fail();
    if (handle_fault(space, executable, FaultAccess::write)) return fail();

    vaddr_t bad = 0;
    if (mmap(space, 0, PAGE_SIZE, 8, 0x22, bad)) return fail();
    if (mmap(space, 0, PAGE_SIZE, 0x80000000u, 0x22, bad)) return fail();
    if (mmap(space, 0, PAGE_SIZE, 3, 0x00, bad)) return fail();
    if (mmap(space, 0, PAGE_SIZE, 3, 0x01, bad)) return fail();
    if (mmap(space, 0, PAGE_SIZE, 3, 0x23, bad)) return fail();
    if (mmap(space, 0, PAGE_SIZE, 3, 0x22 | 0x8000, bad)) return fail();

    u64 probe = 0;
    if (copy_from_user(space, &probe, space.user_base - 1, 1)) return fail();
    if (copy_to_user(space, space.user_limit, &probe, 1)) return fail();
    if (copy_from_user(space, &probe, space.user_base, 1)) return fail();
    if (handle_fault(space, space.user_base, FaultAccess::read)) return fail();
    if (handle_fault(space, space.user_limit, FaultAccess::write)) return fail();

    destroy(space);
    return true;
}

// Repeated brk grow/shrink cycles and fresh address spaces with touched mmap
// pages must return the PMM to the same level once the space is destroyed.
static bool address_space_reclaim(usize) {
    using namespace nord::mm::address_space;

    u64 baseline = 0;
    for (usize cycle = 0; cycle < 3; ++cycle) {
        AddressSpace space;
        if (!create(space)) return false;
        bool ok = true;

        vaddr_t base = 0;
        if (!brk(space, 0, base)) ok = false;
        for (usize round = 0; ok && round < 4; ++round) {
            vaddr_t got = 0;
            if (!brk(space, base + 4 * PAGE_SIZE, got) || got != base + 4 * PAGE_SIZE)
                ok = false;
            for (usize page = 0; ok && page < 4; ++page) {
                const u64 value = 0xA5A5000000000000ULL | (cycle << 8) | (round << 4) | page;
                if (!copy_to_user(space, base + page * PAGE_SIZE, &value, sizeof(value)))
                    ok = false;
            }
            if (ok && (!brk(space, base, got) || got != base)) ok = false;
        }

        vaddr_t mapping = 0;
        for (usize round = 0; ok && round < 4; ++round) {
            if (!mmap(space, 0, PAGE_SIZE, 3, 0x22, mapping)) {
                ok = false;
                break;
            }
            const u64 value = 0xDEADBEEF00000000ULL | round;
            if (!copy_to_user(space, mapping, &value, sizeof(value))) ok = false;
        }

        destroy(space);
        if (!ok) return false;
        if (cycle == 0) baseline = mm::pmm::used_bytes();
        else if (mm::pmm::used_bytes() != baseline) return false;
    }
    return true;
}

namespace {

constexpr usize TEST_PAGE = 4096;

} // namespace

// Both halves of a transfer that crosses a page boundary must be reachable
// before any data is moved; here both pages are writable and readable.
static bool address_space_copy_page_boundaries(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    auto fail = [&]() {
        destroy(space);
        return false;
    };

    vaddr_t mapping = 0;
    if (!mmap(space, 0, 2 * TEST_PAGE, 3, 0x22, mapping)) return fail();

    const vaddr_t split = mapping + TEST_PAGE - 4;
    const u64 pattern = 0x0123456789ABCDEFULL;
    if (!copy_to_user(space, split, &pattern, sizeof(pattern))) return fail();

    u64 value = 0;
    if (!copy_from_user(space, &value, split, sizeof(value)) || value != pattern)
        return fail();

    // Each page must have received exactly the bytes that belong to it.
    u32 first = 0;
    u32 second = 0;
    if (!copy_from_user(space, &first, mapping + TEST_PAGE - 4, sizeof(first))
        || first != static_cast<u32>(pattern)) return fail();
    if (!copy_from_user(space, &second, mapping + TEST_PAGE, sizeof(second))
        || second != static_cast<u32>(pattern >> 32)) return fail();

    destroy(space);
    return true;
}

// Multi-page copies are rejected atomically: when a later page is missing,
// read-only, or the range overflows, no earlier page may be modified.
static bool address_space_copy_rejections(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    auto fail = [&]() {
        destroy(space);
        return false;
    };

    vaddr_t single = 0;
    if (!mmap(space, 0, TEST_PAGE, 3, 0x22, single)) return fail();

    const vaddr_t tail = single + TEST_PAGE - 8;
    const u64 initial = 0x1122334455667788ULL;
    if (!copy_to_user(space, tail, &initial, sizeof(initial))) return fail();

    // A write that would continue into the unmapped page after the mapping is
    // rejected before the first page is touched.
    vaddr_t attempt = single + TEST_PAGE - 4;
    const u64 replacement = 0xAABBCCDDEEFF0011ULL;
    if (copy_to_user(space, attempt, &replacement, sizeof(replacement))) return fail();
    u64 check = 0;
    if (!copy_from_user(space, &check, tail, sizeof(check)) || check != initial)
        return fail();

    // A read crossing into the same unmapped page is rejected without
    // modifying the kernel destination buffer.
    const u64 sentinel = 0xDEADBEEFCAFEBABEULL;
    check = sentinel;
    if (copy_from_user(space, &check, attempt, sizeof(check))) return fail();
    if (check != sentinel) return fail();

    // Reading a wholly unmapped page is rejected.
    if (copy_from_user(space, &check, single + TEST_PAGE, sizeof(check))) return fail();

    // A write to a read-only mapping is rejected both before and after the
    // page has been materialized by a read.
    vaddr_t read_only = 0;
    if (!mmap(space, 0, TEST_PAGE, 1, 0x22, read_only)) return fail();
    if (copy_to_user(space, read_only, &replacement, sizeof(replacement))) return fail();
    check = ~static_cast<u64>(0);
    if (!copy_from_user(space, &check, read_only, sizeof(check)) || check != 0)
        return fail();
    if (copy_to_user(space, read_only, &replacement, sizeof(replacement))) return fail();

    // An end address that would overflow the user range is rejected.
    const vaddr_t near_limit = space.user_limit - 4;
    if (copy_from_user(space, &check, near_limit, sizeof(check))) return fail();
    if (copy_to_user(space, near_limit, &replacement, sizeof(replacement))) return fail();
    if (copy_from_user(space, &check, ~static_cast<vaddr_t>(0) - 3, sizeof(check)))
        return fail();

    destroy(space);
    return true;
}

// A page fault at a demand-zero user address must only be resolved when it was
// taken from Ring 3. The same address faulted from kernel mode stays unmapped.
static bool address_space_kernel_fault_guard(usize) {
    using namespace nord::mm::address_space;

    AddressSpace space;
    if (!create(space)) return false;
    auto fail = [&]() {
        destroy(space);
        return false;
    };

    vaddr_t mapping = 0;
    if (!mmap(space, 0, TEST_PAGE, 3, 0x22, mapping)) return fail();

    const u64 before = mm::pmm::used_bytes();
    // Kernel CS (RPL 0), write fault into a valid user demand region.
    if (nord::arch::try_handle_user_page_fault(&space, 0x08, mapping, 0x02))
        return fail();
    if (mm::pmm::used_bytes() != before) return fail();

    // User CS (RPL 3) at the same address is a normal demand fault.
    if (!nord::arch::try_handle_user_page_fault(&space, 0x23, mapping, 0x02))
        return fail();
    if (mm::pmm::used_bytes() == before) return fail();

    u64 value = ~static_cast<u64>(0);
    if (!copy_from_user(space, &value, mapping, sizeof(value)) || value != 0)
        return fail();

    destroy(space);
    return true;
}

namespace {

namespace fdtest = nord::fs::fd;
namespace fderr = nord::errno;

void erase_file_by_name(const char* name) {
    nvmfs::NodeInfo info{};
    nvmfs::Error error;
    if (nvmfs::find_name(name, nvmfs::NodeType::file, info))
        nvmfs::erase(info.id, error);
}

bool fd_open_write_read_cycle(usize) {
    erase_file_by_name("fd-cycle");
    auto* table = fdtest::create(false);
    if (!table) return false;
    bool ok = true;
    const char data[] = "hello fd";
    constexpr usize length = sizeof(data) - 1;
    fdtest::Fd descriptor = fdtest::open(
        table, "fd-cycle", fdtest::O_CREAT | fdtest::O_RDWR | fdtest::O_TRUNC, 0600);
    if (descriptor < 0) ok = false;
    if (ok && fdtest::write(table, descriptor, data, length)
            != static_cast<i64>(length)) ok = false;
    if (ok && fdtest::close(table, descriptor) != 0) ok = false;

    if (ok) {
        descriptor = fdtest::open(table, "fd-cycle", fdtest::O_RDONLY, 0);
        if (descriptor < 0) ok = false;
    }
    char buffer[16]{};
    if (ok) {
        const i64 read_size = fdtest::read(table, descriptor, buffer, sizeof(buffer));
        if (read_size != static_cast<i64>(length)
            || memcmp(buffer, data, length) != 0) ok = false;
    }
    if (ok && fdtest::read(table, descriptor, buffer, sizeof(buffer)) != 0) ok = false;
    if (ok) fdtest::close(table, descriptor);
    fdtest::destroy(table);
    erase_file_by_name("fd-cycle");
    return ok;
}

bool fd_partial_read_eof(usize) {
    erase_file_by_name("fd-partial");
    auto* table = fdtest::create(false);
    if (!table) return false;
    bool ok = true;
    const char data[] = "abcdef";
    fdtest::Fd descriptor = fdtest::open(
        table, "fd-partial", fdtest::O_CREAT | fdtest::O_RDWR | fdtest::O_TRUNC, 0600);
    if (descriptor < 0) ok = false;
    if (ok && fdtest::write(table, descriptor, data, 6) != 6) ok = false;
    if (ok) fdtest::close(table, descriptor);

    if (ok) {
        descriptor = fdtest::open(table, "fd-partial", fdtest::O_RDONLY, 0);
        if (descriptor < 0) ok = false;
    }
    char buffer[8]{};
    const char* expected[] = {"ab", "cd", "ef"};
    for (usize i = 0; ok && i < 3; ++i) {
        const i64 read_size = fdtest::read(table, descriptor, buffer, 2);
        if (read_size != 2 || memcmp(buffer, expected[i], 2) != 0) ok = false;
    }
    if (ok && fdtest::read(table, descriptor, buffer, 2) != 0) ok = false;
    if (ok) fdtest::close(table, descriptor);
    fdtest::destroy(table);
    erase_file_by_name("fd-partial");
    return ok;
}

bool fd_dup_shares_offset(usize) {
    erase_file_by_name("fd-dup");
    auto* table = fdtest::create(false);
    if (!table) return false;
    const usize before = fdtest::open_file_count();
    bool ok = true;
    fdtest::Fd writer = fdtest::open(
        table, "fd-dup", fdtest::O_CREAT | fdtest::O_RDWR | fdtest::O_TRUNC, 0600);
    if (writer < 0) ok = false;
    if (ok && fdtest::write(table, writer, "hello", 5) != 5) ok = false;
    if (ok) fdtest::close(table, writer);
    fdtest::Fd first = -1;
    if (ok) {
        first = fdtest::open(table, "fd-dup", fdtest::O_RDONLY, 0);
        if (first < 0) ok = false;
    }
    fdtest::Fd second = -1;
    if (ok) {
        second = fdtest::dup(table, first);
        if (second < 0 || second == first) ok = false;
    }
    char buffer[4]{};
    i64 r1 = -1;
    i64 r2 = -1;
    i64 r3 = -1;
    if (ok) {
        r1 = fdtest::read(table, first, buffer, 2);
        if (r1 != 2 || memcmp(buffer, "he", 2) != 0) ok = false;
    }
    if (ok) {
        r2 = fdtest::read(table, second, buffer, 2);
        if (r2 != 2 || memcmp(buffer, "ll", 2) != 0) ok = false;
    }
    if (ok && fdtest::close(table, first) != 0) ok = false;
    if (ok) {
        r3 = fdtest::read(table, second, buffer, 2);
        if (r3 != 1 || buffer[0] != 'o') ok = false;
    }
    if (ok) fdtest::close(table, second);
    if (fdtest::open_file_count() != before) ok = false;
    fdtest::destroy(table);
    erase_file_by_name("fd-dup");
    return ok;
}

bool fd_table_isolation_and_inheritance(usize) {
    erase_file_by_name("fd-iso");
    auto* first = fdtest::create(false);
    auto* second = fdtest::create(false);
    if (!first || !second) {
        fdtest::destroy(first);
        fdtest::destroy(second);
        return false;
    }
    bool ok = true;
    fdtest::Fd descriptor = fdtest::open(
        first, "fd-iso", fdtest::O_CREAT | fdtest::O_RDWR | fdtest::O_TRUNC, 0600);
    if (descriptor < 0) ok = false;
    if (ok && fdtest::write(first, descriptor, "abc", 3) != 3) ok = false;
    char buffer[4]{};
    if (ok && fdtest::read(second, descriptor, buffer, 1) != fderr::make(fderr::EBADF))
        ok = false;

    auto* inherited = fdtest::copy(first);
    if (!inherited) ok = false;
    if (ok && fdtest::read(inherited, descriptor, buffer, 1) != 0) ok = false;
    if (ok && fdtest::write(first, descriptor, "d", 1) != 1) ok = false;
    // Both descriptors share the same open-file offset, now at EOF.
    if (ok && fdtest::read(inherited, descriptor, buffer, 1) != 0) ok = false;
    fdtest::Kind kind = fdtest::Kind::file;
    u32 flags = 0;
    u64 offset_first = 0;
    u64 offset_inherited = 0;
    if (ok && (!fdtest::describe(first, descriptor, kind, flags, offset_first)
               || !fdtest::describe(inherited, descriptor, kind, flags, offset_inherited)
               || offset_first != offset_inherited)) ok = false;
    if (ok && fdtest::close(first, descriptor) != 0) ok = false;
    if (ok && fdtest::read(inherited, descriptor, buffer, 1) != 0) ok = false;

    fdtest::destroy(inherited);
    fdtest::destroy(first);
    fdtest::destroy(second);
    erase_file_by_name("fd-iso");
    return ok;
}

bool fd_standard_descriptors(usize) {
    auto* table = fdtest::create(true);
    if (!table) return false;
    bool ok = true;
    fdtest::Kind kind = fdtest::Kind::file;
    u32 flags = 0;
    u64 offset = 0;
    if (!fdtest::describe(table, 0, kind, flags, offset)
        || kind != fdtest::Kind::console_in
        || (flags & fdtest::O_ACCMODE) != fdtest::O_RDONLY) ok = false;
    if (!fdtest::describe(table, 1, kind, flags, offset)
        || kind != fdtest::Kind::console_out
        || (flags & fdtest::O_ACCMODE) != fdtest::O_WRONLY) ok = false;
    if (!fdtest::describe(table, 2, kind, flags, offset)
        || kind != fdtest::Kind::console_err
        || (flags & fdtest::O_ACCMODE) != fdtest::O_WRONLY) ok = false;

    fdtest::Fd duplicates[3] = {-1, -1, -1};
    for (usize i = 0; i < 3; ++i) {
        duplicates[i] = fdtest::dup(table, static_cast<fdtest::Fd>(i));
        if (duplicates[i] < 3) ok = false;
    }
    for (usize i = 0; i < 3; ++i)
        if (duplicates[i] >= 0) fdtest::close(table, duplicates[i]);

    const char out[] = "fd stdout ok\n";
    const char err[] = "fd stderr ok\n";
    if (ok && fdtest::write(table, 1, out, sizeof(out) - 1)
            != static_cast<i64>(sizeof(out) - 1)) ok = false;
    if (ok && fdtest::write(table, 2, err, sizeof(err) - 1)
            != static_cast<i64>(sizeof(err) - 1)) ok = false;
    char buffer[2]{};
    if (ok && fdtest::read(table, 0, buffer, 0) != 0) ok = false;
    if (ok && fdtest::read(table, 1, buffer, 1) != fderr::make(fderr::EBADF))
        ok = false;
    if (ok && fdtest::write(table, 0, buffer, 1) != fderr::make(fderr::EBADF))
        ok = false;
    fdtest::destroy(table);
    return ok;
}

bool fd_error_paths(usize) {
    auto* table = fdtest::create(true);
    if (!table) return false;
    bool ok = true;
    char byte = 0;
    if (fdtest::open(table, "", 0, 0) >= 0) ok = false;
    if (fdtest::open(table, "fd-missing", fdtest::O_RDONLY, 0)
        != fderr::make(fderr::ENOENT)) ok = false;
    if (fdtest::open(table, "fd-missing", 0x80000000U, 0)
        != fderr::make(fderr::EINVAL)) ok = false;
    if (fdtest::read(table, -1, &byte, 1) != fderr::make(fderr::EBADF)) ok = false;
    if (fdtest::write(table, 999, &byte, 1) != fderr::make(fderr::EBADF)) ok = false;
    if (fdtest::close(table, -1) != fderr::make(fderr::EBADF)) ok = false;
    if (fdtest::dup(table, -1) != fderr::make(fderr::EBADF)) ok = false;
    if (fdtest::read(table, 0, nullptr, 1) != fderr::make(fderr::EFAULT)) ok = false;
    if (fdtest::write(table, 1, nullptr, 1) != fderr::make(fderr::EFAULT)) ok = false;

    nvmfs::NodeId node = 0;
    nvmfs::Error error;
    if (nvmfs::create(nvmfs::NodeType::file, "fd-rights", 0, node, error)) {
        nvmfs::set_rights(node, 0, error);
        if (fdtest::open(table, "fd-rights", fdtest::O_RDONLY, 0)
            != fderr::make(fderr::EACCES)) ok = false;
        nvmfs::set_rights(node, static_cast<u8>(nvmfs::Right::all), error);
        nvmfs::erase(node, error);
    }
    fdtest::destroy(table);
    return ok;
}

// The fds program drives open/close/read/write/dup through the SYSCALL entry
// point, uses int 0x80 for a legacy write, and leaves one descriptor open on
// exit. The parent verifies the data, EOF/dup semantics, and that the exited
// task released every open-file description.
static bool process_spawn_fds(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();
    erase_file_by_name("fd-syscall");
    erase_file_by_name("fd-leak");

    const char* argv[] = {"fds", nullptr};
    const char* envp[] = {nullptr};
    const usize open_before = fdtest::open_file_count();
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    bool ok = process::spawn("fds", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid && status == 0;
    if (fdtest::open_file_count() != open_before) ok = false;

    nvmfs::NodeInfo data{};
    if (!nvmfs::find_name("fd-syscall", nvmfs::NodeType::file, data)
        || data.stream_size != 15
        || memcmp(data.stream, "fd-syscall-data", 15) != 0) ok = false;
    nvmfs::NodeInfo leak{};
    if (!nvmfs::find_name("fd-leak", nvmfs::NodeType::file, leak)
        || leak.stream_size != 12
        || memcmp(leak.stream, "fd-leak-data", 12) != 0) ok = false;

    erase_file_by_name("fd-syscall");
    erase_file_by_name("fd-leak");
    return ok;
}

static bool process_spawn_sysret_bad_rsp(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* argv[] = {"sysret-bad", nullptr};
    const char* envp[] = {nullptr};
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    return process::spawn("sysret-bad", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid
        && status == 128 + 13;
}

static bool process_spawn_regs(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* argv[] = {"regs", nullptr};
    const char* envp[] = {nullptr};
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    return process::spawn("regs", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid
        && status == 0;
}

// The df program sets DF, enters through int 0x80 and native SYSCALL (the
// latter blocks in sleep_ms so a timer IRQ is also delivered), and verifies
// both that user DF survives and that the kernel entry probe saw no violation.
static bool process_spawn_df(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();
    nord::arch::reset_direction_flag_probe();
    nord::arch::enable_direction_flag_probe(true);

    const char* argv[] = {"df", nullptr};
    const char* envp[] = {nullptr};
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    const bool ok = process::spawn("df", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid
        && status == 0 && nord::arch::direction_flag_violations() == 0;

    nord::arch::enable_direction_flag_probe(false);
    nord::arch::reset_direction_flag_probe();
    return ok;
}

// A non-canonical user RSP saved by int 0x80 must be rejected by the legacy
// dispatcher itself, not by a subsequent #GP while returning to Ring 3.
static bool process_spawn_int80_bad(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* argv[] = {"int80-bad", nullptr};
    const char* envp[] = {nullptr};
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    return process::spawn("int80-bad", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid
        && status == 128 + 13;
}

// SYS_READ and IPC receive must validate writable user memory before touching
// file offsets, console input, or the message queue.
static bool process_spawn_read_guard(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();
    erase_file_by_name("read_guard");

    const char* argv[] = {"read-guard", nullptr};
    const char* envp[] = {nullptr};
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    bool ok = process::spawn("read-guard", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid
        && status == 0;

    nvmfs::NodeInfo data{};
    if (!nvmfs::find_name("read_guard", nvmfs::NodeType::file, data)
        || data.stream_size != 8
        || memcmp(data.stream, "ABCDEFGH", 8) != 0) ok = false;

    erase_file_by_name("read_guard");
    return ok;
}


namespace {

namespace sigtest = nord::process::signals;
using nord::arch::scheduler::State;

volatile u64 g_signal_child_ready;
volatile u64 g_signal_sleep_loops;
volatile u32 g_signal_target_pid;
volatile i64 g_signal_permission_result;
nord::fs::fd::Table* volatile g_signal_read_table;

void signal_sleep_forever() {
    g_signal_child_ready = 1;
    for (;;) {
        nord::arch::scheduler::sleep_ms(1000);
        g_signal_sleep_loops = g_signal_sleep_loops + 1;
    }
}

void signal_sleep_owner() {
    const u32 self = nord::arch::scheduler::current_id();
    g_signal_permission_result = sigtest::send(self, g_signal_target_pid,
                                               sigtest::SIGTERM);
    nord::arch::scheduler::exit_current(
        g_signal_permission_result == -nord::errno::EPERM ? 0 : 1);
}

void signal_read_child() {
    auto* table = nord::fs::fd::create(true);
    if (!table) nord::arch::scheduler::exit_current(1);
    g_signal_read_table = table;
    const u32 self = nord::arch::scheduler::current_id();
    if (!nord::arch::keyboard::request_focus(self)) {
        nord::fs::fd::destroy(table);
        nord::arch::scheduler::exit_current(2);
    }
    g_signal_child_ready = 1;
    char character = 0;
    (void)nord::fs::fd::read(table, 0, &character, 1);
    nord::arch::keyboard::release_focus(self);
    nord::fs::fd::destroy(table);
    nord::arch::scheduler::exit_current(3);
}

bool task_state(u32 id, State& state) {
    for (usize i = 0; i < nord::arch::scheduler::count(); ++i) {
        nord::arch::scheduler::TaskInfo info{};
        if (!nord::arch::scheduler::at(i, info) || info.id != id) continue;
        state = info.state;
        return true;
    }
    return false;
}

bool wait_for_state(u32 id, State expected, bool& reached) {
    using nord::arch::scheduler::yield;
    for (u64 spin = 0; spin < 400000; ++spin) {
        State state{};
        if (!task_state(id, state)) { reached = false; return true; }
        if (state == expected) { reached = true; return true; }
        yield();
    }
    reached = false;
    return false;
}

bool reap_child(u32 id, i32 expected) {
    i32 status = -1;
    u32 child = 0;
    return nord::arch::scheduler::wait(static_cast<i32>(id), status, child)
        && child == id && status == expected;
}

bool spawn_sleeper(const char* name, u32& id) {
    g_signal_child_ready = 0;
    id = 0;
    if (!nord::arch::scheduler::create(name, &signal_sleep_forever, id)) return false;
    using nord::arch::scheduler::yield;
    for (u64 spin = 0; spin < 400000 && !g_signal_child_ready; ++spin) yield();
    return g_signal_child_ready != 0;
}

void orphan_sleep_forever() {
    for (;;) nord::arch::scheduler::sleep_ms(1000);
}

// The parent kills its sleeping child, waits until the child is a zombie that
// has not yet released resources, and exits without wait(). destroy_task() must
// reclaim that zombie instead of leaving it reparented and leaked.
void orphan_parent() {
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::exit_current;
    using nord::arch::scheduler::yield;

    const u32 self = current_id();
    u32 child = 0;
    if (!create("orphan-child", &orphan_sleep_forever, child)) exit_current(1);

    State state{};
    for (u64 spin = 0; spin < 400000; ++spin) {
        if (task_state(child, state) && state == State::blocked) break;
        yield();
    }
    if (!task_state(child, state) || state != State::blocked) exit_current(2);

    if (sigtest::send(self, child, sigtest::SIGKILL) != 0) exit_current(3);
    for (u64 spin = 0; spin < 400000; ++spin) {
        if (task_state(child, state) && state == State::zombie) break;
        yield();
    }
    if (!task_state(child, state) || state != State::zombie) exit_current(4);

    // No wait(): the zombie is still owned by this parent.
    exit_current(0);
}

} // namespace

// A parent that exits with an uncollected zombie child must not leak the
// child's task record, kernel stack, descriptor table or address space.
static bool scheduler_orphan_zombie_reclaim(usize) {
    using nord::arch::scheduler::count;
    using nord::arch::scheduler::create;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    const u64 pmm_before = mm::pmm::used_bytes();
    const usize tasks_before = count();
    const usize fds_before = nord::fs::fd::open_file_count();

    u32 parent = 0;
    if (!create("orphan-parent", &orphan_parent, parent)) return false;
    i32 status = -1;
    u32 child = 0;
    if (!wait(static_cast<i32>(parent), status, child)
        || child != parent || status != 0) return false;

    return mm::pmm::used_bytes() == pmm_before
        && count() == tasks_before
        && nord::fs::fd::open_file_count() == fds_before;
}

// Argument validation, signal 0 existence checks, invalid numbers and missing
// PIDs all take the same path as the user-space kill syscall.
static bool signals_kill_validation(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    u32 id = 0;
    if (!spawn_sleeper("signal-validation", id)) return false;
    bool ok = true;
    if (sigtest::kill(static_cast<i64>(id), 0) != 0) ok = false;
    if (sigtest::send(0, static_cast<i64>(id), 123) != -nord::errno::EINVAL) ok = false;
    if (sigtest::send(0, static_cast<i64>(id), -1) != -nord::errno::EINVAL) ok = false;
    if (sigtest::send(0, 0, sigtest::SIGTERM) != -nord::errno::ESRCH) ok = false;
    if (sigtest::send(0, 0xFFFFFF00LL, sigtest::SIGTERM) != -nord::errno::ESRCH) ok = false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGKILL) != 0) ok = false;
    ok = ok && reap_child(id, 128 + static_cast<i32>(sigtest::SIGKILL));
    return ok;
}

// Every supported signal has default terminate semantics. Repeated posts of a
// still-pending signal collapse into one bit, and SIGKILL wins over a lower
// priority signal queued in the same mask.
static bool signals_default_actions(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    struct Case { u32 signal; i32 status; };
    const Case cases[] = {
        {sigtest::SIGTERM, 128 + 15},
        {sigtest::SIGKILL, 128 + 9},
        {sigtest::SIGINT, 128 + 2},
    };

    for (const Case& item : cases) {
        u32 id = 0;
        if (!spawn_sleeper("signal-default", id)) return false;
        if (sigtest::send(0, static_cast<i64>(id), item.signal) != 0) return false;
        if (sigtest::send(0, static_cast<i64>(id), item.signal) != 0) return false;
        if (!reap_child(id, item.status)) return false;
    }

    u32 id = 0;
    if (!spawn_sleeper("signal-priority", id)) return false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGTERM) != 0) return false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGKILL) != 0) return false;
    return reap_child(id, 128 + 9);
}

// SIGKILL must wake a process parked in sleep_ms and retire it instead of
// leaving it blocked until its (far) deadline.
static bool signals_wake_blocked_sleep(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    g_signal_sleep_loops = 0;
    u32 id = 0;
    if (!spawn_sleeper("signal-sleep", id)) return false;
    bool blocked = false;
    if (!wait_for_state(id, State::blocked, blocked) || !blocked) return false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGKILL) != 0) return false;
    const bool ok = reap_child(id, 128 + 9);
    return ok && g_signal_sleep_loops == 0;
}

// A task blocked in descriptor 0 read (keyboard waiter list) is woken by the
// signal, retired, and leaves neither focus nor a waiter behind.
static bool signals_wake_blocked_read(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;
    if (nord::arch::keyboard::focus_owner() != 0) return true;

    const u64 waiters_before = nord::arch::keyboard::test_waiter_count();
    const usize files_before = nord::fs::fd::open_file_count();
    g_signal_child_ready = 0;
    g_signal_read_table = nullptr;
    u32 id = 0;
    if (!nord::arch::scheduler::create("signal-read", &signal_read_child, id))
        return false;
    using nord::arch::scheduler::yield;
    for (u64 spin = 0; spin < 400000 && !g_signal_child_ready; ++spin) yield();
    if (!g_signal_child_ready) return false;

    bool blocked = false;
    if (!wait_for_state(id, State::blocked, blocked) || !blocked) return false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGKILL) != 0) return false;
    const bool reaped = reap_child(id, 128 + 9);
    auto* table = g_signal_read_table;
    g_signal_read_table = nullptr;
    nord::fs::fd::destroy(table);
    return reaped && nord::arch::keyboard::focus_owner() == 0
        && nord::arch::keyboard::test_waiter_count() == waiters_before
        && nord::fs::fd::open_file_count() == files_before;
}

// A task may signal itself and its own children, but not an unrelated sibling.
static bool signals_permission(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    u32 target = 0;
    if (!spawn_sleeper("signal-perm-target", target)) return false;
    g_signal_target_pid = target;
    g_signal_permission_result = 0;

    u32 sender = 0;
    if (!nord::arch::scheduler::create("signal-perm-sender", &signal_sleep_owner, sender)) {
        sigtest::send(0, static_cast<i64>(target), sigtest::SIGKILL);
        reap_child(target, 128 + 9);
        return false;
    }
    const bool denied = reap_child(sender, 0)
        && g_signal_permission_result == -nord::errno::EPERM;

    const bool killed = sigtest::send(0, static_cast<i64>(target), sigtest::SIGKILL) == 0
        && reap_child(target, 128 + 9);
    return denied && killed;
}

// Signalling an already-retired PID returns ESRCH and cannot release the same
// resources twice. The second cycle also proves no page/descriptor leaks.
static bool signals_isolation_and_resources(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    auto cycle = [&]() -> bool {
        u32 first = 0;
        u32 second = 0;
        if (!spawn_sleeper("signal-iso-a", first)) return false;
        if (!spawn_sleeper("signal-iso-b", second)) return false;
        bool blocked_a = false;
        bool blocked_b = false;
        if (!wait_for_state(first, State::blocked, blocked_a) || !blocked_a) return false;
        if (!wait_for_state(second, State::blocked, blocked_b) || !blocked_b) return false;

        if (sigtest::send(0, static_cast<i64>(first), sigtest::SIGTERM) != 0) return false;
        if (!reap_child(first, 128 + 15)) return false;

        bool still_blocked = false;
        State state{};
        if (!task_state(second, state) || state != State::blocked) return false;
        still_blocked = true;

        if (sigtest::send(0, static_cast<i64>(second), sigtest::SIGKILL) != 0) return false;
        return still_blocked && reap_child(second, 128 + 9);
    };

    if (!cycle()) return false;
    const u64 baseline_pmm = mm::pmm::used_bytes();
    const usize baseline_tasks = nord::arch::scheduler::count();
    const usize baseline_fds = nord::fs::fd::open_file_count();
    if (!cycle()) return false;
    return mm::pmm::used_bytes() == baseline_pmm
        && nord::arch::scheduler::count() == baseline_tasks
        && nord::fs::fd::open_file_count() == baseline_fds;
}

// Ctrl+C uses the shell's foreground registration. Only that PID is targeted;
// a background child remains blocked, and an empty foreground is a no-op.
static bool signals_foreground_target(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    u32 foreground = 0;
    u32 background = 0;
    if (!spawn_sleeper("signal-fg", foreground)) return false;
    if (!spawn_sleeper("signal-bg", background)) return false;
    bool fg_blocked = false;
    bool bg_blocked = false;
    if (!wait_for_state(foreground, State::blocked, fg_blocked) || !fg_blocked)
        return false;
    if (!wait_for_state(background, State::blocked, bg_blocked) || !bg_blocked)
        return false;

    sigtest::set_foreground(foreground);
    if (!sigtest::interrupt_foreground()) return false;
    if (!reap_child(foreground, 128 + 2)) return false;
    sigtest::clear_foreground(foreground);

    State state{};
    if (!task_state(background, state) || state != State::blocked) return false;
    sigtest::set_foreground(0);
    if (sigtest::interrupt_foreground()) return false;

    const bool killed = sigtest::send(0, static_cast<i64>(background), sigtest::SIGKILL) == 0
        && reap_child(background, 128 + 9);
    return killed;
}

// Delivery is deferred to a scheduling safe point: a zombie is not signalable
// again, and reaping it once returns the original status.
static bool signals_zombie_repeat(usize) {
    using nord::arch::scheduler::current_id;
    if (current_id() == 0) return true;

    u32 id = 0;
    if (!spawn_sleeper("signal-zombie", id)) return false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGKILL) != 0) return false;
    bool zombie = false;
    if (!wait_for_state(id, State::zombie, zombie) || !zombie) return false;
    if (sigtest::send(0, static_cast<i64>(id), sigtest::SIGTERM) != -nord::errno::ESRCH)
        return false;
    return reap_child(id, 128 + 9);
}

// The user-space kill ABI: spawn a child, signal it, verify the exit status,
// and ensure the built-in images do not leak resources across runs.
static bool process_spawn_signal(usize) {
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();

    const char* argv[] = {"signal", nullptr};
    const char* envp[] = {nullptr};
    auto run = [&]() -> bool {
        u32 pid = 0;
        i32 status = -1;
        u32 child = 0;
        return process::spawn("signal", argv, envp, pid) && pid
            && wait(static_cast<i32>(pid), status, child)
            && child == pid && status == 0;
    };

    if (!run()) return false;
    const u64 baseline = mm::pmm::used_bytes();
    return run() && mm::pmm::used_bytes() == baseline;
}

static bool syscall_nmi_entry(usize) {
    using nord::arch::cpu::current;
    using nord::arch::scheduler::current_id;
    using nord::arch::scheduler::wait;

    if (current_id() == 0) return true;
    process::install_builtins();
    erase_file_by_name("fd-syscall");
    erase_file_by_name("fd-leak");

    nord::arch::reset_nmi_test();
    current().nmi_probe = 1;

    const char* argv[] = {"fds", nullptr};
    const char* envp[] = {nullptr};
    u32 pid = 0;
    i32 status = -1;
    u32 child = 0;
    bool ok = process::spawn("fds", argv, envp, pid) && pid
        && wait(static_cast<i32>(pid), status, child) && child == pid
        && status == 0;
    ok = ok && current().nmi_probe == 0;
    ok = ok && nord::arch::nmi_count() >= 1;
    ok = ok && nord::arch::nmi_ist_count() >= 1;

    erase_file_by_name("fd-syscall");
    erase_file_by_name("fd-leak");
    return ok;
}

// The entry-probe counter itself must observe DF only while enabled. The user
// df program exercises the real entry stubs; this checks the test harness.
static bool isr_direction_flag_probe(usize) {
    nord::arch::reset_direction_flag_probe();
    nord::arch::enable_direction_flag_probe(true);
    asm volatile("std" ::: "cc", "memory");
    nord::arch::isr_entry_probe_check();
    asm volatile("cld" ::: "cc", "memory");
    bool ok = nord::arch::direction_flag_violations() == 1;

    asm volatile("std" ::: "cc", "memory");
    nord::arch::isr_entry_probe_check();
    asm volatile("cld" ::: "cc", "memory");
    ok = ok && nord::arch::direction_flag_violations() == 2;

    nord::arch::enable_direction_flag_probe(false);
    asm volatile("std" ::: "cc", "memory");
    nord::arch::isr_entry_probe_check();
    asm volatile("cld" ::: "cc", "memory");
    ok = ok && nord::arch::direction_flag_violations() == 2;
    nord::arch::reset_direction_flag_probe();
    return ok;
}

} // namespace

namespace {

// Setting RSP to an invalid value makes the CPU fault while trying to push
// the exception frame onto that same stack. Delivering the second fault on
// the broken stack is impossible, so it escalates to #DF and the IST entry
// takes over. This exercises the same entry path as a real stack overflow,
// but deterministically and without scribbling over adjacent heap memory.
[[noreturn]] __attribute__((naked)) void stack_overflow_trap() {
    __asm__ __volatile__(
        "movq $0, %rsp\n\t"
        "pushq %rax\n\t"
        "ud2\n\t");
}

} // namespace

[[noreturn]] void trigger_kernel_stack_overflow() {
    kprintf("[ist] exhausting the kernel stack...\n");
    stack_overflow_trap();
}

// Auto-registration at static initialization
static bool register_once = []() -> bool {
    TestSuite::register_test("memory_heap_allocate_deallocate", 3, &memory_heap_allocate_deallocate);
    TestSuite::register_test("memory_pmm_allocate_page", 3, &memory_pmm_allocate_page);
    TestSuite::register_test("memory_pmm_boundaries", 2, &memory_pmm_boundaries);
    TestSuite::register_test("memory_heap_boundaries", 2, &memory_heap_boundaries);
    TestSuite::register_test("memory_address_space_create", 3, &memory_address_space_create);
    TestSuite::register_test("ipc_queue_boundaries", 1, &ipc_queue_boundaries);
    TestSuite::register_test("nvmfs_snapshot_corruption", 1, &nvmfs_snapshot_corruption);
    TestSuite::register_test("storage_snapshot_corruption", 1, &storage_snapshot_corruption);
    TestSuite::register_test("scheduler_switch_count", 5, &scheduler_switch_count);
    TestSuite::register_test("scheduler_many_tasks", 1, &scheduler_many_tasks);
    TestSuite::register_test("process_lifecycle", 2, &process_lifecycle);
    TestSuite::register_test("process_spawn_argv", 1, &process_spawn_argv);
    TestSuite::register_test("process_spawn_mem", 1, &process_spawn_mem);
    TestSuite::register_test("process_spawn_exec", 1, &process_spawn_exec);
    TestSuite::register_test("process_spawn_fds", 1, &process_spawn_fds);
    TestSuite::register_test("process_spawn_sysret_bad_rsp", 1, &process_spawn_sysret_bad_rsp);
    TestSuite::register_test("process_spawn_regs", 1, &process_spawn_regs);
    TestSuite::register_test("process_spawn_df", 1, &process_spawn_df);
    TestSuite::register_test("process_spawn_int80_bad", 1, &process_spawn_int80_bad);
    TestSuite::register_test("process_spawn_read_guard", 1, &process_spawn_read_guard);
    TestSuite::register_test("process_spawn_signal", 1, &process_spawn_signal);
    TestSuite::register_test("scheduler_orphan_zombie_reclaim", 1, &scheduler_orphan_zombie_reclaim);
    TestSuite::register_test("signals_kill_validation", 1, &signals_kill_validation);
    TestSuite::register_test("signals_default_actions", 1, &signals_default_actions);
    TestSuite::register_test("signals_wake_blocked_sleep", 1, &signals_wake_blocked_sleep);
    TestSuite::register_test("signals_wake_blocked_read", 1, &signals_wake_blocked_read);
    TestSuite::register_test("signals_permission", 1, &signals_permission);
    TestSuite::register_test("signals_isolation_and_resources", 1, &signals_isolation_and_resources);
    TestSuite::register_test("signals_zombie_repeat", 1, &signals_zombie_repeat);
    TestSuite::register_test("signals_foreground_target", 1, &signals_foreground_target);
    TestSuite::register_test("syscall_nmi_entry", 1, &syscall_nmi_entry);
    TestSuite::register_test("isr_direction_flag_probe", 1, &isr_direction_flag_probe);
    TestSuite::register_test("fd_stdin_semantics", 1, &fd_stdin_semantics);
    TestSuite::register_test("syscall_return_context", 1, &syscall_return_context);
    TestSuite::register_test("syscall_abi_version_and_ids", 1, &syscall_abi_version_and_ids);
    TestSuite::register_test("syscall_abi_shared_constants", 1, &syscall_abi_shared_constants);
    TestSuite::register_test("syscall_abi_unknown_id", 1, &syscall_abi_unknown_id);
    TestSuite::register_test("fd_open_write_read_cycle", 1, &fd_open_write_read_cycle);
    TestSuite::register_test("fd_partial_read_eof", 1, &fd_partial_read_eof);
    TestSuite::register_test("fd_dup_shares_offset", 1, &fd_dup_shares_offset);
    TestSuite::register_test("fd_table_isolation_and_inheritance", 1, &fd_table_isolation_and_inheritance);
    TestSuite::register_test("fd_standard_descriptors", 1, &fd_standard_descriptors);
    TestSuite::register_test("fd_error_paths", 1, &fd_error_paths);
    TestSuite::register_test("scheduler_sleep_wake", 2, &scheduler_sleep_wake);
    TestSuite::register_test("ipc_blocking_receive", 1, &ipc_blocking_receive);
    TestSuite::register_test("nvmfs_node_capacity", 1, &nvmfs_node_capacity);
    TestSuite::register_test("memory_task_stack_guard", 3, &memory_task_stack_guard);
    TestSuite::register_test("fpu_xmm_context_switch", 1, &fpu_xmm_context_switch);
    TestSuite::register_test("keyboard_queue_order", 5, &keyboard_queue_order);
    TestSuite::register_test("keyboard_full_queue_drops", 3, &keyboard_full_queue_drops);
    TestSuite::register_test("keyboard_waiter_list", 3, &keyboard_waiter_list);
    TestSuite::register_test("keyboard_focus_rules", 3, &keyboard_focus_rules);
    TestSuite::register_test("keyboard_read_char_blocking", 2, &keyboard_read_char_blocking);
    TestSuite::register_test("address_space_copy_invalid", 3, &address_space_copy_invalid);
    TestSuite::register_test("address_space_user_validation", 2, &address_space_user_validation);
    TestSuite::register_test("address_space_user_memory", 2, &address_space_user_memory);
    TestSuite::register_test("address_space_brk_semantics", 2, &address_space_brk_semantics);
    TestSuite::register_test("address_space_mmap_protections", 2, &address_space_mmap_protections);
    TestSuite::register_test("address_space_reclaim", 2, &address_space_reclaim);
    TestSuite::register_test("address_space_copy_page_boundaries", 2, &address_space_copy_page_boundaries);
    TestSuite::register_test("address_space_copy_rejections", 2, &address_space_copy_rejections);
    TestSuite::register_test("address_space_kernel_fault_guard", 2, &address_space_kernel_fault_guard);
    g_tests_registered = true;
    return true;
}();

} // namespace nord::test