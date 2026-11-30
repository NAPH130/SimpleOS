#pragma once

#include <stddef.h>
#include <stdint.h>

namespace fs::fat32 {

struct VolumeInfo {
    uint16_t bytes_per_sector = 0;
    uint8_t sectors_per_cluster = 0;
    uint16_t reserved_sectors = 0;
    uint8_t fat_count = 0;
    uint32_t fat_size_sectors = 0;
    uint32_t total_sectors = 0;
    uint32_t root_cluster = 0;
    uint32_t first_fat_lba = 0;
    uint32_t first_data_lba = 0;
    uint32_t cluster_count = 0;
    char volume_label[12]{};
};

struct EntryInfo {
    char name[13]{};
    uint8_t attributes = 0;
    bool is_directory = false;
    uint32_t first_cluster = 0;
    uint32_t file_size = 0;
};

// 从已初始化的 ATA 磁盘 LBA 0 读取并校验 FAT32 BPB，成功挂载后为 fs:: 读写接口提供后端。
[[nodiscard]] bool mount();
bool is_mounted();
const VolumeInfo& volume_info();

// 沿树形目录逐级解析路径（如 "/README.TXT" 或 "/BIN/HELLO.ELF"），返回目标目录项元数据。
[[nodiscard]] bool lookup(const char* path, EntryInfo& info);

// 沿 FAT 表读取从 start_cluster 起的全部分配簇号，验证无坏簇或成环。
[[nodiscard]] bool read_cluster_chain(uint32_t start_cluster, uint32_t* clusters,
                                      size_t max_clusters, size_t& count);

// 向串口输出 FAT32 卷头（BPB）、树形目录结构以及指定文件的头信息与 FAT 簇链。
void dump_volume_info();
void dump_directory_tree();
[[nodiscard]] bool dump_directory_tree(const char* path);
[[nodiscard]] bool list_directory(const char* path);
[[nodiscard]] bool dump_file_structure(const char* path);

}
