#include "fat32_internal.hpp"
#include <drivers/ata.hpp>
#include <fs/vfs.hpp>
#include <sync/primitives.hpp>

namespace fs::fat32 {

bool create_file(const char* path) {
    if (!detail::mounted_flag()) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!detail::split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }
    EntryInfo existing{};
    if (detail::find_in_directory(parent.first_cluster, leaf, existing)) {
        return false;
    }

    detail::DirEntry entry{};
    for (size_t i = 0; i < 11; ++i) {
        entry.name[i] = leaf[i];
    }
    entry.attr = detail::attr_archive;
    entry.first_cluster_high = 0;
    entry.first_cluster_low = 0;
    entry.file_size = 0;
    if (!detail::add_dir_entry(parent.first_cluster, entry)) {
        return false;
    }
    return true;
}

bool create_directory(const char* path) {
    if (!detail::mounted_flag()) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!detail::split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }
    EntryInfo existing{};
    if (detail::find_in_directory(parent.first_cluster, leaf, existing)) {
        return false;
    }

    uint32_t new_cluster = 0;
    if (!detail::allocate_cluster(new_cluster)) {
        return false;
    }

    // 写入标准 FAT32 子目录的 "." 与 ".." 两项（指向根目录时 ".." 簇号按规范写 0）。
    uint8_t sector[drivers::ata::sector_size]{};
    auto* init_entries = reinterpret_cast<detail::DirEntry*>(sector);
    for (size_t i = 0; i < 11; ++i) {
        init_entries[0].name[i] = ' ';
        init_entries[1].name[i] = ' ';
    }
    init_entries[0].name[0] = '.';
    init_entries[0].attr = detail::attr_directory;
    init_entries[0].first_cluster_high = static_cast<uint16_t>(new_cluster >> 16);
    init_entries[0].first_cluster_low = static_cast<uint16_t>(new_cluster & 0xffffu);

    const VolumeInfo& vol = detail::mutable_volume();
    const uint32_t dotdot_cluster = (parent.first_cluster == vol.root_cluster)
        ? 0 : parent.first_cluster;
    init_entries[1].name[0] = '.';
    init_entries[1].name[1] = '.';
    init_entries[1].attr = detail::attr_directory;
    init_entries[1].first_cluster_high = static_cast<uint16_t>(dotdot_cluster >> 16);
    init_entries[1].first_cluster_low = static_cast<uint16_t>(dotdot_cluster & 0xffffu);

    if (!drivers::ata::write_sector(detail::cluster_to_lba(new_cluster), sector)) {
        (void)detail::free_cluster_chain(new_cluster);
        return false;
    }

    detail::DirEntry entry{};
    for (size_t i = 0; i < 11; ++i) {
        entry.name[i] = leaf[i];
    }
    entry.attr = detail::attr_directory;
    entry.first_cluster_high = static_cast<uint16_t>(new_cluster >> 16);
    entry.first_cluster_low = static_cast<uint16_t>(new_cluster & 0xffffu);
    entry.file_size = 0;
    if (!detail::add_dir_entry(parent.first_cluster, entry)) {
        (void)detail::free_cluster_chain(new_cluster);
        return false;
    }
    return true;
}

bool write_file(const char* path, const void* data, size_t size) {
    if (!detail::mounted_flag() || (size > 0 && data == nullptr)) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!detail::split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }

    detail::EntryLocation loc{};
    if (!detail::find_in_directory_loc(parent.first_cluster, leaf, loc)) {
        if (!create_file(path) || !detail::find_in_directory_loc(parent.first_cluster, leaf, loc)) {
            return false;
        }
    }
    if ((loc.raw.attr & detail::attr_directory) != 0) {
        return false;
    }

    const uint32_t old_cluster = (static_cast<uint32_t>(loc.raw.first_cluster_high) << 16)
        | static_cast<uint32_t>(loc.raw.first_cluster_low);
    if (!detail::free_cluster_chain(old_cluster)) {
        return false;
    }

    const VolumeInfo& vol = detail::mutable_volume();
    uint32_t first_cluster = 0;
    uint32_t prev_cluster = 0;
    const auto* src = static_cast<const uint8_t*>(data);
    size_t written = 0;
    uint8_t sector[drivers::ata::sector_size]{};

    while (written < size) {
        uint32_t c = 0;
        if (!detail::allocate_cluster(c)) {
            (void)detail::free_cluster_chain(first_cluster);
            return false;
        }
        if (first_cluster == 0) {
            first_cluster = c;
        } else if (!detail::write_fat_entry(prev_cluster, c)) {
            (void)detail::free_cluster_chain(first_cluster);
            return false;
        }
        prev_cluster = c;

        const uint32_t base_lba = detail::cluster_to_lba(c);
        for (uint8_t sec = 0; sec < vol.sectors_per_cluster; ++sec) {
            for (size_t i = 0; i < drivers::ata::sector_size; ++i) {
                sector[i] = (written < size) ? src[written++] : 0;
            }
            if (!drivers::ata::write_sector(base_lba + sec, sector)) {
                (void)detail::free_cluster_chain(first_cluster);
                return false;
            }
        }
    }

    if (!drivers::ata::read_sector(loc.sector_lba, sector)) {
        return false;
    }
    auto* entries = reinterpret_cast<detail::DirEntry*>(sector);
    entries[loc.slot_index].first_cluster_high = static_cast<uint16_t>(first_cluster >> 16);
    entries[loc.slot_index].first_cluster_low = static_cast<uint16_t>(first_cluster & 0xffffu);
    entries[loc.slot_index].file_size = static_cast<uint32_t>(size);
    if (!drivers::ata::write_sector(loc.sector_lba, sector)) {
        return false;
    }
    return true;
}

bool remove(const char* path) {
    if (!detail::mounted_flag()) {
        return false;
    }
    char parent_path[128]{};
    uint8_t leaf[11]{};
    if (!detail::split_parent_and_leaf(path, parent_path, leaf)) {
        return false;
    }
    EntryInfo parent{};
    if (!lookup(parent_path, parent) || !parent.is_directory) {
        return false;
    }
    detail::EntryLocation loc{};
    if (!detail::find_in_directory_loc(parent.first_cluster, leaf, loc)) {
        return false;
    }

    const uint32_t first_cluster = (static_cast<uint32_t>(loc.raw.first_cluster_high) << 16)
        | static_cast<uint32_t>(loc.raw.first_cluster_low);
    if ((loc.raw.attr & detail::attr_directory) != 0 && detail::valid_cluster(first_cluster)) {
        if (!detail::is_directory_empty(first_cluster)) {
            return false; // 禁止删除非空目录。
        }
    }
    if (!detail::free_cluster_chain(first_cluster)) {
        return false;
    }

    uint8_t sector[drivers::ata::sector_size]{};
    if (!drivers::ata::read_sector(loc.sector_lba, sector)) {
        return false;
    }
    reinterpret_cast<detail::DirEntry*>(sector)[loc.slot_index].name[0] = 0xe5;
    if (!drivers::ata::write_sector(loc.sector_lba, sector)) {
        return false;
    }
    return true;
}

}

namespace fs {
namespace {

// 通过内核态 Mutex 串行化 VFS 对底层 FAT32/ATA 设备的读写，防止并发任务交错损坏目录或 FAT 链。
kernel::sync::Mutex vfs_mutex{};

class VfsLockGuard {
public:
    explicit VfsLockGuard(kernel::sync::Mutex& m) : mutex_(m) { mutex_.lock(); }
    ~VfsLockGuard() { mutex_.unlock(); }
    VfsLockGuard(const VfsLockGuard&) = delete;
    VfsLockGuard& operator=(const VfsLockGuard&) = delete;

private:
    kernel::sync::Mutex& mutex_;
};

}

bool file_size(const char* path, size_t& size) {
    VfsLockGuard guard(vfs_mutex);
    fat32::EntryInfo info{};
    if (!fat32::lookup(path, info) || info.is_directory) {
        return false;
    }
    size = info.file_size;
    return true;
}

bool read_file(const char* path, size_t offset, void* buffer,
               size_t capacity, size_t& bytes_read) {
    VfsLockGuard guard(vfs_mutex);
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
        uint32_t next = 0;
        if (!fat32::detail::next_cluster(cluster, next)
            || next == fat32::detail::fat_bad_cluster
            || !fat32::detail::valid_cluster(next)) {
            return false;
        }
        cluster = next;
        --skip_clusters;
    }

    auto* dst = static_cast<uint8_t*>(buffer);
    uint8_t sector[drivers::ata::sector_size]{};
    while (bytes_read < to_read) {
        if (!fat32::detail::valid_cluster(cluster)) {
            return false;
        }
        const uint32_t cluster_lba = fat32::detail::cluster_to_lba(cluster);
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
            uint32_t next = 0;
            if (!fat32::detail::next_cluster(cluster, next)
                || next == fat32::detail::fat_bad_cluster
                || !fat32::detail::valid_cluster(next)) {
                return false;
            }
            cluster = next;
        }
    }
    return true;
}

bool create_file(const char* path) {
    VfsLockGuard guard(vfs_mutex);
    return fat32::create_file(path);
}

bool create_directory(const char* path) {
    VfsLockGuard guard(vfs_mutex);
    return fat32::create_directory(path);
}

bool write_file(const char* path, const void* data, size_t size) {
    VfsLockGuard guard(vfs_mutex);
    return fat32::write_file(path, data, size);
}

bool remove(const char* path) {
    VfsLockGuard guard(vfs_mutex);
    return fat32::remove(path);
}

}
