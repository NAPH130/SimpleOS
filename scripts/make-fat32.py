#!/usr/bin/env python3
"""Generate a standard FAT32 disk image with a multi-level directory tree and ELF64 binaries."""

import pathlib
import struct
import sys

SECTOR_SIZE = 512
SECTORS_PER_CLUSTER = 1
RESERVED_SECTORS = 32
NUM_FATS = 2
FAT_SIZE_SECTORS = 520
DATA_SECTORS = 65600  # >= 65525 clusters, strictly compliant with Microsoft FAT32 spec
TOTAL_SECTORS = RESERVED_SECTORS + NUM_FATS * FAT_SIZE_SECTORS + DATA_SECTORS
FIRST_FAT_LBA = RESERVED_SECTORS
FIRST_DATA_LBA = RESERVED_SECTORS + NUM_FATS * FAT_SIZE_SECTORS
ROOT_CLUSTER = 2
EOC = 0x0FFFFFFF

ATTR_DIRECTORY = 0x10
ATTR_ARCHIVE = 0x20


def format_83(name: str) -> bytes:
    if name in (".", ".."):
        return name.encode("ascii").ljust(11, b" ")
    if "." in name:
        base, ext = name.split(".", 1)
    else:
        base, ext = name, ""
    assert 1 <= len(base) <= 8 and len(ext) <= 3, f"Invalid 8.3 name: {name}"
    return base.upper().encode("ascii").ljust(8, b" ") + ext.upper().encode("ascii").ljust(3, b" ")


def make_dir_entry(name: str, attr: int, first_cluster: int, file_size: int) -> bytes:
    short = format_83(name)
    return struct.pack(
        "<11sBBBHHHHHHHL",
        short,
        attr,
        0,
        0,
        0,
        0,
        0,
        (first_cluster >> 16) & 0xFFFF,
        0,
        0,
        first_cluster & 0xFFFF,
        file_size,
    )


class Fat32Builder:
    def __init__(self) -> None:
        self.fat = [0] * (FAT_SIZE_SECTORS * (SECTOR_SIZE // 4))
        self.fat[0] = 0x0FFFFFF8
        self.fat[1] = 0x0FFFFFFF
        self.next_cluster = ROOT_CLUSTER
        self.cluster_data: dict[int, bytes] = {}

    def alloc_chain(self, payload: bytes) -> int:
        if len(payload) == 0:
            return 0
        cluster_bytes = SECTORS_PER_CLUSTER * SECTOR_SIZE
        count = (len(payload) + cluster_bytes - 1) // cluster_bytes
        first = self.next_cluster
        for i in range(count):
            c = self.next_cluster
            self.next_cluster += 1
            self.fat[c] = (c + 1) if (i + 1 < count) else EOC
            chunk = payload[i * cluster_bytes : (i + 1) * cluster_bytes]
            self.cluster_data[c] = chunk.ljust(cluster_bytes, b"\x00")
        return first

    def alloc_dir(self) -> int:
        c = self.next_cluster
        self.next_cluster += 1
        self.fat[c] = EOC
        return c

    def write_dir(self, cluster: int, entries: list[bytes]) -> None:
        raw = b"".join(entries)
        cluster_bytes = SECTORS_PER_CLUSTER * SECTOR_SIZE
        assert len(raw) <= cluster_bytes, "Directory exceeds single cluster in builder"
        self.cluster_data[cluster] = raw.ljust(cluster_bytes, b"\x00")

    def build_bpb(self) -> bytes:
        bpb = bytearray(SECTOR_SIZE)
        struct.pack_into(
            "<3s8sHBHBHHBHHHLLLHHLHH12sBBBL11s8s",
            bpb,
            0,
            b"\xEB\x58\x90",
            b"SIMPLEOS",
            SECTOR_SIZE,
            SECTORS_PER_CLUSTER,
            RESERVED_SECTORS,
            NUM_FATS,
            0,
            0,
            0xF8,
            0,
            63,
            255,
            0,
            TOTAL_SECTORS,
            FAT_SIZE_SECTORS,
            0,
            0,
            ROOT_CLUSTER,
            1,
            6,
            b"\x00" * 12,
            0x80,
            0,
            0x29,
            0x20261130,
            b"SIMPLEOS   ",
            b"FAT32   ",
        )
        bpb[510] = 0x55
        bpb[511] = 0xAA
        return bytes(bpb)

    def build_fsinfo(self) -> bytes:
        sec = bytearray(SECTOR_SIZE)
        struct.pack_into("<I", sec, 0, 0x41615252)
        struct.pack_into("<I", sec, 484, 0x61417272)
        struct.pack_into("<I", sec, 488, DATA_SECTORS - (self.next_cluster - 2))
        struct.pack_into("<I", sec, 492, self.next_cluster)
        sec[510] = 0x55
        sec[511] = 0xAA
        return bytes(sec)

    def write_image(self, output_path: pathlib.Path) -> None:
        output_path.parent.mkdir(parents=True, exist_ok=True)
        with output_path.open("wb") as f:
            f.truncate(TOTAL_SECTORS * SECTOR_SIZE)

            bpb = self.build_bpb()
            fsinfo = self.build_fsinfo()
            f.seek(0)
            f.write(bpb)
            f.seek(1 * SECTOR_SIZE)
            f.write(fsinfo)
            f.seek(6 * SECTOR_SIZE)
            f.write(bpb)

            fat_bytes = struct.pack(f"<{len(self.fat)}I", *self.fat)
            for fat_index in range(NUM_FATS):
                f.seek((FIRST_FAT_LBA + fat_index * FAT_SIZE_SECTORS) * SECTOR_SIZE)
                f.write(fat_bytes)

            for cluster, data in self.cluster_data.items():
                lba = FIRST_DATA_LBA + (cluster - 2) * SECTORS_PER_CLUSTER
                f.seek(lba * SECTOR_SIZE)
                f.write(data)


def main() -> None:
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <output.img> <elf1> [elf2 ...]", file=sys.stderr)
        sys.exit(2)

    out_path = pathlib.Path(sys.argv[1])
    elf_inputs = [pathlib.Path(arg) for arg in sys.argv[2:]]
    if len(elf_inputs) > 14:
        print("Too many ELF files for single-cluster /BIN directory (max 14).", file=sys.stderr)
        sys.exit(2)

    readme_text = (
        "SimpleOS FAT32 root README.\n"
        + ("0123456789abcdef" * 36)
        + "\nEND_OF_MULTI_CLUSTER_README\n"
    ).encode("ascii")
    note_text = b"Nested tree file inside /DOCS/NOTE.TXT.\n"

    builder = Fat32Builder()
    root_cluster = builder.alloc_dir()
    assert root_cluster == ROOT_CLUSTER
    docs_cluster = builder.alloc_dir()
    bin_cluster = builder.alloc_dir()

    readme_cluster = builder.alloc_chain(readme_text)
    note_cluster = builder.alloc_chain(note_text)

    bin_entries = [
        make_dir_entry(".", ATTR_DIRECTORY, bin_cluster, 0),
        make_dir_entry("..", ATTR_DIRECTORY, 0, 0),
    ]
    for elf_path in elf_inputs:
        elf_bytes = elf_path.read_bytes()
        elf_cluster = builder.alloc_chain(elf_bytes)
        bin_entries.append(
            make_dir_entry(elf_path.name.upper(), ATTR_ARCHIVE, elf_cluster, len(elf_bytes))
        )

    builder.write_dir(
        root_cluster,
        [
            make_dir_entry("README.TXT", ATTR_ARCHIVE, readme_cluster, len(readme_text)),
            make_dir_entry("DOCS", ATTR_DIRECTORY, docs_cluster, 0),
            make_dir_entry("BIN", ATTR_DIRECTORY, bin_cluster, 0),
        ],
    )
    builder.write_dir(
        docs_cluster,
        [
            make_dir_entry(".", ATTR_DIRECTORY, docs_cluster, 0),
            make_dir_entry("..", ATTR_DIRECTORY, 0, 0),
            make_dir_entry("NOTE.TXT", ATTR_ARCHIVE, note_cluster, len(note_text)),
        ],
    )
    builder.write_dir(bin_cluster, bin_entries)

    builder.write_image(out_path)


if __name__ == "__main__":
    main()
