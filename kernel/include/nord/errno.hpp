#pragma once
#include <condr/syscall.h>
#include <nord/types.hpp>

namespace nord::errno {

// Unified error codes used by the file-descriptor layer and the newer
// syscall interface. Syscalls return the negated value, so -EBADF etc.
// The numeric values are part of the public ABI and live in
// <condr/syscall.h>; these names are the kernel-side aliases.
constexpr i64 EPERM    = CONDR_EPERM;
constexpr i64 ENOENT   = CONDR_ENOENT;
constexpr i64 ESRCH    = CONDR_ESRCH;
constexpr i64 EINTR    = CONDR_EINTR;
constexpr i64 EIO      = CONDR_EIO;
constexpr i64 ENXIO    = CONDR_ENXIO;
constexpr i64 E2BIG    = CONDR_E2BIG;
constexpr i64 ENOEXEC  = CONDR_ENOEXEC;
constexpr i64 EBADF    = CONDR_EBADF;
constexpr i64 ECHILD   = CONDR_ECHILD;
constexpr i64 EAGAIN   = CONDR_EAGAIN;
constexpr i64 ENOMEM   = CONDR_ENOMEM;
constexpr i64 EACCES   = CONDR_EACCES;
constexpr i64 EFAULT   = CONDR_EFAULT;
constexpr i64 EBUSY    = CONDR_EBUSY;
constexpr i64 EEXIST   = CONDR_EEXIST;
constexpr i64 EXDEV    = CONDR_EXDEV;
constexpr i64 ENODEV   = CONDR_ENODEV;
constexpr i64 ENOTDIR  = CONDR_ENOTDIR;
constexpr i64 EISDIR   = CONDR_EISDIR;
constexpr i64 EINVAL   = CONDR_EINVAL;
constexpr i64 ENFILE   = CONDR_ENFILE;
constexpr i64 EMFILE   = CONDR_EMFILE;
constexpr i64 ENOTTY   = CONDR_ENOTTY;
constexpr i64 EFBIG    = CONDR_EFBIG;
constexpr i64 ENOSPC   = CONDR_ENOSPC;
constexpr i64 ESPIPE   = CONDR_ESPIPE;
constexpr i64 EROFS    = CONDR_EROFS;
constexpr i64 EPIPE    = CONDR_EPIPE;
constexpr i64 ENAMETOOLONG = CONDR_ENAMETOOLONG;
constexpr i64 ENOSYS   = CONDR_ENOSYS;
constexpr i64 EMSGSIZE = CONDR_EMSGSIZE;
constexpr i64 ENOTSUP  = CONDR_ENOTSUP;

constexpr i64 make(i64 code) { return -code; }

}
