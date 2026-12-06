#include <fs/fd.hpp>
#include <arch/x86_64/cpu/scheduler.hpp>
#include <arch/x86_64/dev/keyboard.hpp>
#include <lib/print.hpp>
#include <lib/spinlock.hpp>
#include <lib/string.hpp>
#include <mm/heap.hpp>
#include <nord/errno.hpp>

namespace nord::fs::fd {

namespace err = nord::errno;

// A single subsystem lock protects every table and every open-file
// description. It is never held across a blocking keyboard read; blocking
// paths pin the description first, drop the lock, then drop the pin.
static sync::SpinLock g_lock;
static usize g_open_files;

static OpenFile* allocate_open(Kind kind, u32 flags) {
    auto* file = static_cast<OpenFile*>(mm::heap::kmalloc(sizeof(OpenFile)));
    if (!file) return nullptr;
    memset(file, 0, sizeof(*file));
    file->refs = 1;
    file->kind = kind;
    file->flags = flags;
    ++g_open_files;
    return file;
}

static void free_open(OpenFile* file) {
    if (!file) return;
    if (g_open_files) --g_open_files;
    mm::heap::kfree(file);
}

static bool find_any_name(const char* name, nvmfs::NodeInfo& info, bool& found) {
    found = false;
    for (usize position = 0;; ++position) {
        nvmfs::NodeInfo candidate{};
        if (!nvmfs::at(position, candidate)) break;
        if (strcmp(candidate.name, name) == 0) {
            info = candidate;
            found = true;
            return true;
        }
    }
    return true;
}

Table* create(bool with_standard) {
    auto* table = static_cast<Table*>(mm::heap::kmalloc(sizeof(Table)));
    if (!table) return nullptr;
    memset(table, 0, sizeof(*table));
    if (!with_standard) return table;

    bool ok = true;
    {
        sync::LockGuard guard(g_lock);
        OpenFile* input = allocate_open(Kind::console_in, O_RDONLY);
        OpenFile* output = allocate_open(Kind::console_out, O_WRONLY);
        OpenFile* error = allocate_open(Kind::console_err, O_WRONLY);
        if (!input || !output || !error) {
            free_open(input);
            free_open(output);
            free_open(error);
            ok = false;
        } else {
            table->entries[0] = input;
            table->entries[1] = output;
            table->entries[2] = error;
        }
    }
    if (!ok) {
        mm::heap::kfree(table);
        return nullptr;
    }
    return table;
}

Table* copy(const Table* parent) {
    auto* table = static_cast<Table*>(mm::heap::kmalloc(sizeof(Table)));
    if (!table) return nullptr;
    memset(table, 0, sizeof(*table));
    if (!parent) return table;

    sync::LockGuard guard(g_lock);
    for (usize i = 0; i < MAX_FDS; ++i) {
        OpenFile* file = parent->entries[i];
        if (!file) continue;
        ++file->refs;
        table->entries[i] = file;
    }
    return table;
}

void destroy(Table* table) {
    if (!table) return;
    {
        sync::LockGuard guard(g_lock);
        for (usize i = 0; i < MAX_FDS; ++i) {
            OpenFile* file = table->entries[i];
            if (!file) continue;
            table->entries[i] = nullptr;
            if (--file->refs == 0) free_open(file);
        }
    }
    mm::heap::kfree(table);
}

Fd open(Table* table, const char* path, u32 flags, u32 mode) {
    (void)mode;
    if (!table || !path) return static_cast<Fd>(err::make(err::EINVAL));
    if (flags & ~O_ALLOWED) return static_cast<Fd>(err::make(err::EINVAL));
    const u32 access = flags & O_ACCMODE;
    if (access > O_RDWR) return static_cast<Fd>(err::make(err::EINVAL));

    while (*path == '/') ++path;
    const usize path_length = strlen(path);
    if (!path_length) return static_cast<Fd>(err::make(err::ENOENT));
    if (path_length >= 48) return static_cast<Fd>(err::make(err::ENAMETOOLONG));

    nvmfs::NodeInfo info{};
    bool found = false;
    if (!find_any_name(path, info, found))
        return static_cast<Fd>(err::make(err::EIO));

    nvmfs::NodeId node = 0;
    nvmfs::Error fs_error;
    bool created = false;
    if (found) {
        if ((flags & O_CREAT) && (flags & O_EXCL))
            return static_cast<Fd>(err::make(err::EEXIST));
        if (info.type != nvmfs::NodeType::file) {
            if (info.type == nvmfs::NodeType::directory
                || info.type == nvmfs::NodeType::vault)
                return static_cast<Fd>(err::make(err::EISDIR));
            return static_cast<Fd>(err::make(err::ENODEV));
        }
        node = info.id;
    } else {
        if (!(flags & O_CREAT)) return static_cast<Fd>(err::make(err::ENOENT));
        if (!nvmfs::create(nvmfs::NodeType::file, path, 0, node, fs_error)) {
            if (fs_error == nvmfs::Error::no_memory)
                return static_cast<Fd>(err::make(err::ENOMEM));
            if (fs_error == nvmfs::Error::invalid_argument)
                return static_cast<Fd>(err::make(err::EINVAL));
            return static_cast<Fd>(err::make(err::EIO));
        }
        created = true;
    }

    u8 required = 0;
    if (access == O_RDONLY) required = static_cast<u8>(nvmfs::Right::read);
    else if (access == O_WRONLY) required = static_cast<u8>(nvmfs::Right::write);
    else required = static_cast<u8>(nvmfs::Right::read)
                  | static_cast<u8>(nvmfs::Right::write);

    bool has = false;
    if (required && (!nvmfs::check_rights(node, required, has) || !has)) {
        if (created) {
            nvmfs::Error ignored;
            nvmfs::erase(node, ignored);
        }
        return static_cast<Fd>(err::make(err::EACCES));
    }

    if ((flags & O_TRUNC) && access != O_RDONLY) {
        if (!nvmfs::write(node, nullptr, 0, false, fs_error)) {
            if (created) {
                nvmfs::Error ignored;
                nvmfs::erase(node, ignored);
            }
            return static_cast<Fd>(err::make(err::EIO));
        }
    }

    u64 offset = 0;
    if (flags & O_APPEND) {
        nvmfs::NodeInfo current{};
        if (nvmfs::find(node, current)) offset = current.stream_size;
    }

    sync::LockGuard guard(g_lock);
    OpenFile* file = allocate_open(Kind::file, flags);
    if (!file) {
        if (created) {
            nvmfs::Error ignored;
            nvmfs::erase(node, ignored);
        }
        return static_cast<Fd>(err::make(err::ENOMEM));
    }
    file->node = node;
    file->offset = offset;
    for (usize i = 0; i < MAX_FDS; ++i) {
        if (table->entries[i]) continue;
        table->entries[i] = file;
        return static_cast<Fd>(i);
    }
    free_open(file);
    if (created) {
        nvmfs::Error ignored;
        nvmfs::erase(node, ignored);
    }
    return static_cast<Fd>(err::make(err::EMFILE));
}

i64 close(Table* table, Fd descriptor) {
    if (!table) return err::make(err::EBADF);
    sync::LockGuard guard(g_lock);
    if (descriptor < 0 || static_cast<usize>(descriptor) >= MAX_FDS)
        return err::make(err::EBADF);
    OpenFile* file = table->entries[descriptor];
    if (!file) return err::make(err::EBADF);
    table->entries[descriptor] = nullptr;
    if (--file->refs == 0) free_open(file);
    return 0;
}

i64 read(Table* table, Fd descriptor, void* buffer, usize count) {
    if (!table) return err::make(err::EBADF);
    if (count && !buffer) return err::make(err::EFAULT);

    {
        sync::LockGuard guard(g_lock);
        if (descriptor < 0 || static_cast<usize>(descriptor) >= MAX_FDS)
            return err::make(err::EBADF);
        OpenFile* file = table->entries[descriptor];
        if (!file) return err::make(err::EBADF);
        if ((file->flags & O_ACCMODE) == O_WRONLY) return err::make(err::EBADF);
        if (!count) return 0;

        if (file->kind == Kind::file) {
            usize read_size = 0;
            nvmfs::Error fs_error;
            if (!nvmfs::read(file->node, static_cast<usize>(file->offset),
                             buffer, count, read_size, fs_error))
                return err::make(err::EIO);
            file->offset += read_size;
            return static_cast<i64>(read_size);
        }
        if (file->kind != Kind::console_in) return err::make(err::EBADF);
    }

    // The descriptor table is private to this task and it cannot close the
    // descriptor while it is parked on the keyboard waiter list. The table's
    // own reference therefore keeps the open-file description alive without a
    // separate pin that a signal-driven termination would leak.
    char character = 0;
    if (!arch::keyboard::read_char_for_task(arch::scheduler::current_id(), character))
        return err::make(err::EAGAIN);
    *static_cast<char*>(buffer) = character;
    return 1;
}

i64 write(Table* table, Fd descriptor, const void* buffer, usize count) {
    if (!table) return err::make(err::EBADF);
    if (count && !buffer) return err::make(err::EFAULT);

    OpenFile* pinned = nullptr;
    {
        sync::LockGuard guard(g_lock);
        if (descriptor < 0 || static_cast<usize>(descriptor) >= MAX_FDS)
            return err::make(err::EBADF);
        OpenFile* file = table->entries[descriptor];
        if (!file) return err::make(err::EBADF);
        if ((file->flags & O_ACCMODE) == O_RDONLY) return err::make(err::EBADF);
        if (!count) return 0;

        if (file->kind == Kind::file) {
            usize written = 0;
            usize new_offset = 0;
            nvmfs::Error fs_error;
            const bool append = (file->flags & O_APPEND) != 0;
            if (!nvmfs::write_at(file->node, static_cast<usize>(file->offset),
                                 buffer, count, append, written, new_offset,
                                 fs_error))
                return err::make(err::EIO);
            file->offset = new_offset;
            return static_cast<i64>(written);
        }
        if (file->kind != Kind::console_out && file->kind != Kind::console_err)
            return err::make(err::EBADF);
        ++file->refs;
        pinned = file;
    }

    const auto* bytes = static_cast<const char*>(buffer);
    for (usize i = 0; i < count; ++i) kprintf("%c", bytes[i]);

    sync::LockGuard guard(g_lock);
    if (--pinned->refs == 0) free_open(pinned);
    return static_cast<i64>(count);
}

Fd dup(Table* table, Fd descriptor) {
    if (!table) return static_cast<Fd>(err::make(err::EBADF));
    sync::LockGuard guard(g_lock);
    if (descriptor < 0 || static_cast<usize>(descriptor) >= MAX_FDS)
        return static_cast<Fd>(err::make(err::EBADF));
    OpenFile* file = table->entries[descriptor];
    if (!file) return static_cast<Fd>(err::make(err::EBADF));
    for (usize i = 0; i < MAX_FDS; ++i) {
        if (table->entries[i]) continue;
        table->entries[i] = file;
        ++file->refs;
        return static_cast<Fd>(i);
    }
    return static_cast<Fd>(err::make(err::EMFILE));
}

bool describe(const Table* table, Fd descriptor, Kind& kind, u32& flags, u64& offset) {
    if (!table) return false;
    sync::LockGuard guard(g_lock);
    if (descriptor < 0 || static_cast<usize>(descriptor) >= MAX_FDS) return false;
    OpenFile* file = table->entries[descriptor];
    if (!file) return false;
    kind = file->kind;
    flags = file->flags;
    offset = file->offset;
    return true;
}

usize open_file_count() {
    sync::LockGuard guard(g_lock);
    return g_open_files;
}

}
