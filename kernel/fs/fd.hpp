#pragma once
#include <condr/syscall.h>
#include <fs/nvmfs.hpp>
#include <nord/types.hpp>

namespace nord::fs::fd {

using Fd = i32;

// The descriptor limit and open flags are part of the public syscall ABI and
// are defined once in <condr/syscall.h>.
constexpr Fd INVALID = CONDR_INVALID_FD;
constexpr usize MAX_FDS = CONDR_MAX_FDS;

// open(2)-style flags. The access mode is the low two bits.
constexpr u32 O_RDONLY = CONDR_O_RDONLY;
constexpr u32 O_WRONLY = CONDR_O_WRONLY;
constexpr u32 O_RDWR   = CONDR_O_RDWR;
constexpr u32 O_ACCMODE = CONDR_O_ACCMODE;
constexpr u32 O_CREAT  = CONDR_O_CREAT;
constexpr u32 O_EXCL   = CONDR_O_EXCL;
constexpr u32 O_TRUNC  = CONDR_O_TRUNC;
constexpr u32 O_APPEND = CONDR_O_APPEND;

constexpr u32 O_ALLOWED = CONDR_O_ALLOWED;

enum class Kind : u8 {
    file,
    console_in,
    console_out,
    console_err,
};

// Open-file description. Descriptors created by dup() point at the same
// object, so they share the access mode and the read/write offset. The
// reference count is only touched while the subsystem lock is held.
struct OpenFile {
    u32 refs;
    Kind kind;
    u32 flags;
    u64 offset;
    nvmfs::NodeId node;
};

struct Table {
    OpenFile* entries[MAX_FDS];
};

// Creates a table. When `with_standard` is true, descriptors 0, 1 and 2 are
// installed as independent console input/output/error open-file descriptions.
Table* create(bool with_standard);
// Copies every live descriptor from `parent` into a new table, sharing the
// open-file descriptions and bumping their reference counts. This is the
// inheritance policy used when a user process spawns a child.
Table* copy(const Table* parent);
// Closes every descriptor and releases the table. Safe to call with null.
void destroy(Table* table);

Fd open(Table* table, const char* path, u32 flags, u32 mode);
i64 close(Table* table, Fd descriptor);
i64 read(Table* table, Fd descriptor, void* buffer, usize count);
i64 write(Table* table, Fd descriptor, const void* buffer, usize count);
Fd dup(Table* table, Fd descriptor);

// Introspection helpers used by tests and diagnostics.
bool describe(const Table* table, Fd descriptor, Kind& kind, u32& flags, u64& offset);
usize open_file_count();

}
