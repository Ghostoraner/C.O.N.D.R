#include <fs/nvmfs.hpp>
#include <lib/spinlock.hpp>
#include <lib/string.hpp>
#include <mm/heap.hpp>

namespace nord::nvmfs {

// IRQ handlers must never take this lock. RecursiveSpinLock identifies its
// owner through scheduler::current_id(), which in an interrupt reports the
// interrupted task; the handler would then be treated as a recursive owner and
// corrupt NVMFS state.
static sync::RecursiveSpinLock g_lock;

Lock::Lock() { g_lock.lock(); }
Lock::~Lock() { g_lock.unlock(); }

static constexpr usize NAME_CAPACITY = 48;
static constexpr usize TAG_KEY_CAPACITY = 24;
static constexpr usize TAG_VALUE_CAPACITY = 48;
static constexpr usize MAX_STREAM_SIZE = 32768;
static constexpr u64 MAX_STREAM_BYTES = 262144;
static constexpr u32 SNAPSHOT_MAGIC = 0x53464D4E;
static constexpr u16 SNAPSHOT_VERSION = 3;

static Node** g_nodes;
static usize g_node_capacity;
static TagIndex* g_tag_index;
static usize g_tag_capacity;
static usize g_node_count;
static usize g_tag_count;
static u64 g_stream_bytes;
static u32 g_next_id;
static bool g_initialized;
static ChangeHook g_change_hook;

struct [[gnu::packed]] SnapshotHeader {
    u32 magic;
    u16 version;
    u16 reserved;
    u32 node_count;
    u32 tag_count;
    u32 stream_bytes;
    u64 next_id;
};

struct [[gnu::packed]] SnapshotNode {
    NodeId id;
    NodeId container_id;
    u8 type;
    u32 owner;
    u8 rights;
    char name[NAME_CAPACITY];
    u32 stream_size;
    u32 stream_offset;
};

struct [[gnu::packed]] SnapshotTag {
    NodeId node_id;
    char key[TAG_KEY_CAPACITY];
    char value[TAG_VALUE_CAPACITY];
};

static bool grow_nodes(usize needed) {
    if (needed <= g_node_capacity) return true;
    usize capacity = g_node_capacity ? g_node_capacity : 16;
    while (capacity < needed) {
        if (capacity > ~static_cast<usize>(0) / 2) return false;
        capacity *= 2;
    }
    auto** nodes = static_cast<Node**>(
        mm::heap::krealloc(g_nodes, capacity * sizeof(Node*)));
    if (!nodes) return false;
    for (usize i = g_node_capacity; i < capacity; ++i) nodes[i] = nullptr;
    g_nodes = nodes;
    g_node_capacity = capacity;
    return true;
}

static bool grow_tags(usize needed) {
    if (needed <= g_tag_capacity) return true;
    usize capacity = g_tag_capacity ? g_tag_capacity : 32;
    while (capacity < needed) {
        if (capacity > ~static_cast<usize>(0) / 2) return false;
        capacity *= 2;
    }
    auto* tags = static_cast<TagIndex*>(
        mm::heap::krealloc(g_tag_index, capacity * sizeof(TagIndex)));
    if (!tags) return false;
    for (usize i = g_tag_capacity; i < capacity; ++i) memset(&tags[i], 0, sizeof(TagIndex));
    g_tag_index = tags;
    g_tag_capacity = capacity;
    return true;
}

static void free_nodes(Node** nodes, usize capacity) {
    if (!nodes) return;
    for (usize i = 0; i < capacity; ++i) {
        if (!nodes[i]) continue;
        if (nodes[i]->stream.bytes) mm::heap::kfree(nodes[i]->stream.bytes);
        mm::heap::kfree(nodes[i]);
    }
    mm::heap::kfree(nodes);
}

static void free_node_table() {
    free_nodes(g_nodes, g_node_capacity);
    g_nodes = nullptr;
    g_node_capacity = 0;
}

static void free_tag_table() {
    mm::heap::kfree(g_tag_index);
    g_tag_index = nullptr;
    g_tag_capacity = 0;
}

static void notify_change() {
    if (g_change_hook) g_change_hook();
}

static usize length(const char* text) {
    return text ? strlen(text) : 0;
}

static bool same(const char* left, const char* right) {
    return left && right && strcmp(left, right) == 0;
}

static Node* find_node(NodeId id) {
    if (!id) return nullptr;
    for (usize i = 0; i < g_node_capacity; ++i) {
        Node* node = g_nodes[i];
        if (node && node->active && node->id == id) return node;
    }
    return nullptr;
}

static void snapshot(const Node& node, NodeInfo& info) {
    info.id = node.id;
    info.container_id = node.container_id;
    info.type = node.type;
    info.owner = node.owner;
    info.rights = node.rights;
    memcpy(info.name, node.name, NAME_CAPACITY);
    info.stream = node.stream.bytes;
    info.stream_size = node.stream.size;
}

static TagIndex* find_tag_entry(NodeId id, const char* key, const char* value) {
    for (usize i = 0; i < g_tag_capacity; ++i) {
        TagIndex& entry = g_tag_index[i];
        if (entry.active && entry.node_id == id
            && same(entry.key, key) && same(entry.value, value)) return &entry;
    }
    return nullptr;
}

void init() {
    Lock guard;
    free_node_table();
    free_tag_table();
    g_node_count = 0;
    g_tag_count = 0;
    g_stream_bytes = 0;
    g_next_id = 1;
    g_initialized = true;
}

void set_change_hook(ChangeHook hook) {
    Lock guard;
    g_change_hook = hook;
}

bool create(NodeType type, const char* node_name, NodeId container_id,
            NodeId& result, Error& error) {
    Lock guard;
    if (!g_initialized) { error = Error::not_initialized; return false; }
    if (!node_name || !*node_name || length(node_name) >= NAME_CAPACITY) {
        error = Error::invalid_argument;
        return false;
    }
    if (container_id) {
        Node* container = find_node(container_id);
        if (!container) { error = Error::not_found; return false; }
        if (container->type != NodeType::vault && container->type != NodeType::directory) {
            error = Error::invalid_argument;
            return false;
        }
    }

    usize slot = g_node_capacity;
    for (usize i = 0; i < g_node_capacity; ++i) {
        if (!g_nodes[i]) { slot = i; break; }
    }
    if (slot == g_node_capacity) {
        const usize previous = g_node_capacity;
        if (!grow_nodes(g_node_capacity ? g_node_capacity + 1 : 1)) {
            error = Error::no_memory;
            return false;
        }
        slot = previous;
    }

    auto* node = static_cast<Node*>(mm::heap::kmalloc(sizeof(Node)));
    if (!node) { error = Error::no_memory; return false; }
    memset(node, 0, sizeof(*node));
    node->id = g_next_id++;
    node->container_id = container_id;
    node->type = type;
    node->active = true;
    node->owner = 0;
    node->rights = static_cast<u8>(Right::all);
    memcpy(node->name, node_name, length(node_name) + 1);
    g_nodes[slot] = node;
    ++g_node_count;
    result = node->id;
    error = Error::none;
    notify_change();
    return true;
}

bool find(NodeId id, NodeInfo& info) {
    Lock guard;
    Node* node = find_node(id);
    if (!node) return false;
    snapshot(*node, info);
    return true;
}

bool find_name(const char* name, NodeType type, NodeInfo& info) {
    Lock guard;
    if (!name) return false;
    while (*name == '/') ++name;
    if (!*name) return false;
    for (usize i = 0; i < g_node_capacity; ++i) {
        Node* node = g_nodes[i];
        if (node && node->active && node->type == type && same(node->name, name)) {
            snapshot(*node, info);
            return true;
        }
    }
    return false;
}

bool at(usize active_position, NodeInfo& info) {
    Lock guard;
    for (usize i = 0; i < g_node_capacity; ++i) {
        Node* node = g_nodes[i];
        if (!node || !node->active) continue;
        if (active_position-- == 0) {
            snapshot(*node, info);
            return true;
        }
    }
    return false;
}

bool directory_at(const Directory& directory, usize& cursor, NodeInfo& info) {
    Lock guard;
    while (cursor < g_node_capacity) {
        Node* node = g_nodes[cursor++];
        if (node && node->active && node->container_id == directory.container_id) {
            snapshot(*node, info);
            return true;
        }
    }
    return false;
}

usize count() {
    Lock guard;
    return g_node_count;
}

bool add_tag(NodeId id, const char* key, const char* value, Error& error) {
    Lock guard;
    Node* node = find_node(id);
    if (!node) { error = Error::not_found; return false; }
    if (!key || !*key || !value || length(key) >= TAG_KEY_CAPACITY
        || length(value) >= TAG_VALUE_CAPACITY) {
        error = Error::invalid_argument;
        return false;
    }
    if (find_tag_entry(id, key, value)) { error = Error::none; return true; }

    usize slot = g_tag_capacity;
    for (usize i = 0; i < g_tag_capacity; ++i) {
        if (!g_tag_index[i].active) { slot = i; break; }
    }
    if (slot == g_tag_capacity) {
        const usize previous = g_tag_capacity;
        if (!grow_tags(g_tag_capacity ? g_tag_capacity + 1 : 1)) {
            error = Error::no_memory;
            return false;
        }
        slot = previous;
    }

    TagIndex& entry = g_tag_index[slot];
    memset(&entry, 0, sizeof(entry));
    entry.node_id = id;
    entry.active = true;
    memcpy(entry.key, key, length(key) + 1);
    memcpy(entry.value, value, length(value) + 1);
    ++g_tag_count;
    error = Error::none;
    notify_change();
    return true;
}

bool remove_tag(NodeId id, const char* key, const char* value, Error& error) {
    Lock guard;
    TagIndex* entry = find_tag_entry(id, key, value);
    if (!entry) { error = Error::not_found; return false; }
    entry->active = false;
    --g_tag_count;
    error = Error::none;
    notify_change();
    return true;
}

bool find_tag(const char* key, const char* value, usize& cursor, NodeId& result) {
    Lock guard;
    if (!key || !value) return false;
    while (cursor < g_tag_capacity) {
        const TagIndex& entry = g_tag_index[cursor++];
        if (entry.active && same(entry.key, key) && same(entry.value, value)
            && find_node(entry.node_id)) {
            result = entry.node_id;
            return true;
        }
    }
    return false;
}

bool tag_at(usize& cursor, TagView& result) {
    Lock guard;
    while (cursor < g_tag_capacity) {
        const TagIndex& entry = g_tag_index[cursor++];
        if (!entry.active || !find_node(entry.node_id)) continue;
        result.node_id = entry.node_id;
        memcpy(result.key, entry.key, TAG_KEY_CAPACITY);
        memcpy(result.value, entry.value, TAG_VALUE_CAPACITY);
        return true;
    }
    return false;
}

bool write(NodeId id, const void* bytes, usize size, bool append, Error& error) {
    Lock guard;
    Node* node = find_node(id);
    if (!node) { error = Error::not_found; return false; }
    if (node->type != NodeType::file) { error = Error::invalid_argument; return false; }
    if (size && !bytes) { error = Error::invalid_argument; return false; }

    const usize offset = append ? node->stream.size : 0;
    if (size > MAX_STREAM_SIZE - offset) { error = Error::stream_too_large; return false; }
    const usize new_size = offset + size;
    if (g_stream_bytes - node->stream.size + new_size > MAX_STREAM_BYTES) {
        error = Error::stream_too_large;
        return false;
    }

    if (new_size > node->stream.capacity) {
        usize capacity = node->stream.capacity ? node->stream.capacity : 64;
        while (capacity < new_size) capacity *= 2;
        if (capacity > MAX_STREAM_SIZE) capacity = MAX_STREAM_SIZE;
        u8* data = static_cast<u8*>(mm::heap::krealloc(node->stream.bytes, capacity));
        if (!data) { error = Error::no_memory; return false; }
        node->stream.bytes = data;
        node->stream.capacity = capacity;
    }

    if (!append && node->stream.size) memset(node->stream.bytes, 0, node->stream.size);
    if (size) memcpy(node->stream.bytes + offset, bytes, size);
    g_stream_bytes = g_stream_bytes - node->stream.size + new_size;
    node->stream.size = new_size;
    error = Error::none;
    notify_change();
    return true;
}

bool read(NodeId id, usize offset, void* bytes, usize size, usize& read_size,
          Error& error) {
    Lock guard;
    read_size = 0;
    Node* node = find_node(id);
    if (!node) { error = Error::not_found; return false; }
    if (node->type != NodeType::file) { error = Error::invalid_argument; return false; }
    if (size && !bytes) { error = Error::invalid_argument; return false; }
    if (offset >= node->stream.size) {
        error = Error::none;
        return true;
    }
    usize available = node->stream.size - offset;
    if (size > available) size = available;
    if (size) memcpy(bytes, node->stream.bytes + offset, size);
    read_size = size;
    error = Error::none;
    return true;
}

bool write_at(NodeId id, usize offset, const void* bytes, usize size,
              bool append, usize& written, usize& new_offset, Error& error) {
    Lock guard;
    written = 0;
    Node* node = find_node(id);
    if (!node) { error = Error::not_found; return false; }
    if (node->type != NodeType::file) { error = Error::invalid_argument; return false; }
    if (size && !bytes) { error = Error::invalid_argument; return false; }

    const usize old_size = node->stream.size;
    const usize base = append ? old_size : offset;
    if (base > MAX_STREAM_SIZE || size > MAX_STREAM_SIZE - base) {
        error = Error::stream_too_large;
        return false;
    }
    const usize end = base + size;
    const usize new_size = end > old_size ? end : old_size;
    if (g_stream_bytes - old_size + new_size > MAX_STREAM_BYTES) {
        error = Error::stream_too_large;
        return false;
    }

    if (new_size > node->stream.capacity) {
        usize capacity = node->stream.capacity ? node->stream.capacity : 64;
        while (capacity < new_size) {
            if (capacity > MAX_STREAM_SIZE / 2) { capacity = MAX_STREAM_SIZE; break; }
            capacity *= 2;
        }
        if (capacity > MAX_STREAM_SIZE) capacity = MAX_STREAM_SIZE;
        u8* data = static_cast<u8*>(mm::heap::krealloc(node->stream.bytes, capacity));
        if (!data) { error = Error::no_memory; return false; }
        node->stream.bytes = data;
        node->stream.capacity = capacity;
    }

    if (base > old_size)
        memset(node->stream.bytes + old_size, 0, base - old_size);
    if (size) memcpy(node->stream.bytes + base, bytes, size);
    g_stream_bytes = g_stream_bytes - old_size + new_size;
    node->stream.size = new_size;
    written = size;
    new_offset = base + size;
    error = Error::none;
    notify_change();
    return true;
}

bool erase(NodeId id, Error& error) {
    Lock guard;
    usize index = g_node_capacity;
    for (usize i = 0; i < g_node_capacity; ++i) {
        if (g_nodes[i] && g_nodes[i]->active && g_nodes[i]->id == id) {
            index = i;
            break;
        }
    }
    if (index == g_node_capacity) { error = Error::not_found; return false; }
    Node* node = g_nodes[index];

    if (node->type == NodeType::vault || node->type == NodeType::directory) {
        for (usize i = 0; i < g_node_capacity; ++i) {
            if (g_nodes[i] && g_nodes[i]->active && g_nodes[i]->container_id == id) {
                error = Error::container_not_empty;
                return false;
            }
        }
    }
    for (usize i = 0; i < g_tag_capacity; ++i) {
        if (g_tag_index[i].active && g_tag_index[i].node_id == id) {
            g_tag_index[i].active = false;
            --g_tag_count;
        }
    }
    g_stream_bytes -= node->stream.size;
    if (node->stream.bytes) mm::heap::kfree(node->stream.bytes);
    g_nodes[index] = nullptr;
    mm::heap::kfree(node);
    --g_node_count;
    error = Error::none;
    notify_change();
    return true;
}

const char* type_name(NodeType type) {
    switch (type) {
    case NodeType::file: return "file";
    case NodeType::directory: return "directory";
    case NodeType::vault: return "vault";
    case NodeType::device: return "device";
    case NodeType::service: return "service";
    case NodeType::process: return "process";
    }
    return "unknown";
}

bool parse_type(const char* text, NodeType& type) {
    if (same(text, "file")) type = NodeType::file;
    else if (same(text, "directory")) type = NodeType::directory;
    else if (same(text, "vault")) type = NodeType::vault;
    else if (same(text, "device")) type = NodeType::device;
    else if (same(text, "process")) type = NodeType::process;
    else if (same(text, "service")) type = NodeType::service;
    else return false;
    return true;
}

const char* error_text(Error error) {
    switch (error) {
    case Error::none: return "no error";
    case Error::not_initialized: return "NVMFS is not initialized";
    case Error::invalid_argument: return "invalid argument";
    case Error::not_found: return "object not found";
    case Error::already_exists: return "already exists";
    case Error::no_memory: return "kernel heap exhausted";
    case Error::table_full: return "NVMFS table full";
    case Error::stream_too_large: return "stream storage limit reached";
    case Error::container_not_empty: return "container still owns objects";
    }
    return "unknown NVMFS error";
}

void stats(u64& nodes, u64& tags, u64& stream_bytes, u64& stream_limit) {
    Lock guard;
    nodes = g_node_count;
    tags = g_tag_count;
    stream_bytes = g_stream_bytes;
    stream_limit = MAX_STREAM_BYTES;
}

bool set_owner(NodeId id, u32 owner, Error& error) {
    Lock guard;
    if (!g_initialized) { error = Error::not_initialized; return false; }
    Node* node = find_node(id);
    if (!node) { error = Error::not_found; return false; }
    node->owner = owner;
    notify_change();
    error = Error::none;
    return true;
}

bool set_rights(NodeId id, u8 rights, Error& error) {
    Lock guard;
    if (!g_initialized) { error = Error::not_initialized; return false; }
    Node* node = find_node(id);
    if (!node) { error = Error::not_found; return false; }
    node->rights = rights;
    notify_change();
    error = Error::none;
    return true;
}

bool check_rights(NodeId id, u8 required, bool& has) {
    Lock guard;
    if (!g_initialized) { has = false; return false; }
    Node* node = find_node(id);
    if (!node) { has = false; return false; }
    has = (node->rights & required) == required;
    return true;
}

u8 rights_of(NodeId id) {
    Lock guard;
    if (!g_initialized) return 0;
    Node* node = find_node(id);
    return node ? node->rights : 0;
}

bool selftest(u32& checks, Error& error) {
    Lock guard;
    checks = 0;
    NodeId vault_id = 0;
    if (!create(NodeType::vault, "selftest-vault", 0, vault_id, error)) return false;
    ++checks;
    NodeId file_id = 0;
    if (!create(NodeType::file, "probe", vault_id, file_id, error)) {
        erase(vault_id, error);
        return false;
    }
    ++checks;
    if (!add_tag(file_id, "suite", "selftest", error)) {
        erase(file_id, error);
        erase(vault_id, error);
        return false;
    }
    ++checks;
    static constexpr char payload[] = "nvmfs-stream";
    if (!write(file_id, payload, sizeof(payload) - 1, false, error)) {
        erase(file_id, error);
        erase(vault_id, error);
        return false;
    }
    ++checks;
    usize cursor = 0;
    NodeId found = 0;
    if (!find_tag("suite", "selftest", cursor, found) || found != file_id) {
        error = Error::not_found;
        erase(file_id, error);
        erase(vault_id, error);
        return false;
    }
    ++checks;
    if (!erase(file_id, error) || !erase(vault_id, error)) return false;
    ++checks;
    error = Error::none;
    return true;
}

static bool snapshot_totals(usize& node_count, usize& tag_count, usize& stream_bytes) {
    node_count = 0;
    tag_count = 0;
    stream_bytes = 0;
    for (usize i = 0; i < g_node_capacity; ++i) {
        const Node* node = g_nodes[i];
        if (!node || !node->active) continue;
        if (node->stream.size > MAX_STREAM_BYTES - stream_bytes) return false;
        ++node_count;
        stream_bytes += node->stream.size;
    }
    for (usize i = 0; i < g_tag_capacity; ++i)
        if (g_tag_index[i].active) ++tag_count;
    return node_count <= 0xFFFFFFFFULL && tag_count <= 0xFFFFFFFFULL;
}

static bool snapshot_required_size(usize node_count, usize tag_count,
                                   usize stream_bytes, usize& total) {
    const usize max = ~static_cast<usize>(0);
    if (node_count > (max - sizeof(SnapshotHeader)) / sizeof(SnapshotNode))
        return false;
    usize records_size = sizeof(SnapshotHeader) + node_count * sizeof(SnapshotNode);
    if (tag_count > (max - records_size) / sizeof(SnapshotTag)) return false;
    records_size += tag_count * sizeof(SnapshotTag);
    if (stream_bytes > MAX_STREAM_BYTES || stream_bytes > max - records_size)
        return false;
    total = records_size + stream_bytes;
    return true;
}

bool snapshot_size(usize& size) {
    Lock guard;
    size = 0;
    if (!g_initialized) return false;
    usize node_count = 0;
    usize tag_count = 0;
    usize stream_bytes = 0;
    return snapshot_totals(node_count, tag_count, stream_bytes)
        && snapshot_required_size(node_count, tag_count, stream_bytes, size);
}

bool serialize(void* output, usize capacity, usize& size) {
    Lock guard;
    size = 0;
    if (!g_initialized || !output) return false;

    usize node_count = 0;
    usize tag_count = 0;
    usize stream_bytes = 0;
    usize required = 0;
    if (!snapshot_totals(node_count, tag_count, stream_bytes)
        || !snapshot_required_size(node_count, tag_count, stream_bytes, required)
        || required > capacity) return false;

    auto* bytes = static_cast<u8*>(output);
    SnapshotHeader header{SNAPSHOT_MAGIC, SNAPSHOT_VERSION, 0,
                          static_cast<u32>(node_count), static_cast<u32>(tag_count),
                          static_cast<u32>(stream_bytes), g_next_id};
    memcpy(bytes, &header, sizeof(header));
    usize offset = sizeof(header);
    usize stream_offset = 0;
    for (usize i = 0; i < g_node_capacity; ++i) {
        const Node* node = g_nodes[i];
        if (!node || !node->active) continue;
        SnapshotNode record{};
        record.id = node->id;
        record.container_id = node->container_id;
        record.type = static_cast<u8>(node->type);
        record.owner = node->owner;
        record.rights = node->rights;
        memcpy(record.name, node->name, NAME_CAPACITY);
        record.stream_size = static_cast<u32>(node->stream.size);
        record.stream_offset = static_cast<u32>(stream_offset);
        memcpy(bytes + offset, &record, sizeof(record));
        offset += sizeof(record);
        stream_offset += node->stream.size;
    }
    for (usize i = 0; i < g_tag_capacity; ++i) {
        const TagIndex& tag = g_tag_index[i];
        if (!tag.active) continue;
        SnapshotTag record{};
        record.node_id = tag.node_id;
        memcpy(record.key, tag.key, TAG_KEY_CAPACITY);
        memcpy(record.value, tag.value, TAG_VALUE_CAPACITY);
        memcpy(bytes + offset, &record, sizeof(record));
        offset += sizeof(record);
    }
    const usize stream_data_offset = offset;
    stream_offset = 0;
    for (usize i = 0; i < g_node_capacity; ++i) {
        const Node* node = g_nodes[i];
        if (!node || !node->active || !node->stream.size) continue;
        memcpy(bytes + stream_data_offset + stream_offset, node->stream.bytes, node->stream.size);
        stream_offset += node->stream.size;
    }
    size = required;
    return true;
}

static bool has_terminator(const char* text, usize capacity) {
    for (usize i = 0; i < capacity; ++i) if (!text[i]) return true;
    return false;
}

bool deserialize(const void* input, usize size) {
    Lock guard;
    if (!input || size < sizeof(SnapshotHeader)) return false;
    SnapshotHeader header{};
    memcpy(&header, input, sizeof(header));
    if (header.magic != SNAPSHOT_MAGIC || header.version != SNAPSHOT_VERSION
        || header.stream_bytes > MAX_STREAM_BYTES) return false;

    const usize node_count = header.node_count;
    const usize tag_count = header.tag_count;
    const usize nodes_size = node_count * sizeof(SnapshotNode);
    const usize tags_size = tag_count * sizeof(SnapshotTag);
    const usize stream_offset = sizeof(SnapshotHeader) + nodes_size + tags_size;
    if (stream_offset < sizeof(SnapshotHeader)
        || stream_offset > size || header.stream_bytes != size - stream_offset)
        return false;

    Node** staged_nodes = nullptr;
    TagIndex* staged_tags = nullptr;
    if (node_count) {
        staged_nodes = static_cast<Node**>(
            mm::heap::kcalloc(node_count, sizeof(Node*)));
        if (!staged_nodes) return false;
    }
    if (tag_count) {
        staged_tags = static_cast<TagIndex*>(
            mm::heap::kcalloc(tag_count, sizeof(TagIndex)));
        if (!staged_tags) {
            mm::heap::kfree(staged_nodes);
            return false;
        }
    }
    auto discard = [&]() {
        free_nodes(staged_nodes, node_count);
        mm::heap::kfree(staged_tags);
    };

    const auto* bytes = static_cast<const u8*>(input);
    usize offset = sizeof(SnapshotHeader);
    usize expected_stream_offset = 0;
    u64 max_id = 0;
    u64 stream_total = 0;
    for (usize i = 0; i < node_count; ++i) {
        SnapshotNode record{};
        memcpy(&record, bytes + offset, sizeof(record));
        offset += sizeof(record);
        if (!record.id || record.type > static_cast<u8>(NodeType::process)
            || !has_terminator(record.name, NAME_CAPACITY)
            || record.stream_size > MAX_STREAM_SIZE
            || record.stream_offset != expected_stream_offset
            || record.stream_offset > header.stream_bytes
            || record.stream_size > header.stream_bytes - record.stream_offset) {
            discard();
            return false;
        }
        for (usize prior = 0; prior < i; ++prior) {
            if (staged_nodes[prior]->id == record.id) {
                discard();
                return false;
            }
        }

        auto* node = static_cast<Node*>(mm::heap::kmalloc(sizeof(Node)));
        if (!node) { discard(); return false; }
        memset(node, 0, sizeof(*node));
        node->id = record.id;
        node->container_id = record.container_id;
        node->type = static_cast<NodeType>(record.type);
        node->active = true;
        node->owner = record.owner;
        node->rights = record.rights;
        memcpy(node->name, record.name, NAME_CAPACITY);
        node->stream.size = record.stream_size;
        node->stream.capacity = record.stream_size;
        if (record.stream_size) {
            node->stream.bytes = static_cast<u8*>(mm::heap::kmalloc(record.stream_size));
            if (!node->stream.bytes) {
                mm::heap::kfree(node);
                discard();
                return false;
            }
            memcpy(node->stream.bytes, bytes + stream_offset + record.stream_offset,
                   record.stream_size);
        }
        staged_nodes[i] = node;
        expected_stream_offset += record.stream_size;
        stream_total += record.stream_size;
        if (record.id > max_id) max_id = record.id;
    }
    if (stream_total != header.stream_bytes) {
        discard();
        return false;
    }

    for (usize i = 0; i < tag_count; ++i) {
        SnapshotTag record{};
        memcpy(&record, bytes + offset, sizeof(record));
        offset += sizeof(record);
        if (!record.node_id || !has_terminator(record.key, TAG_KEY_CAPACITY)
            || !record.key[0] || !has_terminator(record.value, TAG_VALUE_CAPACITY)) {
            discard();
            return false;
        }
        bool node_found = false;
        for (usize n = 0; n < node_count; ++n)
            if (staged_nodes[n]->id == record.node_id) node_found = true;
        if (!node_found) {
            discard();
            return false;
        }
        TagIndex& tag = staged_tags[i];
        tag.node_id = record.node_id;
        tag.active = true;
        memcpy(tag.key, record.key, TAG_KEY_CAPACITY);
        memcpy(tag.value, record.value, TAG_VALUE_CAPACITY);
    }

    if (!header.next_id || header.next_id <= max_id) {
        discard();
        return false;
    }
    for (usize i = 0; i < node_count; ++i) {
        const Node* node = staged_nodes[i];
        if (!node->container_id) continue;
        bool valid_container = false;
        for (usize parent = 0; parent < node_count; ++parent) {
            const Node* candidate = staged_nodes[parent];
            if (candidate->id == node->container_id
                && (candidate->type == NodeType::vault
                    || candidate->type == NodeType::directory))
                valid_container = true;
        }
        if (!valid_container) {
            discard();
            return false;
        }
    }

    free_node_table();
    free_tag_table();
    g_nodes = staged_nodes;
    g_node_capacity = node_count;
    g_tag_index = staged_tags;
    g_tag_capacity = tag_count;
    g_node_count = node_count;
    g_tag_count = tag_count;
    g_stream_bytes = stream_total;
    g_next_id = header.next_id;
    g_initialized = true;
    return true;
}

}