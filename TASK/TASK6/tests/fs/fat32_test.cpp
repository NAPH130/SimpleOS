#include "../trap/test_boot.hpp"
#include <drivers/ata.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <mm/memory.hpp>
#include <stdint.h>

namespace {

constexpr size_t max_tree_depth = 6;
constexpr size_t max_dir_entries = 24;

size_t str_len(const char* text) {
    size_t len = 0;
    while (text[len] != '\0') {
        ++len;
    }
    return len;
}

void join_path(const char* parent, const char* name, char (&out)[128]) {
    size_t pos = 0;
    for (size_t i = 0; parent[i] != '\0' && pos + 1 < sizeof(out); ++i) {
        out[pos++] = parent[i];
    }
    if (pos == 0 || out[pos - 1] != '/') {
        if (pos + 1 < sizeof(out)) {
            out[pos++] = '/';
        }
    }
    for (size_t i = 0; name[i] != '\0' && pos + 1 < sizeof(out); ++i) {
        out[pos++] = name[i];
    }
    out[pos] = '\0';
}

void print_spaces(size_t count) {
    for (size_t i = 0; i < count; ++i) {
        kprintf(" ");
    }
}

void print_cluster_chain(uint32_t first_cluster) {
    if (first_cluster == 0) {
        kprintf("(empty)");
        return;
    }
    uint32_t clusters[64]{};
    size_t count = 0;
    require_trap_test(fs::fat32::read_cluster_chain(first_cluster, clusters, 64, count) && count > 0,
                      "Cannot read FAT32 cluster chain.");
    if (count <= 8) {
        for (size_t i = 0; i < count; ++i) {
            kprintf("%u -> ", clusters[i]);
        }
    } else {
        kprintf("%u -> %u -> ... -> %u -> %u -> ",
                clusters[0], clusters[1], clusters[count - 2], clusters[count - 1]);
    }
    kprintf("EOC (%u cluster(s))", static_cast<unsigned>(count));
}

void print_tree_recursive(const char* dir_path, const char* prefix, size_t depth) {
    if (depth >= max_tree_depth) {
        return;
    }
    fs::fat32::EntryInfo entries[max_dir_entries]{};
    size_t count = 0;
    require_trap_test(fs::fat32::list_entries(dir_path, entries, max_dir_entries, count),
                      "Cannot list FAT32 directory entries.");

    for (size_t i = 0; i < count; ++i) {
        const fs::fat32::EntryInfo& item = entries[i];
        const bool is_last = (i + 1 == count);
        const char* branch = is_last ? "└── " : "├── ";

        // 计算视觉显示宽度（不包含 UTF-8 多字节树枝前缀，只对齐本层名字），让右侧属性对齐。
        const size_t indent_cols = depth * 4 + 4;
        const size_t name_len = str_len(item.name) + (item.is_directory ? 1u : 0u);
        const size_t col_used = indent_cols + name_len;
        const size_t target_col = 28;

        kprintf("  %s%s%s%s", prefix, branch, item.name, item.is_directory ? "/" : "");
        if (col_used < target_col) {
            print_spaces(target_col - col_used);
        } else {
            kprintf("  ");
        }

        if (item.is_directory) {
            kprintf("[DIR ]              | chain: ");
        } else {
            kprintf("[FILE] %u B", item.file_size);
            // 简单对齐字节数宽度。
            size_t digits = 1;
            for (uint32_t v = item.file_size; v >= 10; v /= 10) {
                ++digits;
            }
            if (digits < 5) {
                print_spaces(5 - digits);
            }
            kprintf(" | chain: ");
        }
        print_cluster_chain(item.first_cluster);
        kprintf("\n");

        if (item.is_directory) {
            char child_path[128]{};
            join_path(dir_path, item.name, child_path);

            char child_prefix[96]{};
            size_t p = 0;
            for (size_t k = 0; prefix[k] != '\0' && p + 6 < sizeof(child_prefix); ++k) {
                child_prefix[p++] = prefix[k];
            }
            const char* ext = is_last ? "    " : "│   ";
            for (size_t k = 0; ext[k] != '\0' && p + 1 < sizeof(child_prefix); ++k) {
                child_prefix[p++] = ext[k];
            }
            child_prefix[p] = '\0';

            print_tree_recursive(child_path, child_prefix, depth + 1);
        }
    }
}

void fill_pattern(uint8_t* buffer, size_t size, uint8_t seed, const char* tag) {
    size_t tag_len = 0;
    while (tag[tag_len] != '\0' && tag_len < size) {
        buffer[tag_len] = static_cast<uint8_t>(tag[tag_len]);
        ++tag_len;
    }
    for (size_t i = tag_len; i < size; ++i) {
        buffer[i] = static_cast<uint8_t>((seed + i) & 0xffu);
    }
}

void write_and_verify_file(const char* path, size_t size, uint8_t seed, const char* tag) {
    auto* data = static_cast<uint8_t*>(mm::kmalloc(size));
    auto* verify = static_cast<uint8_t*>(mm::kmalloc(size));
    require_trap_test(data != nullptr && verify != nullptr, "Cannot allocate file test buffers.");

    fill_pattern(data, size, seed, tag);
    require_trap_test(fs::write_file(path, data, size), "fs::write_file failed.");

    size_t queried_size = 0;
    size_t bytes_read = 0;
    require_trap_test(fs::file_size(path, queried_size) && queried_size == size,
                      "Queried file size mismatch.");
    require_trap_test(fs::read_file(path, 0, verify, size, bytes_read) && bytes_read == size,
                      "fs::read_file failed.");

    for (size_t i = 0; i < size; ++i) {
        require_trap_test(data[i] == verify[i], "File read-back verification failed.");
    }

    mm::kfree(verify);
    mm::kfree(data);
}

void print_text_pad(const char* text, size_t width) {
    const size_t len = str_len(text);
    kprintf("%s", text);
    if (len < width) {
        print_spaces(width - len);
    }
}

void print_created_entry(const char* dir_path, const char* full_path) {
    fs::fat32::EntryInfo info{};
    require_trap_test(fs::fat32::lookup(full_path, info), "Cannot lookup created FAT32 entry.");

    kprintf("  ");
    print_text_pad(dir_path, 12);
    kprintf(" | ");
    print_text_pad(full_path, 21);
    kprintf(" | %s | ", info.is_directory ? "DIR " : "FILE");
    kprintf("%u B", info.file_size);
    size_t digits = 1;
    for (uint32_t v = info.file_size; v >= 10; v /= 10) {
        ++digits;
    }
    if (digits < 5) {
        print_spaces(5 - digits);
    }
    kprintf(" | ");
    print_cluster_chain(info.first_cluster);
    kprintf("\n");
}

}

extern "C" [[noreturn]] void kernel_main() {
    // 步骤 1：初始化串口、中断表、物理内存、ATA 磁盘驱动并挂载 FAT32 分区。
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::ata::init(), "Cannot initialize ATA disk.");
    require_trap_test(fs::fat32::mount(), "Cannot mount FAT32 filesystem.");

    kprintf_log(LogLevel::INFO, "[Step 1] ATA disk & FAT32 mounted.\n");
    fs::fat32::dump_volume_info();

    // 步骤 2：在磁盘上创建多级目录（/DEMO、/DEMO/DOCS、/DEMO/LOGS、/PROJECT）。
    const char* dirs[4] = {"/DEMO", "/DEMO/DOCS", "/DEMO/LOGS", "/PROJECT"};
    for (const char* dir : dirs) {
        require_trap_test(fs::create_directory(dir), "Cannot create directory.");
    }
    kprintf_log(LogLevel::INFO, "[Step 2] Created directories: /DEMO, /DEMO/DOCS, /DEMO/LOGS, /PROJECT.\n");

    // 步骤 3：在不同目录下创建多个不同大小的文件并写入数据（跨 1~4 个 512B 簇）。
    // 先创建占 1 簇的 /DEMO/HELLO.TXT，再写后面两个文件，最后把 /DEMO/HELLO.TXT 扩容覆盖成 3 簇，
    // 演示磁盘空间交错分配下形成非连续的 FAT 簇号链。
    write_and_verify_file("/DEMO/HELLO.TXT", 64, 0x10, "HELLO-V1:");
    write_and_verify_file("/DEMO/DOCS/GUIDE.TXT", 700, 0x20, "GUIDE:");
    write_and_verify_file("/DEMO/LOGS/BOOT.LOG", 1200, 0x30, "BOOTLOG:");
    write_and_verify_file("/DEMO/HELLO.TXT", 1200, 0x40, "HELLO-V2-EXPANDED:");
    write_and_verify_file("/PROJECT/DATA.BIN", 1800, 0x50, "PROJDATA:");
    kprintf_log(LogLevel::INFO, "[Step 3] Created & verified 4 files across directories.\n");

    // 步骤 4：从根目录 "/" 开始输出带树形连线的完整目录树（包含每个节点类型、大小与簇链）。
    kprintf_log(LogLevel::INFO, "[Step 4] Full FAT32 Directory Tree (/):\n");
    kprintf("  / (root, cluster=%u)\n", fs::fat32::volume_info().root_cluster);
    print_tree_recursive("/", "", 0);

    // 步骤 5：单独汇总本次新建目录和新建文件所在的目录及簇号链。
    kprintf_log(LogLevel::INFO, "[Step 5] Summary of newly created directories & files:\n");
    kprintf("  Directory    | Full Path             | Type | Size    | FAT32 Cluster Chain\n");
    print_created_entry("/", "/DEMO");
    print_created_entry("/DEMO", "/DEMO/DOCS");
    print_created_entry("/DEMO", "/DEMO/LOGS");
    print_created_entry("/", "/PROJECT");

    print_created_entry("/DEMO", "/DEMO/HELLO.TXT");
    print_created_entry("/DEMO/DOCS", "/DEMO/DOCS/GUIDE.TXT");
    print_created_entry("/DEMO/LOGS", "/DEMO/LOGS/BOOT.LOG");
    print_created_entry("/PROJECT", "/PROJECT/DATA.BIN");

    kprintf_log(LogLevel::INFO, "[Step 6] FAT32 directory and cluster-chain demo passed.\n");
    x86_64::halt();
}
