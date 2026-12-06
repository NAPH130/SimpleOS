#pragma once

#include <stddef.h>

namespace fs {

// 虚拟文件系统（VFS）统一读写接口，屏蔽底层文件系统实现（当前由 FAT32 后端提供）。
// file_size 输出文件总字节数；read_file 从字节偏移 offset 起读入调用方缓冲区。
// create_file / create_directory / write_file / remove 提供持久化文件与目录管理能力。
[[nodiscard]] bool file_size(const char* path, size_t& size);
[[nodiscard]] bool read_file(const char* path, size_t offset, void* buffer,
                             size_t capacity, size_t& bytes_read);
[[nodiscard]] bool create_file(const char* path);
[[nodiscard]] bool create_directory(const char* path);
[[nodiscard]] bool write_file(const char* path, const void* data, size_t size);
[[nodiscard]] bool remove(const char* path);

}
