#include "fat32_internal.hpp"
#include <kernel/console.hpp>

namespace fs::fat32 {
namespace {

void dump_dir_recursive(uint32_t dir_cluster, size_t depth);

detail::VisitAction dump_tree_visitor(const detail::EntryLocation& loc, void* raw_ctx) {
    const size_t depth = *static_cast<const size_t*>(raw_ctx);
    const EntryInfo info = detail::decode_entry(loc.raw);
    if (detail::is_dot_entry(info)) {
        return detail::VisitAction::cont;
    }
    kprintf("  ");
    for (size_t indent = 0; indent < depth; ++indent) {
        kprintf("  ");
    }
    if (info.is_directory) {
        kprintf("%s/ (dir, cluster=%u)\n", info.name, info.first_cluster);
        if (detail::valid_cluster(info.first_cluster)) {
            dump_dir_recursive(info.first_cluster, depth + 1);
        }
    } else {
        kprintf("%s (file, size=%u B, cluster=%u)\n",
                info.name, info.file_size, info.first_cluster);
    }
    return detail::VisitAction::cont;
}

void dump_dir_recursive(uint32_t dir_cluster, size_t depth) {
    if (depth >= detail::max_tree_depth) {
        return;
    }
    (void)detail::for_each_dir_entry(dir_cluster, dump_tree_visitor, &depth);
}

detail::VisitAction list_dir_visitor(const detail::EntryLocation& loc, void*) {
    const EntryInfo item = detail::decode_entry(loc.raw);
    if (detail::is_dot_entry(item)) {
        return detail::VisitAction::cont;
    }
    if (item.is_directory) {
        kprintf("  [DIR ]  %s/  (cluster=%u)\n", item.name, item.first_cluster);
    } else {
        kprintf("  [FILE]  %s  (%u B, cluster=%u)\n",
                item.name, item.file_size, item.first_cluster);
    }
    return detail::VisitAction::cont;
}

}

void dump_volume_info() {
    if (!detail::mounted_flag()) {
        return;
    }
    const VolumeInfo& vol = detail::mutable_volume();
    kprintf_log(LogLevel::INFO,
                "FAT32 Volume '%s': sector=%uB, spc=%u, reserved=%u, FATs=%u (%u sec), root=%u, data_lba=%u\n",
                vol.volume_label, vol.bytes_per_sector, vol.sectors_per_cluster,
                vol.reserved_sectors, vol.fat_count, vol.fat_size_sectors,
                vol.root_cluster, vol.first_data_lba);
}

void dump_directory_tree() {
    if (!detail::mounted_flag()) {
        return;
    }
    kprintf_log(LogLevel::INFO, "FAT32 Directory Tree (/):\n");
    dump_dir_recursive(detail::mutable_volume().root_cluster, 0);
}

bool dump_directory_tree(const char* path) {
    if (!detail::mounted_flag() || path == nullptr) {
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
    if (!detail::mounted_flag() || path == nullptr) {
        return false;
    }
    EntryInfo dir{};
    if (!lookup(path, dir) || !dir.is_directory) {
        return false;
    }
    return detail::for_each_dir_entry(dir.first_cluster, list_dir_visitor, nullptr);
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
