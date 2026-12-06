#include "fat32_internal.hpp"
#include <drivers/ata.hpp>

namespace fs::fat32 {
namespace {

bool g_mounted = false;
VolumeInfo g_vol{};

bool is_power_of_two(uint8_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

}

namespace detail {

bool& mounted_flag() {
    return g_mounted;
}

VolumeInfo& mutable_volume() {
    return g_vol;
}

uint32_t cluster_to_lba(uint32_t cluster) {
    return g_vol.first_data_lba + (cluster - 2) * g_vol.sectors_per_cluster;
}

bool valid_cluster(uint32_t cluster) {
    return cluster >= 2 && cluster < 2 + g_vol.cluster_count;
}

bool next_cluster(uint32_t cluster, uint32_t& next) {
    if (!valid_cluster(cluster)) {
        return false;
    }
    const uint32_t fat_offset = cluster * 4;
    const uint32_t fat_lba = g_vol.first_fat_lba + (fat_offset / drivers::ata::sector_size);
    const size_t entry_offset = fat_offset % drivers::ata::sector_size;

    uint8_t sector[drivers::ata::sector_size]{};
    if (!drivers::ata::read_sector(fat_lba, sector)) {
        return false;
    }
    next = read_le32(sector + entry_offset) & fat_entry_mask;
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

    // 同步写入全部分配表副本（FAT1/FAT2），并按规范保留高 4 位不变。
    for (uint8_t fat_idx = 0; fat_idx < g_vol.fat_count; ++fat_idx) {
        const uint32_t lba = g_vol.first_fat_lba + fat_idx * g_vol.fat_size_sectors + rel_sector;
        if (!drivers::ata::read_sector(lba, sector)) {
            return false;
        }
        const uint32_t old_val = read_le32(sector + entry_offset);
        const uint32_t updated = (old_val & ~fat_entry_mask) | (value & fat_entry_mask);
        write_le32(sector + entry_offset, updated);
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
    for (uint8_t sec = 0; sec < g_vol.sectors_per_cluster; ++sec) {
        if (!drivers::ata::write_sector(base_lba + sec, zeros)) {
            return false;
        }
    }
    return true;
}

bool allocate_cluster(uint32_t& out_cluster) {
    uint8_t sector[drivers::ata::sector_size]{};
    constexpr size_t entries_per_sector = drivers::ata::sector_size / 4;
    for (uint32_t sec = 0; sec < g_vol.fat_size_sectors; ++sec) {
        if (!drivers::ata::read_sector(g_vol.first_fat_lba + sec, sector)) {
            return false;
        }
        for (size_t idx = 0; idx < entries_per_sector; ++idx) {
            const uint32_t cluster = sec * static_cast<uint32_t>(entries_per_sector)
                + static_cast<uint32_t>(idx);
            if (!valid_cluster(cluster)) {
                continue;
            }
            const uint32_t val = read_le32(sector + idx * 4) & fat_entry_mask;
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
    while (valid_cluster(cluster) && visited < g_vol.cluster_count) {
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

}

bool mount() {
    g_mounted = false;
    g_vol = {};
    if (!drivers::ata::is_initialized()) {
        return false;
    }

    detail::BootSector bpb{};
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

    g_vol.bytes_per_sector = bpb.bytes_per_sector;
    g_vol.sectors_per_cluster = bpb.sectors_per_cluster;
    g_vol.reserved_sectors = bpb.reserved_sectors;
    g_vol.fat_count = bpb.fat_count;
    g_vol.fat_size_sectors = bpb.fat_size_32;
    g_vol.total_sectors = total;
    g_vol.root_cluster = bpb.root_cluster;
    g_vol.first_fat_lba = bpb.reserved_sectors;
    g_vol.first_data_lba = first_data;
    g_vol.cluster_count = clusters;
    for (size_t i = 0; i < 11; ++i) {
        g_vol.volume_label[i] = bpb.volume_label[i];
    }
    size_t len = 11;
    while (len > 0 && g_vol.volume_label[len - 1] == ' ') {
        --len;
    }
    g_vol.volume_label[len] = '\0';
    g_mounted = true;
    return true;
}

bool is_mounted() {
    return g_mounted;
}

const VolumeInfo& volume_info() {
    return g_vol;
}

bool read_cluster_chain(uint32_t start_cluster, uint32_t* clusters,
                        size_t max_clusters, size_t& count) {
    count = 0;
    if (!g_mounted) {
        return false;
    }
    if (start_cluster == 0) {
        return true; // 零字节文件没有分配簇。
    }
    uint32_t cluster = start_cluster;
    while (detail::valid_cluster(cluster)) {
        if (count >= max_clusters) {
            return false;
        }
        clusters[count++] = cluster;
        uint32_t next = 0;
        if (!detail::next_cluster(cluster, next)) {
            return false;
        }
        if (next >= detail::fat_eoc_min) {
            return true;
        }
        if (next == detail::fat_bad_cluster || !detail::valid_cluster(next)) {
            return false;
        }
        cluster = next;
    }
    return false;
}

}
