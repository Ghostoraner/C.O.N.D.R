#pragma once
#include <nord/types.hpp>

namespace nord::mm::address_space {

// A demand-paged anonymous mapping created by mmap(). The kernel records the
// permissions here and materializes zero-filled pages on the first fault.
// `readable` is false only for PROT_NONE mappings; on x86 PROT_WRITE and
// PROT_EXEC also imply read access.
struct UserMapping {
    vaddr_t start;
    vaddr_t end;
    bool readable;
    bool writable;
    bool executable;
};

static constexpr usize MAX_USER_MAPPINGS = 32;

struct AddressSpace {
    paddr_t root;
    vaddr_t user_base;
    vaddr_t user_limit;
    u16 pml4_index;

    // Program break ("brk") range. `brk_current` moves with the brk() syscall
    // and pages inside [brk_start, brk_current) are demand-zero.
    vaddr_t brk_start;
    vaddr_t brk_current;
    vaddr_t brk_limit;

    // Anonymous mmap region. It grows upward from `mmap_base`; pages inside
    // [mmap_base, mmap_current) are backed by the mappings below.
    vaddr_t mmap_base;
    vaddr_t mmap_current;
    vaddr_t mmap_limit;
    UserMapping mappings[MAX_USER_MAPPINGS];
    usize mapping_count;
};

static constexpr vaddr_t USER_SLOT_SIZE = 0x0000008000000000ULL;

// The access that triggered a page fault. On x86-64 the error code carries the
// instruction-fetch bit separately from read/write, so execution must be
// checked against PROT_EXEC instead of being treated as a read.
enum class FaultAccess {
    read,
    write,
    execute,
};

bool create(AddressSpace& space);
void destroy(AddressSpace& space);
// Records the boot-time kernel PML4 so new address spaces always clone the
// kernel mappings even when create() is called from a Ring 3 syscall.
void set_kernel_root(paddr_t root);
bool map_page(AddressSpace& space, vaddr_t virtual_address, paddr_t physical_address,
              bool writable, bool executable = false);
bool allocate_page(AddressSpace& space, vaddr_t virtual_address,
                   bool writable, bool executable = false);
// Changes the permissions of an existing 4 KiB user mapping.
bool protect_page(AddressSpace& space, vaddr_t virtual_address,
                  bool writable, bool executable);
// Adjusts the program break to the exact `requested` address (no rounding).
// A null `requested` address queries the current break. Page granularity is
// applied only when pages are materialized or released. Returns false when the
// new break lies outside [brk_start, brk_limit].
bool brk(AddressSpace& space, vaddr_t requested, vaddr_t& result);
// Creates a demand-paged anonymous mapping of at least `length` bytes.
// `hint` is accepted for ABI compatibility; anonymous pages are always placed
// in the private mmap region. `prot` uses the usual PROT_* bits (PROT_READ = 1,
// PROT_WRITE = 2, PROT_EXEC = 4; PROT_NONE = 0). `flags` must contain
// MAP_ANONYMOUS (0x20) and may contain MAP_PRIVATE (0x02); unsupported prot or
// flag bits are rejected instead of being ignored.
bool mmap(AddressSpace& space, vaddr_t hint, usize length, u32 prot, u32 flags,
          vaddr_t& result);
// Initializes the program break after the ELF image has been mapped. The
// break starts above the image and the user stack.
bool set_brk_start(AddressSpace& space, vaddr_t image_end);
// Resolves a user page fault by materializing an anonymous page with the
// permissions required by `access`. Returns true when the faulting instruction
// may be retried. A present-page protection fault (including an NX violation)
// is never resolved by demand paging and reports false when the PTE denies the
// requested access.
bool handle_fault(AddressSpace& space, vaddr_t address, FaultAccess access);
bool copy_to_user(const AddressSpace& space, vaddr_t destination, const void* source, usize size);
bool copy_from_user(const AddressSpace& space, void* destination, vaddr_t source, usize size);
bool contains(const AddressSpace& space, vaddr_t address, usize size);

// Validates the complete user range before a write/read is attempted. The
// range must lie inside the address space, must not overflow, and every page
// must permit the requested access. Demand-paged anonymous pages are
// materialized with their recorded permissions; PROT_NONE and read-only pages
// are rejected for writes without being modified.
bool validate_user_write(const AddressSpace& space, vaddr_t address, usize size);
bool validate_user_read(const AddressSpace& space, vaddr_t address, usize size);

}
