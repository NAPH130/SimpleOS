#pragma once

#include <fs/fat32.hpp>
#include <stddef.h>
#include <stdint.h>

namespace fs::fat32::detail {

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

inline constexpr uint8_t attr_volume_id = 0x08;
inline constexpr uint8_t attr_directory = 0x10;
inline constexpr uint8_t attr_archive = 0x20;
inline constexpr uint8_t attr_lfn = 0x0f;
inline constexpr uint32_t fat_entry_mask = 0x0fffffffu;
inline constexpr uint32_t fat_eoc_min = 0x0ffffff8u;
inline constexpr uint32_t fat_eoc_value = 0x0fffffffu;
inline constexpr uint32_t fat_bad_cluster = 0x0ffffff7u;
inline constexpr size_t max_tree_depth = 8;

struct EntryLocation {
    uint32_t sector_lba = 0;
    size_t slot_index = 0;
    DirEntry raw{};
};

enum class VisitAction {
    cont,
    stop_ok,
    stop_error,
};

using DirVisitor = VisitAction (*)(const EntryLocation& loc, void* ctx);

inline uint32_t read_le32(const uint8_t* ptr) {
    return static_cast<uint32_t>(ptr[0])
        | (static_cast<uint32_t>(ptr[1]) << 8)
        | (static_cast<uint32_t>(ptr[2]) << 16)
        | (static_cast<uint32_t>(ptr[3]) << 24);
}

inline void write_le32(uint8_t* ptr, uint32_t value) {
    ptr[0] = static_cast<uint8_t>(value & 0xffu);
    ptr[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
    ptr[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
    ptr[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
}

// ── 卷管理与 FAT 簇链原语（fat32_volume.cpp） ──
bool& mounted_flag();
VolumeInfo& mutable_volume();
uint32_t cluster_to_lba(uint32_t cluster);
bool valid_cluster(uint32_t cluster);
bool next_cluster(uint32_t cluster, uint32_t& next);
bool write_fat_entry(uint32_t cluster, uint32_t value);
bool zero_cluster(uint32_t cluster);
bool allocate_cluster(uint32_t& out_cluster);
bool free_cluster_chain(uint32_t start_cluster);

// ── 8.3 短名、目录遍历与路径查找原语（fat32_dir.cpp） ──
bool encode_short_name(const char* component, size_t length, uint8_t (&target)[11]);
void format_short_name(const uint8_t (&raw)[11], char (&out)[13]);
bool split_parent_and_leaf(const char* path, char (&parent)[128], uint8_t (&leaf_83)[11]);
bool names_equal(const uint8_t (&a)[11], const uint8_t (&b)[11]);
bool is_dot_entry(const EntryInfo& info);
EntryInfo decode_entry(const DirEntry& raw);
bool for_each_dir_entry(uint32_t dir_cluster, DirVisitor visitor, void* ctx);
bool find_in_directory_loc(uint32_t dir_cluster, const uint8_t (&target)[11], EntryLocation& loc);
bool find_in_directory(uint32_t dir_cluster, const uint8_t (&target)[11], EntryInfo& out);
bool add_dir_entry(uint32_t dir_cluster, const DirEntry& entry);
bool is_directory_empty(uint32_t dir_cluster);

}
