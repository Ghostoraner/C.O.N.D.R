#pragma once
#include <nord/types.hpp>

namespace nord::errno {

// Unified error codes used by the file-descriptor layer and the newer
// syscall interface. Syscalls return the negated value, so -EBADF etc.
constexpr i64 EPERM    = 1;
constexpr i64 ENOENT   = 2;
constexpr i64 ESRCH    = 3;
constexpr i64 EINTR    = 4;
constexpr i64 EIO      = 5;
constexpr i64 ENXIO    = 6;
constexpr i64 E2BIG    = 7;
constexpr i64 ENOEXEC  = 8;
constexpr i64 EBADF    = 9;
constexpr i64 ECHILD   = 10;
constexpr i64 EAGAIN   = 11;
constexpr i64 ENOMEM   = 12;
constexpr i64 EACCES   = 13;
constexpr i64 EFAULT   = 14;
constexpr i64 EBUSY    = 16;
constexpr i64 EEXIST   = 17;
constexpr i64 EXDEV    = 18;
constexpr i64 ENODEV   = 19;
constexpr i64 ENOTDIR  = 20;
constexpr i64 EISDIR   = 21;
constexpr i64 EINVAL   = 22;
constexpr i64 ENFILE   = 23;
constexpr i64 EMFILE   = 24;
constexpr i64 ENOTTY   = 25;
constexpr i64 EFBIG    = 27;
constexpr i64 ENOSPC   = 28;
constexpr i64 ESPIPE   = 29;
constexpr i64 EROFS    = 30;
constexpr i64 EPIPE    = 32;
constexpr i64 ENAMETOOLONG = 36;
constexpr i64 ENOSYS   = 38;
constexpr i64 ENOTSUP  = 95;

constexpr i64 make(i64 code) { return -code; }

}
