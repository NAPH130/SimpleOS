#!/usr/bin/env python3
"""将自研 Stage 1 MBR（512B）、Stage 2 与内核 ELF64 打包为可启动原始磁盘镜像。"""

import math
import struct
import sys

SECTOR_SIZE = 512
META_OFFSET = 0x1B0


def main() -> int:
    if len(sys.argv) != 5:
        print(f"Usage: {sys.argv[0]} <stage1.bin> <stage2.bin> <kernel.elf> <out.img>", file=sys.stderr)
        return 2

    stage1_path, stage2_path, kernel_path, out_path = sys.argv[1:5]
    stage1 = bytearray(open(stage1_path, "rb").read())
    stage2 = open(stage2_path, "rb").read()
    kernel = open(kernel_path, "rb").read()

    if len(stage1) != SECTOR_SIZE or stage1[510:512] != b"\x55\xaa":
        print("Stage 1 must be exactly 512 bytes ending with 0x55 0xAA.", file=sys.stderr)
        return 1

    stage2_sectors = math.ceil(len(stage2) / SECTOR_SIZE)
    kernel_sectors = math.ceil(len(kernel) / SECTOR_SIZE)
    kernel_lba = 1 + stage2_sectors

    if stage2_sectors == 0 or stage2_sectors > 120:
        print(f"Stage 2 sector count out of range: {stage2_sectors}", file=sys.stderr)
        return 1

    # 回填 Stage 1 偏移 0x1b0 的引导元信息：stage2_sectors(u16), kernel_lba(u32), kernel_sectors(u32)
    struct.pack_into("<HII", stage1, META_OFFSET, stage2_sectors, kernel_lba, kernel_sectors)

    stage2_padded = stage2 + b"\x00" * (stage2_sectors * SECTOR_SIZE - len(stage2))
    kernel_padded = kernel + b"\x00" * (kernel_sectors * SECTOR_SIZE - len(kernel))

    with open(out_path, "wb") as f:
        f.write(stage1)
        f.write(stage2_padded)
        f.write(kernel_padded)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
