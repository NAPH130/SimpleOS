#include "fat32_internal.hpp"
#include <drivers/ata.hpp>

namespace fs::fat32 {
namespace {

char to_upper(char ch) {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

struct FindContext {
    const uint8_t* target = nullptr;
    detail::EntryLocation* out = nullptr;
    bool found = false;
};

detail::VisitAction find_entry_visitor(const detail::EntryLocation& loc, void* raw_ctx) {
    auto* ctx = static_cast<FindContext*>(raw_ctx);
    const auto& target = *reinterpret_cast<const uint8_t (*)[11]>(ctx->target);
    if (detail::names_equal(loc.raw.name, target)) {
        *ctx->out = loc;
        ctx->found = true;
        return detail::VisitAction::stop_ok;
    }
    return detail::VisitAction::cont;
}

struct EmptyCheckContext {
    bool empty = true;
};

detail::VisitAction empty_check_visitor(const detail::EntryLocation& loc, void* raw_ctx) {
    auto* ctx = static_cast<EmptyCheckContext*>(raw_ctx);
    const EntryInfo item = detail::decode_entry(loc.raw);
    if (detail::is_dot_entry(item)) {
        return detail::VisitAction::cont;
    }
    ctx->empty = false;
    return detail::VisitAction::stop_ok;
}

struct ListEntriesContext {
    EntryInfo* out = nullptr;
    size_t max_entries = 0;
    size_t* count = nullptr;
};

detail::VisitAction list_entries_visitor(const detail::EntryLocation& loc, void* raw_ctx) {
    auto* ctx = static_cast<ListEntriesContext*>(raw_ctx);
    const EntryInfo item = detail::decode_entry(loc.raw);
    if (detail::is_dot_entry(item)) {
        return detail::VisitAction::cont;
    }
    if (*ctx->count < ctx->max_entries) {
        ctx->out[(*ctx->count)++] = item;
    }
    return detail::VisitAction::cont;
}

}

namespace detail {

void format_short_name(const uint8_t (&raw)[11], char (&out)[13]) {
    size_t pos = 0;
    size_t base_end = 8;
    while (base_end > 0 && raw[base_end - 1] == ' ') {
        --base_end;
    }
    for (size_t i = 0; i < base_end; ++i) {
        out[pos++] = static_cast<char>(raw[i]);
    }

    size_t ext_end = 3;
    while (ext_end > 0 && raw[8 + ext_end - 1] == ' ') {
        --ext_end;
    }
    if (ext_end > 0) {
        out[pos++] = '.';
        for (size_t i = 0; i < ext_end; ++i) {
            out[pos++] = static_cast<char>(raw[8 + i]);
        }
    }
    out[pos] = '\0';
}

bool encode_short_name(const char* component, size_t length, uint8_t (&target)[11]) {
    if (length == 0) {
        return false;
    }
    for (size_t i = 0; i < 11; ++i) {
        target[i] = ' ';
    }
    if (length == 1 && component[0] == '.') {
        target[0] = '.';
        return true;
    }
    if (length == 2 && component[0] == '.' && component[1] == '.') {
        target[0] = '.';
        target[1] = '.';
        return true;
    }

    size_t dot = length;
    for (size_t i = 0; i < length; ++i) {
        if (component[i] == '.') {
            if (dot != length) {
                return false; // 8.3 短文件名不允许多个点。
            }
            dot = i;
        }
    }
    const size_t base_len = dot;
    const size_t ext_len = dot < length ? (length - dot - 1) : 0;
    if (base_len == 0 || base_len > 8 || ext_len > 3) {
        return false;
    }
    for (size_t i = 0; i < base_len; ++i) {
        target[i] = static_cast<uint8_t>(to_upper(component[i]));
    }
    for (size_t i = 0; i < ext_len; ++i) {
        target[8 + i] = static_cast<uint8_t>(to_upper(component[dot + 1 + i]));
    }
    return true;
}

bool split_parent_and_leaf(const char* path, char (&parent)[128], uint8_t (&leaf_83)[11]) {
    if (path == nullptr || path[0] == '\0') {
        return false;
    }
    size_t len = 0;
    while (path[len] != '\0') {
        ++len;
    }
    while (len > 1 && path[len - 1] == '/') {
        --len;
    }
    if (len == 0 || (len == 1 && path[0] == '/')) {
        return false; // 不允许对根目录本身执行创建/删除。
    }
    size_t slash = len;
    while (slash > 0 && path[slash - 1] != '/') {
        --slash;
    }
    const char* leaf = path + slash;
    const size_t leaf_len = len - slash;
    if (leaf_len == 0 || (leaf_len == 1 && leaf[0] == '.')
        || (leaf_len == 2 && leaf[0] == '.' && leaf[1] == '.')) {
        return false;
    }

    for (size_t i = 0; i < leaf_len; ++i) {
        const char c = leaf[i];
        if (c == ' ' || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?'
            || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }

    if (slash == 0 || slash == 1) {
        parent[0] = '/';
        parent[1] = '\0';
    } else {
        if (slash >= sizeof(parent)) {
            return false;
        }
        for (size_t i = 0; i < slash - 1; ++i) {
            parent[i] = path[i];
        }
        parent[slash - 1] = '\0';
    }

    return encode_short_name(leaf, leaf_len, leaf_83);
}

bool names_equal(const uint8_t (&a)[11], const uint8_t (&b)[11]) {
    for (size_t i = 0; i < 11; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

bool is_dot_entry(const EntryInfo& info) {
    return info.name[0] == '.' && (info.name[1] == '\0'
        || (info.name[1] == '.' && info.name[2] == '\0'));
}

EntryInfo decode_entry(const DirEntry& raw) {
    EntryInfo info{};
    format_short_name(raw.name, info.name);
    info.attributes = raw.attr;
    info.is_directory = (raw.attr & attr_directory) != 0;
    info.first_cluster = (static_cast<uint32_t>(raw.first_cluster_high) << 16)
        | static_cast<uint32_t>(raw.first_cluster_low);
    info.file_size = raw.file_size;
    return info;
}

bool for_each_dir_entry(uint32_t dir_cluster, DirVisitor visitor, void* ctx) {
    const VolumeInfo& vol = mutable_volume();
    uint32_t cluster = dir_cluster;
    uint32_t visited = 0;
    uint8_t sector[drivers::ata::sector_size]{};

    while (valid_cluster(cluster) && visited < vol.cluster_count) {
        const uint32_t base_lba = cluster_to_lba(cluster);
        for (uint8_t sec = 0; sec < vol.sectors_per_cluster; ++sec) {
            if (!drivers::ata::read_sector(base_lba + sec, sector)) {
                return false;
            }
            const auto* entries = reinterpret_cast<const DirEntry*>(sector);
            const size_t count = drivers::ata::sector_size / sizeof(DirEntry);
            for (size_t i = 0; i < count; ++i) {
                const uint8_t first = entries[i].name[0];
                if (first == 0x00) {
                    return true;
                }
                if (first == 0xe5 || entries[i].attr == attr_lfn
                    || (entries[i].attr & attr_volume_id) != 0) {
                    continue;
                }
                EntryLocation loc{base_lba + sec, i, entries[i]};
                const VisitAction action = visitor(loc, ctx);
                if (action == VisitAction::stop_ok) {
                    return true;
                }
                if (action == VisitAction::stop_error) {
                    return false;
                }
            }
        }
        uint32_t next = 0;
        if (!next_cluster(cluster, next) || next >= fat_eoc_min || next == fat_bad_cluster) {
            return true;
        }
        cluster = next;
        ++visited;
    }
    return true;
}

bool find_in_directory_loc(uint32_t dir_cluster, const uint8_t (&target)[11], EntryLocation& loc) {
    FindContext ctx{target, &loc, false};
    if (!for_each_dir_entry(dir_cluster, find_entry_visitor, &ctx)) {
        return false;
    }
    return ctx.found;
}

bool find_in_directory(uint32_t dir_cluster, const uint8_t (&target)[11], EntryInfo& out) {
    EntryLocation loc{};
    if (!find_in_directory_loc(dir_cluster, target, loc)) {
        return false;
    }
    out = decode_entry(loc.raw);
    return true;
}

bool add_dir_entry(uint32_t dir_cluster, const DirEntry& entry) {
    const VolumeInfo& vol = mutable_volume();
    uint32_t cluster = dir_cluster;
    uint32_t last_cluster = dir_cluster;
    uint32_t visited = 0;
    uint8_t sector[drivers::ata::sector_size]{};

    while (valid_cluster(cluster) && visited < vol.cluster_count) {
        last_cluster = cluster;
        const uint32_t base_lba = cluster_to_lba(cluster);
        for (uint8_t sec = 0; sec < vol.sectors_per_cluster; ++sec) {
            if (!drivers::ata::read_sector(base_lba + sec, sector)) {
                return false;
            }
            auto* entries = reinterpret_cast<DirEntry*>(sector);
            const size_t count = drivers::ata::sector_size / sizeof(DirEntry);
            for (size_t i = 0; i < count; ++i) {
                if (entries[i].name[0] == 0x00 || entries[i].name[0] == 0xe5) {
                    entries[i] = entry;
                    return drivers::ata::write_sector(base_lba + sec, sector);
                }
            }
        }
        uint32_t next = 0;
        if (!next_cluster(cluster, next) || next == fat_bad_cluster) {
            return false;
        }
        if (next >= fat_eoc_min) {
            uint32_t extra = 0;
            if (!allocate_cluster(extra) || !write_fat_entry(last_cluster, extra)) {
                return false;
            }
            const uint32_t new_lba = cluster_to_lba(extra);
            if (!drivers::ata::read_sector(new_lba, sector)) {
                return false;
            }
            reinterpret_cast<DirEntry*>(sector)[0] = entry;
            return drivers::ata::write_sector(new_lba, sector);
        }
        cluster = next;
        ++visited;
    }
    return false;
}

bool is_directory_empty(uint32_t dir_cluster) {
    EmptyCheckContext ctx{true};
    if (!for_each_dir_entry(dir_cluster, empty_check_visitor, &ctx)) {
        return false;
    }
    return ctx.empty;
}

}

bool lookup(const char* path, EntryInfo& info) {
    if (!detail::mounted_flag() || path == nullptr || path[0] == '\0') {
        return false;
    }

    const VolumeInfo& vol = detail::mutable_volume();
    uint32_t current_dir = vol.root_cluster;
    const char* cursor = path;
    while (*cursor == '/') {
        ++cursor;
    }
    if (*cursor == '\0') {
        info = {};
        info.name[0] = '/';
        info.name[1] = '\0';
        info.attributes = detail::attr_directory;
        info.is_directory = true;
        info.first_cluster = vol.root_cluster;
        info.file_size = 0;
        return true;
    }

    while (*cursor != '\0') {
        const char* start = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            ++cursor;
        }
        const size_t length = static_cast<size_t>(cursor - start);
        while (*cursor == '/') {
            ++cursor;
        }

        uint8_t short_name[11]{};
        if (!detail::encode_short_name(start, length, short_name)) {
            return false;
        }
        EntryInfo found{};
        if (!detail::find_in_directory(current_dir, short_name, found)) {
            return false;
        }
        if (*cursor == '\0') {
            info = found;
            return true;
        }
        if (!found.is_directory || !detail::valid_cluster(found.first_cluster)) {
            return false;
        }
        current_dir = found.first_cluster;
    }
    return false;
}

bool list_entries(const char* dir_path, EntryInfo* out_entries,
                  size_t max_entries, size_t& out_count) {
    out_count = 0;
    if (!detail::mounted_flag() || dir_path == nullptr || out_entries == nullptr) {
        return false;
    }
    EntryInfo dir{};
    if (!lookup(dir_path, dir) || !dir.is_directory) {
        return false;
    }
    ListEntriesContext ctx{out_entries, max_entries, &out_count};
    return detail::for_each_dir_entry(dir.first_cluster, list_entries_visitor, &ctx);
}

}
