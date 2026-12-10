#pragma once
#include <mm/address_space.hpp>

namespace nord::mm::elf_loader {

// Loads a statically linked ELF64 image from memory into `space`, maps its
// PT_LOAD segments and builds a System V AMD64 initial process stack.
// `argv` and `envp` are arrays of `argc`/`envc` NUL-terminated strings. The
// initial `%rsp` points at argc followed by the argv/envp pointer arrays, their
// NULL terminators, and an auxiliary vector terminated by AT_NULL.
bool load(address_space::AddressSpace& space, const u8* image, usize image_size,
          const char* const* argv, usize argc,
          const char* const* envp, usize envc,
          const char* path, u64& entry, u64& stack_pointer);

bool load_demo(address_space::AddressSpace& space, u64& entry, u64& stack_pointer);
bool load_kbd_demo(address_space::AddressSpace& space, u64& entry, u64& stack_pointer);

// Built-in user programs embedded into the kernel image. `install_builtins`
// copies them into NVMFS so they can be spawned through the normal storage path.
const u8* args_image(usize& size);
const u8* mem_image(usize& size);
const u8* exec_image(usize& size);
const u8* fds_image(usize& size);
const u8* sysret_bad_image(usize& size);
const u8* regs_image(usize& size);
const u8* signal_image(usize& size);
const u8* sig_target_image(usize& size);
const u8* df_image(usize& size);
const u8* int80_bad_image(usize& size);
const u8* read_guard_image(usize& size);

}
