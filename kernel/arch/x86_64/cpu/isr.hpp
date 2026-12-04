#pragma once
#include <nord/types.hpp>
#include <mm/address_space.hpp>

namespace nord::arch {

// Attempts to resolve a not-present #PF as a user demand fault. A fault taken
// from kernel mode (CPL != 3) is never treated as a user demand fault, even
// when the address falls inside the current address space.
bool try_handle_user_page_fault(mm::address_space::AddressSpace* space, u64 cs,
                                vaddr_t address, u64 error_code);

// NMI delivery is deliberately tiny: it only records that the NMI gate used
// the dedicated IST stack. It never touches the interrupted syscall state.
void handle_nmi(Registers* registers);
u64 nmi_count();
u64 nmi_ist_count();
void reset_nmi_test();

}
