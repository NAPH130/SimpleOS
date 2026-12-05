#include <drivers/ata.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>

namespace fs::fat32 {
namespace {

struct [[gnu::packed]] BootSector {
    uint8_t jmp_boot[3];
    char oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t fat_count;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t media;
    uint16_t fat_size_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info_sector;
    uint16_t backup_boot_sector;
    uint8_t reserved[12];
    uint8_t drive_number;
    uint8_t reserved1;
    uint8_t boot_sig;
    uint32_t volume_id;
    char volume_label[11];
    char fs_type[8];
    uint8_t boot_code[420];
    uint16_t signature;
};

struct [[gnu::packed]] DirEntry {
    uint8_t name[11];
    uint8_t attr;
    uint8_t nt_res;
    uint8_t crt_time_tenth;
    uint16_t crt_time;
    uint16_t crt_date;
    uint16_t lst_acc_date;
    uint16_t first_cluster_high;
    uint16_t wrt_time;
    uint16_t wrt_date;
    uint16_t first_cluster_low;
    uint32_t file_size;
};

static_assert(sizeof(BootSector) == 512);
static_assert(sizeof(DirEntry) == 32);

constexpr uint8_t attr_volume_id = 0x08;
constexpr uint8_t attr_directory = 0x10;
constexpr uint8_t attr_archive = 0x20;
constexpr uint8_t attr_lfn = 0x0f;
constexpr uint32_t fat_entry_mask = 0x0fffffffu;
constexpr uint32_t fat_eoc_min = 0x0ffffff8u;
constexpr uint32_t fat_eoc_value = 0x0fffffffu;
constexpr uint32_t fat_bad_cluster = 0x0ffffff7u;
constexpr size_t max_tree_depth = 8;

struct EntryLocation {
    uint32_t sector_lba = 0;
    size_t slot_index = 0;
    DirEntry raw{};
};

bool mounted = false;
VolumeInfo vol{};

bool is_power_of_two(uint8_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

char to_upper(char ch) {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

uint32_t cluster_to_lba(uint32_t cluster) {
    return vol.first_data_lba + (cluster - 2) * vol.sectors_per_cluster;
}

bool valid_cluster(uint32_t cluster) {
    return cluster >= 2 && cluster < 2 + vol.cluster_count;
}

bool next_cluster(uint32_t cluster, uint32_t& next) {
    if (!valid_cluster(cluster)) {
        return false;
    }
    const uint32_t fat_offset = cluster * 4;
    const uint32_t fat_lba = vol.first_fat_lba + (fat_offset / drivers::ata::sector_size);
    const size_t entry_offset = fat_offset % drivers::ata::sector_size;

    uint8_t sector[drivers::ata::sector_size]{};
    if (!drivers::ata::read_sector(fat_lba, sector)) {
        return false;
    }
    const uint32_t raw = static_cast<uint32_t>(sector[entry_offset])
        | (static_cast<uint32_t>(sector[entry_offset + 1]) << 8)
        | (static_cast<uint32_t>(sector[entry_offset + 2]) << 16)
        | (static_cast<uint32_t>(sector[entry_offset + 3]) << 24);
    next = raw & fat_entry_mask;
    return true;
}

bool write_fat_entry(uint32_t cluster, uint32_t value) {
    if (!valid_cluster(cluster)) {
        return false;
    }
    const uint32_t fat_offset = cluster * 4;
    const uint32_t rel_sector = fat_offset / drivers::ata::sector_size;
    const size_t entry_offset = fat_offset % drivers::ata::sector_size;
    uint8_t sector[drivers::ata::sector_size]{};

    for (uint8_t fat_idx = 0; fat_idx < vol.fat_count; ++fat_idx) {
        const uint32_t lba = vol.first_fat_lba + fat_idx * vol.fat_size_sectors + rel_sector;
        if (!drivers::ata::read_sector(lba, sector)) {
            return false;
        }
        const uint32_t old_val = static_cast<uint32_t>(sector[entry_offset])
            | (static_cast<uint32_t>(sector[entry_offset + 1]) << 8)
            | (static_cast<uint32_t>(sector[entry_offset + 2]) << 16)
            | (static_cast<uint32_t>(sector[entry_offset + 3]) << 24);
        const uint32_t updated = (old_val & ~fat_entry_mask) | (value & fat_entry_mask);
        sector[entry_offset + 0] = static_cast<uint8_t>(updated & 0xffu);
        sector[entry_offset + 1] = static_cast<uint8_t>((updated >> 8) & 0xffu);
        sector[entry_offset + 2] = static_cast<uint8_t>((updated >> 16) & 0xffu);
        sector[entry_offset + 3] = static_cast<uint8_t>((updated >> 24) & 0xffu);
        if (!drivers::ata::write_sector(lba, sector)) {
            return false;
        }
    }
    return true;
}

bool zero_cluster(uint32_t cluster) {
    if (!valid_cluster(cluster)) {
        return false;
    }
    uint8_t zeros[drivers::ata::sector_size]{};
    const uint32_t base_lba = cluster_to_lba(cluster);
    for (uint8_t sec = 0; sec < vol.sectors_per_cluster; ++sec) {
        if (!drivers::ata::write_sector(base_lba + sec, zeros)) {
            return false;
        }
    }
    return true;
}

bool allocate_cluster(uint32_t& out_cluster) {
    uint8_t sector[drivers::ata::sector_size]{};
    constexpr size_t entries_per_sector = drivers::ata::sector_size / 4;
    for (uint32_t sec = 0; sec < vol.fat_size_sectors; ++sec) {
        if (!drivers::ata::read_sector(vol.first_fat_lba + sec, sector)) {
            return false;
        }
        for (size_t idx = 0; idx < entries_per_sector; ++idx) {
            const uint32_t cluster = sec * static_cast<uint32_t>(entries_per_sector)
                + static_cast<uint32_t>(idx);
            if (!valid_cluster(cluster)) {
                continue;
            }
            const size_t off = idx * 4;
            const uint32_t val = (static_cast<uint32_t>(sector[off])
                | (static_cast<uint32_t>(sector[off + 1]) << 8)
                | (static_cast<uint32_t>(sector[off + 2]) << 16)
                | (static_cast<uint32_t>(sector[off + 3]) << 24)) & fat_entry_mask;
            if (val == 0) {
                if (!write_fat_entry(cluster, fat_eoc_value) || !zero_cluster(cluster)) {
                    return false;
                }
                out_cluster = cluster;
                return true;
            }
        }
    }
    return false;
}

bool free_cluster_chain(uint32_t start_cluster) {
    if (start_cluster == 0) {
        return true;
    }
    uint32_t cluster = start_cluster;
    uint32_t visited = 0;
    while (valid_cluster(cluster) && visited < vol.cluster_count) {
        uint32_t next = 0;
        if (!next_cluster(cluster, next)) {
            return false;
        }
        if (!write_fat_entry(cluster, 0)) {
            return false;
        }
        if (next >= fat_eoc_min || next == fat_bad_cluster || next < 2) {
            return true;
        }
        cluster = next;
        ++visited;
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

    // 校验 8.3 短文件名并禁止特殊字符。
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

    // 使用与 lookup 一致的 8.3 编码规则。
    for (size_t i = 0; i < 11; ++i) {
        leaf_83[i] = ' ';
    }
    size_t dot = leaf_len;
    for (size_t i = 0; i < leaf_len; ++i) {
        if (leaf[i] == '.') {
            if (dot != leaf_len) {
                return false;
            }
            dot = i;
        }
    }
    const size_t base_len = dot;
    const size_t ext_len = dot < leaf_len ? (leaf_len - dot - 1) : 0;
    if (base_len == 0 || base_len > 8 || ext_len > 3) {
        return false;
    }
    for (size_t i = 0; i < base_len; ++i) {
        leaf_83[i] = static_cast<uint8_t>(to_upper(leaf[i]));
    }
    for (size_t i = 0; i < ext_len; ++i) {
        leaf_83[8 + i] = static_cast<uint8_t>(to_upper(leaf[dot + 1 + i]));
    }
    return true;
}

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

bool names_equal(const uint8_t (&a)[11], const uint8_t (&b)[11]) {
    for (size_t i = 0; i < 11; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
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

bool find_in_directory_loc(uint32_t dir_cluster, const uint8_t (&target)[11], EntryLocation& loc) {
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
                    return false;
                }
                if (first == 0xe5 || entries[i].attr == attr_lfn
                    || (entries[i].attr & attr_volume_id) != 0) {
                    continue;
                }
                if (names_equal(entries[i].name, target)) {
                    loc.sector_lba = base_lba + sec;
                    loc.slot_index = i;
                    loc.raw = entries[i];
                    return true;
                }
            }
        }
        uint32_t next = 0;
        if (!next_cluster(cluster, next) || next >= fat_eoc_min || next == fat_bad_cluster) {
            return false;
        }
        cluster = next;
        ++visited;
    }
    return false;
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
                const EntryInfo item = decode_entry(entries[i]);
                if (item.name[0] == '.' && (item.name[1] == '\0'
                    || (item.name[1] == '.' && item.name[2] == '\0'))) {
                    continue;
                }
                return false;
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

void dump_dir_recursive(uint32_t dir_cluster, size_t depth) {
    if (depth >= max_tree_depth) {
        return;
    }
    uint32_t cluster = dir_cluster;
    uint32_t visited = 0;
    uint8_t sector[drivers::ata::sector_size]{};

    while (valid_cluster(cluster) && visited < vol.cluster_count) {
        const uint32_t base_lba = cluster_to_lba(cluster);
        for (uint8_t sec = 0; sec < vol.sectors_per_cluster; ++sec) {
            if (!drivers::ata::read_sector(base_lba + sec, sector)) {
                return;
            }
            const auto* entries = reinterpret_cast<const DirEntry*>(sector);
            const size_t count = drivers::ata::sector_size / sizeof(DirEntry);
            for (size_t i = 0; i < count; ++i) {
                const uint8_t first = entries[i].name[0];
                if (first == 0x00) {
                    return;
                }
                if (first == 0xe5 || entries[i].attr == attr_lfn
                    || (entries[i].attr & attr_volume_id) != 0) {
                    continue;
                }
                const EntryInfo info = decode_entry(entries[i]);
                if (info.name[0] == '.' && (info.name[1] == '\0'
                    || (info.name[1] == '.' && info.name[2] == '\0'))) {
                    continue;
                }
                kprintf("  ");
                for (size_t indent = 0; indent < depth; ++indent) {
                    kprintf("  ");
                }
                if (info.is_directory) {
                    kprintf("%s/ (dir, cluster=%u)\n", info.name, info.first_cluster);
                    if (valid_cluster(info.first_cluster)) {
                        dump_dir_recursive(info.first_cluster, depth + 1);
                    }
                } else {
                    kprintf("%s (file, size=%u B, cluster=%u)\n",
                            info.name, info.file_size, info.first_cluster);
                }
            }
        }
        uint32_t next = 0;
        if (!next_cluster(cluster, next) || next >= fat_eoc_min || next == fat_bad_cluster) {
            return;
        }
        cluster = next;
        ++visited;
    }
}

}

bool mount() {
    mounted = false;
    vol = {};
    if (!drivers::ata::is_initialized()) {
        return false;
    }

    BootSector bpb{};
    if (!drivers::ata::read_sector(0, &bpb)) {
        return false;
    }
    if (bpb.signature != 0xaa55u || bpb.bytes_per_sector != drivers::ata::sector_size
        || !is_power_of_two(bpb.sectors_per_cluster) || bpb.reserved_sectors == 0
        || bpb.fat_count == 0 || bpb.fat_size_32 == 0 || bpb.root_cluster < 2
        || bpb.root_entry_count != 0 || bpb.fat_size_16 != 0) {
        return false;
    }

    const uint32_t total = bpb.total_sectors_32 != 0 ? bpb.total_sectors_32 : bpb.total_sectors_16;
    const uint32_t fat_sectors = static_cast<uint32_t>(bpb.fat_count) * bpb.fat_size_32;
    const uint32_t first_data = static_cast<uint32_t>(bpb.reserved_sectors) + fat_sectors;
    if (total <= first_data || total > drivers::ata::sector_count()) {
        return false;
    }
    const uint32_t data_sectors = total - first_data;
    const uint32_t clusters = data_sectors / bpb.sectors_per_cluster;
    if (clusters == 0 || bpb.root_cluster >= 2 + clusters) {
        return false;
    }

    vol.bytes_per_sector = bpb.bytes_per_sector;
    vol.sectors_per_cluster = bpb.sectors_per_cluster;
    vol.reserved_sectors = bpb.reserved_sectors;
    vol.fat_count = bpb.fat_count;
    vol.fat_size_sectors = bpb.fat_size_32;
    vol.total_sectors = total;
    vol.root_cluster = bpb.root_cluster;
    vol.first_fat_lba = bpb.reserved_sectors;
    vol.first_data_lba = first_data;
    vol.cluster_count = clusters;
    for (size_t i = 0; i < 11; ++i) {
        vol.volume_label[i] = bpb.volume_label[i];
    }
    size_t len = 11;
    while (len > 0 && vol.volume_label[len - 1] == ' ') {
        --len;
    }
    vol.volume_label[len] = '\0';
    mounted = true;
    return true;
}

bool is_mounted() {
    return mounted;
}

const VolumeInfo& volume_info() {
    return vol;
}

bool lookup(const char* path, EntryInfo& info) {
    if (!mounted || path == nullptr || path[0] == '\0') {
        return false;
    }

    uint32_t current_dir = vol.root_cluster;
    const char* cursor = path;
    while (*cursor == '/') {
        ++cursor;
    }
    if (*cursor == '\0') {
        info = {};
        info.name[0] = '/';
        info.name[1] = '\0';
        info.attributes = attr_directory;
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
        if (!encode_short_name(start, length, short_name)) {
            return false;
        }
        EntryInfo found{};
        if (!find_in_directory(current_dir, short_name, found)) {
            return false;
        }
        if (*cursor == '\0') {
            info = found;
            return true;
        }
        if (!found.is_directory || !valid_cluster(found.first_cluster)) {
            return false;
        }
        current_dir = found.first_cluster;
    }
    return false;
}

bool list_entries(const char* dir_path, EntryInfo* out_entries,
                  size_t max_entries, size_t& out_count) {
    out_count = 0;
    if (!mounted || dir_path == nullptr || out_entries == nullptr) {
        return false;
    }
    EntryInfo dir{};
    if (!lookup(dir_path, dir) || !dir.is_directory) {
        return false;
    }

    uint32_t cluster = dir.first_cluster;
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
                const EntryInfo item = decode_entry(entries[i]);
                if (item.name[0] == '.' && (item.name[1] == '\0'
                    || (item.name[1] == '.' && item.name[2] == '\0'))) {
                    continue;
                }
                if (out_count < max_entries) {
                    out_entries[out_count++] = item;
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

bool create_file(const char* path) {
    if (!mounted) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }
    EntryInfo existing{};
    if (find_in_directory(parent.first_cluster, leaf, existing)) {
        return false;
    }

    DirEntry entry{};
    for (size_t i = 0; i < 11; ++i) {
        entry.name[i] = leaf[i];
    }
    entry.attr = attr_archive;
    entry.first_cluster_high = 0;
    entry.first_cluster_low = 0;
    entry.file_size = 0;
    if (!add_dir_entry(parent.first_cluster, entry)) {
        return false;
    }
    gui::desktop::debug_log("FAT32 create_file: %s", path);
    return true;
}

bool create_directory(const char* path) {
    if (!mounted) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }
    EntryInfo existing{};
    if (find_in_directory(parent.first_cluster, leaf, existing)) {
        return false;
    }

    uint32_t new_cluster = 0;
    if (!allocate_cluster(new_cluster)) {
        return false;
    }

    // 写入标准 FAT32 子目录的 "." 与 ".." 两项（指向根目录时 ".." 簇号按规范写 0）。
    uint8_t sector[drivers::ata::sector_size]{};
    auto* init_entries = reinterpret_cast<DirEntry*>(sector);
    for (size_t i = 0; i < 11; ++i) {
        init_entries[0].name[i] = ' ';
        init_entries[1].name[i] = ' ';
    }
    init_entries[0].name[0] = '.';
    init_entries[0].attr = attr_directory;
    init_entries[0].first_cluster_high = static_cast<uint16_t>(new_cluster >> 16);
    init_entries[0].first_cluster_low = static_cast<uint16_t>(new_cluster & 0xffffu);

    const uint32_t dotdot_cluster = (parent.first_cluster == vol.root_cluster)
        ? 0 : parent.first_cluster;
    init_entries[1].name[0] = '.';
    init_entries[1].name[1] = '.';
    init_entries[1].attr = attr_directory;
    init_entries[1].first_cluster_high = static_cast<uint16_t>(dotdot_cluster >> 16);
    init_entries[1].first_cluster_low = static_cast<uint16_t>(dotdot_cluster & 0xffffu);

    if (!drivers::ata::write_sector(cluster_to_lba(new_cluster), sector)) {
        (void)free_cluster_chain(new_cluster);
        return false;
    }

    DirEntry entry{};
    for (size_t i = 0; i < 11; ++i) {
        entry.name[i] = leaf[i];
    }
    entry.attr = attr_directory;
    entry.first_cluster_high = static_cast<uint16_t>(new_cluster >> 16);
    entry.first_cluster_low = static_cast<uint16_t>(new_cluster & 0xffffu);
    entry.file_size = 0;
    if (!add_dir_entry(parent.first_cluster, entry)) {
        (void)free_cluster_chain(new_cluster);
        return false;
    }
    gui::desktop::debug_log("FAT32 mkdir: %s (cluster=%u)", path, static_cast<unsigned>(new_cluster));
    return true;
}

bool write_file(const char* path, const void* data, size_t size) {
    if (!mounted || (size > 0 && data == nullptr)) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }

    EntryLocation loc{};
    if (!find_in_directory_loc(parent.first_cluster, leaf, loc)) {
        if (!create_file(path) || !find_in_directory_loc(parent.first_cluster, leaf, loc)) {
            return false;
        }
    }
    if ((loc.raw.attr & attr_directory) != 0) {
        return false;
    }

    const uint32_t old_cluster = (static_cast<uint32_t>(loc.raw.first_cluster_high) << 16)
        | static_cast<uint32_t>(loc.raw.first_cluster_low);
    if (!free_cluster_chain(old_cluster)) {
        return false;
    }

    uint32_t first_cluster = 0;
    uint32_t prev_cluster = 0;
    const size_t cluster_bytes = static_cast<size_t>(vol.sectors_per_cluster) * vol.bytes_per_sector;
    const auto* src = static_cast<const uint8_t*>(data);
    size_t written = 0;
    uint8_t sector[drivers::ata::sector_size]{};

    while (written < size) {
        uint32_t c = 0;
        if (!allocate_cluster(c)) {
            (void)free_cluster_chain(first_cluster);
            return false;
        }
        if (first_cluster == 0) {
            first_cluster = c;
        } else if (!write_fat_entry(prev_cluster, c)) {
            (void)free_cluster_chain(first_cluster);
            return false;
        }
        prev_cluster = c;

        const uint32_t base_lba = cluster_to_lba(c);
        for (uint8_t sec = 0; sec < vol.sectors_per_cluster; ++sec) {
            for (size_t i = 0; i < drivers::ata::sector_size; ++i) {
                sector[i] = (written < size) ? src[written++] : 0;
            }
            if (!drivers::ata::write_sector(base_lba + sec, sector)) {
                (void)free_cluster_chain(first_cluster);
                return false;
            }
        }
        (void)cluster_bytes;
    }

    if (!drivers::ata::read_sector(loc.sector_lba, sector)) {
        return false;
    }
    auto* entries = reinterpret_cast<DirEntry*>(sector);
    entries[loc.slot_index].first_cluster_high = static_cast<uint16_t>(first_cluster >> 16);
    entries[loc.slot_index].first_cluster_low = static_cast<uint16_t>(first_cluster & 0xffffu);
    entries[loc.slot_index].file_size = static_cast<uint32_t>(size);
    if (!drivers::ata::write_sector(loc.sector_lba, sector)) {
        return false;
    }
    gui::desktop::debug_log("FAT32 write: %s (%u B, start_clu=%u)", path,
                            static_cast<unsigned>(size), static_cast<unsigned>(first_cluster));
    return true;
}

bool remove(const char* path) {
    if (!mounted) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }
    EntryLocation loc{};
    if (!find_in_directory_loc(parent.first_cluster, leaf, loc)) {
        return false;
    }

    const uint32_t first_cluster = (static_cast<uint32_t>(loc.raw.first_cluster_high) << 16)
        | static_cast<uint32_t>(loc.raw.first_cluster_low);
    if ((loc.raw.attr & attr_directory) != 0 && valid_cluster(first_cluster)) {
        if (!is_directory_empty(first_cluster)) {
            return false; // 禁止删除非空目录。
        }
    }
    if (!free_cluster_chain(first_cluster)) {
        return false;
    }

    uint8_t sector[drivers::ata::sector_size]{};
    if (!drivers::ata::read_sector(loc.sector_lba, sector)) {
        return false;
    }
    reinterpret_cast<DirEntry*>(sector)[loc.slot_index].name[0] = 0xe5;
    if (!drivers::ata::write_sector(loc.sector_lba, sector)) {
        return false;
    }
    gui::desktop::debug_log("FAT32 remove: %s (freed_clu=%u)", path,
                            static_cast<unsigned>(first_cluster));
    return true;
}

bool read_cluster_chain(uint32_t start_cluster, uint32_t* clusters,
                        size_t max_clusters, size_t& count) {
    count = 0;
    if (!mounted) {
        return false;
    }
    if (start_cluster == 0) {
        return true; // 零字节文件没有分配簇。
    }
    uint32_t cluster = start_cluster;
    while (valid_cluster(cluster)) {
        if (count >= max_clusters) {
            return false;
        }
        clusters[count++] = cluster;
        uint32_t next = 0;
        if (!next_cluster(cluster, next)) {
            return false;
        }
        if (next >= fat_eoc_min) {
            return true;
        }
        if (next == fat_bad_cluster || !valid_cluster(next)) {
            return false;
        }
        cluster = next;
    }
    return false;
}

void dump_volume_info() {
    if (!mounted) {
        return;
    }
    kprintf_log(LogLevel::INFO,
                "FAT32 Volume '%s': sector=%uB, spc=%u, reserved=%u, FATs=%u (%u sec), root=%u, data_lba=%u\n",
                vol.volume_label, vol.bytes_per_sector, vol.sectors_per_cluster,
                vol.reserved_sectors, vol.fat_count, vol.fat_size_sectors,
                vol.root_cluster, vol.first_data_lba);
}

void dump_directory_tree() {
    if (!mounted) {
        return;
    }
    kprintf_log(LogLevel::INFO, "FAT32 Directory Tree (/):\n");
    dump_dir_recursive(vol.root_cluster, 0);
}

bool dump_directory_tree(const char* path) {
    if (!mounted || path == nullptr) {
        return false;
    }
    EntryInfo info{};
    if (!lookup(path, info) || !info.is_directory) {
        return false;
    }
    kprintf("%s\n", path);
    dump_dir_recursive(info.first_cluster, 0);
    return true;
}

bool list_directory(const char* path) {
    if (!mounted || path == nullptr) {
        return false;
    }
    EntryInfo dir{};
    if (!lookup(path, dir) || !dir.is_directory) {
        return false;
    }

    uint32_t cluster = dir.first_cluster;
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
                const EntryInfo item = decode_entry(entries[i]);
                if (item.name[0] == '.' && (item.name[1] == '\0'
                    || (item.name[1] == '.' && item.name[2] == '\0'))) {
                    continue;
                }
                if (item.is_directory) {
                    kprintf("  [DIR ]  %s/  (cluster=%u)\n", item.name, item.first_cluster);
                } else {
                    kprintf("  [FILE]  %s  (%u B, cluster=%u)\n",
                            item.name, item.file_size, item.first_cluster);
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

bool dump_file_structure(const char* path) {
    EntryInfo info{};
    if (!lookup(path, info)) {
        return false;
    }
    kprintf_log(LogLevel::INFO, "FAT32 Entry %s: type=%s, size=%u B, start_cluster=%u\n",
                path, info.is_directory ? "dir" : "file", info.file_size, info.first_cluster);
    if (info.first_cluster != 0) {
        uint32_t chain[128]{};
        size_t count = 0;
        if (!read_cluster_chain(info.first_cluster, chain, 128, count)) {
            return false;
        }
        kprintf("  FAT cluster chain (%u clusters): ", static_cast<unsigned>(count));
        for (size_t i = 0; i < count; ++i) {
            kprintf("%u -> ", chain[i]);
        }
        kprintf("EOC\n");
    }
    return true;
}

}

namespace fs {

bool file_size(const char* path, size_t& size) {
    fat32::EntryInfo info{};
    if (!fat32::lookup(path, info) || info.is_directory) {
        return false;
    }
    size = info.file_size;
    return true;
}

bool read_file(const char* path, size_t offset, void* buffer,
               size_t capacity, size_t& bytes_read) {
    bytes_read = 0;
    fat32::EntryInfo info{};
    if (!fat32::lookup(path, info) || info.is_directory) {
        return false;
    }
    if (capacity == 0 || offset >= info.file_size) {
        return true;
    }
    if (buffer == nullptr) {
        return false;
    }

    const auto& vol = fat32::volume_info();
    const size_t cluster_bytes = static_cast<size_t>(vol.sectors_per_cluster) * vol.bytes_per_sector;
    const size_t remaining_file = info.file_size - offset;
    const size_t to_read = remaining_file < capacity ? remaining_file : capacity;

    // 顺着 FAT 簇链跳过 offset 所在的起始簇之前的所有簇。
    uint32_t cluster = info.first_cluster;
    size_t skip_clusters = offset / cluster_bytes;
    size_t in_cluster_offset = offset % cluster_bytes;

    while (skip_clusters > 0) {
        uint32_t chain[2]{};
        // 借助单跳读取前进一簇，避免大文件占过多栈空间。
        const uint32_t fat_offset = cluster * 4;
        const uint32_t fat_lba = vol.first_fat_lba + (fat_offset / drivers::ata::sector_size);
        const size_t entry_offset = fat_offset % drivers::ata::sector_size;
        uint8_t fat_sector[drivers::ata::sector_size]{};
        if (!drivers::ata::read_sector(fat_lba, fat_sector)) {
            return false;
        }
        const uint32_t next = (static_cast<uint32_t>(fat_sector[entry_offset])
            | (static_cast<uint32_t>(fat_sector[entry_offset + 1]) << 8)
            | (static_cast<uint32_t>(fat_sector[entry_offset + 2]) << 16)
            | (static_cast<uint32_t>(fat_sector[entry_offset + 3]) << 24)) & 0x0fffffffu;
        (void)chain;
        if (next < 2 || next >= 0x0ffffff7u) {
            return false;
        }
        cluster = next;
        --skip_clusters;
    }

    auto* dst = static_cast<uint8_t*>(buffer);
    uint8_t sector[drivers::ata::sector_size]{};
    while (bytes_read < to_read) {
        if (cluster < 2 || cluster >= 2 + vol.cluster_count) {
            return false;
        }
        const uint32_t cluster_lba = vol.first_data_lba + (cluster - 2) * vol.sectors_per_cluster;
        const size_t first_sec = in_cluster_offset / vol.bytes_per_sector;
        size_t sec_offset = in_cluster_offset % vol.bytes_per_sector;

        for (size_t sec = first_sec; sec < vol.sectors_per_cluster && bytes_read < to_read; ++sec) {
            if (!drivers::ata::read_sector(cluster_lba + static_cast<uint32_t>(sec), sector)) {
                return false;
            }
            const size_t avail = vol.bytes_per_sector - sec_offset;
            const size_t want = to_read - bytes_read;
            const size_t chunk = avail < want ? avail : want;
            for (size_t i = 0; i < chunk; ++i) {
                dst[bytes_read + i] = sector[sec_offset + i];
            }
            bytes_read += chunk;
            sec_offset = 0;
        }
        in_cluster_offset = 0;

        if (bytes_read < to_read) {
            const uint32_t fat_offset = cluster * 4;
            const uint32_t fat_lba = vol.first_fat_lba + (fat_offset / drivers::ata::sector_size);
            const size_t entry_offset = fat_offset % drivers::ata::sector_size;
            if (!drivers::ata::read_sector(fat_lba, sector)) {
                return false;
            }
            const uint32_t next = (static_cast<uint32_t>(sector[entry_offset])
                | (static_cast<uint32_t>(sector[entry_offset + 1]) << 8)
                | (static_cast<uint32_t>(sector[entry_offset + 2]) << 16)
                | (static_cast<uint32_t>(sector[entry_offset + 3]) << 24)) & 0x0fffffffu;
            if (next < 2 || next >= 0x0ffffff7u) {
                return false;
            }
            cluster = next;
        }
    }
    return true;
}

}
