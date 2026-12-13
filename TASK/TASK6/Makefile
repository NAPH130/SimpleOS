SHELL := /bin/sh
.DELETE_ON_ERROR:

CC := gcc
CXX := g++
LD := ld
OBJCOPY := objcopy
BUILD := build

# 内核 + 中断 + 内存 + 调度 + 同步 + 文件系统模块编译参数：freestanding C++17、高半区 kernel 代码模型、禁用 red zone。
CXXFLAGS := -std=c++17 -Wall -Wextra -Werror -O2 -g -ffreestanding \
    -fno-exceptions -fno-rtti -fno-stack-protector -fno-pie -fno-pic \
    -m64 -mno-red-zone -mcmodel=kernel -mgeneral-regs-only -Iinclude
BOOT_CFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -ffreestanding \
    -fno-stack-protector -fno-pie -fno-pic -m32 -mgeneral-regs-only -Iinclude
# 调度与 IPC 同步自检用户代码需要复制到动态分配的低半区用户页，因此使用位置无关代码。
USER_CXXFLAGS := $(filter-out -fno-pie -mcmodel=kernel,$(CXXFLAGS)) -fpie
# 独立 ELF64 可执行程序固定链接在低半区 0x400000，使用 small 代码模型。
ELF_USER_CXXFLAGS := $(filter-out -mcmodel=kernel,$(CXXFLAGS)) -mcmodel=small

STAGE1_BIN := $(BUILD)/boot/stage1.bin
STAGE2_BIN := $(BUILD)/boot/stage2.bin
IMAGE := $(BUILD)/simpleos-fs.img
DISK_IMAGE := $(BUILD)/simpleos-disk.img

SOURCES := src/boot/boot.cpp src/drivers/serial.cpp src/drivers/pic.cpp src/drivers/pit.cpp \
    src/drivers/ata.cpp src/arch/x86_64/gdt.cpp src/arch/x86_64/idt.cpp \
    src/arch/x86_64/trap.cpp src/arch/x86_64/paging.cpp \
    src/mm/physical_frames.cpp src/mm/kernel_heap.cpp src/mm/address_space.cpp \
    src/kernel/console.cpp src/kernel/syscall.cpp src/kernel/ipc.cpp \
    src/task/process.cpp src/task/scheduler.cpp src/sync/primitives.cpp \
    src/fs/fat32_volume.cpp src/fs/fat32_dir.cpp src/fs/fat32_file.cpp src/fs/fat32_dump.cpp \
    src/loader/elf.cpp src/kernel/main.cpp
ASM_SOURCES := src/boot/entry.S src/arch/x86_64/gdt_load.S src/arch/x86_64/trap_entry.S \
    src/arch/x86_64/switch_to.S src/arch/x86_64/enter_user_mode.S
OBJECTS := $(patsubst src/%.cpp,$(BUILD)/%.o,$(SOURCES)) \
    $(patsubst src/%.S,$(BUILD)/%.o,$(ASM_SOURCES))

SCHED_USER_OBJECTS := $(BUILD)/tests/scheduler/sched_user.o $(BUILD)/user/syscall.o
SCHED_TESTS := coop preempt
SCHED_TEST_OBJECTS := $(SCHED_TESTS:%=$(BUILD)/tests/scheduler/%_test.o)
SCHED_TEST_ELFS := $(SCHED_TESTS:%=$(BUILD)/tests/sched-%.elf)
SCHED_TEST_IMGS := $(SCHED_TEST_ELFS:.elf=.img)
SCHED_TEST_TARGETS := test-sched-coop test-sched-preempt

IPC_USER_OBJECTS := $(BUILD)/tests/sync/ipc_user.o $(BUILD)/user/syscall.o
SYNC_TEST_OBJECT := $(BUILD)/tests/sync/sync_test.o
SYNC_TEST_ELF := $(BUILD)/tests/sync.elf
SYNC_TEST_IMG := $(BUILD)/tests/sync.img
IPC_SYNC_TEST_OBJECT := $(BUILD)/tests/sync/ipc_sync_test.o
IPC_SYNC_TEST_ELF := $(BUILD)/tests/ipc-sync.elf
IPC_SYNC_TEST_IMG := $(BUILD)/tests/ipc-sync.img
SYNC_TEST_TARGETS := test-sync test-ipc-sync

FS_TEST_OBJECT := $(BUILD)/tests/fs/fs_elf_test.o
FS_TEST_ELF := $(BUILD)/tests/fs-elf.elf
FS_TEST_IMG := $(BUILD)/tests/fs-elf.img
FS_FAT32_IMG := $(BUILD)/tests/fat32.img
FAT32_DEMO_OBJECT := $(BUILD)/tests/fs/fat32_test.o
FAT32_DEMO_ELF := $(BUILD)/tests/fat32-demo.elf
FAT32_DEMO_IMG := $(BUILD)/tests/fat32-demo.img
FS_USER_NAMES := hello worker memtest fault longrun sync
FS_USER_ELFS := $(FS_USER_NAMES:%=$(BUILD)/tests/fs/%.elf)
FS_USER_OBJECTS := $(FS_USER_NAMES:%=$(BUILD)/tests/fs/elf_%.o)

FRAME_TEST_OBJECT := $(BUILD)/tests/mm/frames_test.o
FRAME_TEST_ELF := $(BUILD)/tests/frames.elf
FRAME_TEST_IMG := $(BUILD)/tests/frames.img
VERIFY_TEST_OBJECT := $(BUILD)/tests/mm/memory_verify_test.o
VERIFY_TEST_ELF := $(BUILD)/tests/memory-verify.elf
VERIFY_TEST_IMG := $(BUILD)/tests/memory-verify.img
TRAP_TESTS := ud pf df
TRAP_TEST_OBJECTS := $(TRAP_TESTS:%=$(BUILD)/tests/trap/%_test.o)
TRAP_TEST_ELFS := $(TRAP_TESTS:%=$(BUILD)/tests/trap-%.elf)
TRAP_TEST_IMGS := $(TRAP_TEST_ELFS:.elf=.img)
TRAP_TEST_TARGETS := $(addprefix test-,$(TRAP_TESTS))

.PHONY: all build run run-verify test test-console test-boot test-frames test-verify test-fs test-fat32 \
    $(TRAP_TEST_TARGETS) $(SCHED_TEST_TARGETS) $(SYNC_TEST_TARGETS) clean
all: build
build: $(IMAGE)

# ── 自研 BIOS Stage 1 (512B MBR) 与 Stage 2 (16/32/64 位引导加载器) ──
$(BUILD)/boot/stage1.o: boot/stage1.S
	@mkdir -p $(@D)
	$(CC) -m32 -c $< -o $@

$(STAGE1_BIN): $(BUILD)/boot/stage1.o
	$(LD) -m elf_i386 -Ttext=0x7c00 --oformat=binary $< -o $@

$(BUILD)/boot/stage2_entry.o: boot/stage2_entry.S
	@mkdir -p $(@D)
	$(CC) -m32 -c $< -o $@

$(BUILD)/boot/stage2.o: boot/stage2.c include/boot/boot_info.hpp
	@mkdir -p $(@D)
	$(CC) $(BOOT_CFLAGS) -MMD -MP -c $< -o $@

$(STAGE2_BIN): $(BUILD)/boot/stage2_entry.o $(BUILD)/boot/stage2.o boot/stage2.ld
	$(LD) -m elf_i386 -nostdlib --no-warn-rwx-segments -T boot/stage2.ld $(BUILD)/boot/stage2_entry.o $(BUILD)/boot/stage2.o -o $(BUILD)/boot/stage2.elf
	$(OBJCOPY) -O binary $(BUILD)/boot/stage2.elf $@

# ── 64 位内核与用户态 ELF64 模块编译 ──
$(BUILD)/%.o: src/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/%.S
	@mkdir -p $(@D)
	$(CC) -m64 -g -Iinclude -MMD -MP -c $< -o $@

$(BUILD)/tests/%_test.o: tests/%_test.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tests/scheduler/sched_user.o: tests/scheduler/sched_user.cpp
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tests/sync/ipc_user.o: tests/sync/ipc_user.cpp
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tests/fs/elf_%.o: tests/fs/elf_%.cpp
	@mkdir -p $(@D)
	$(CXX) $(ELF_USER_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/user/%.o: src/user/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) -MMD -MP -c $< -o $@

-include $(BUILD)/boot/stage2.d $(OBJECTS:.o=.d) $(SCHED_USER_OBJECTS:.o=.d) \
    $(SCHED_TEST_OBJECTS:.o=.d) $(IPC_USER_OBJECTS:.o=.d) \
    $(SYNC_TEST_OBJECT:.o=.d) $(IPC_SYNC_TEST_OBJECT:.o=.d) \
    $(FS_TEST_OBJECT:.o=.d) $(FAT32_DEMO_OBJECT:.o=.d) $(FS_USER_OBJECTS:.o=.d) \
    $(FRAME_TEST_OBJECT:.o=.d) $(VERIFY_TEST_OBJECT:.o=.d) $(TRAP_TEST_OBJECTS:.o=.d)

$(BUILD)/tests/fs/%.elf: $(BUILD)/tests/fs/elf_%.o $(BUILD)/user/syscall.o tests/fs/elf_user.ld Makefile
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T tests/fs/elf_user.ld $(filter %.o,$^) -o $@

$(FS_FAT32_IMG): scripts/make-fat32.py $(FS_USER_ELFS)
	python3 scripts/make-fat32.py $@ $(FS_USER_ELFS)

$(BUILD)/tests/scheduler/sched_user.bin: $(SCHED_USER_OBJECTS) tests/scheduler/sched_user.ld Makefile
	$(LD) -nostdlib --oformat=binary -T tests/scheduler/sched_user.ld $(filter %.o,$^) -o $@

$(BUILD)/tests/scheduler/sched_user_blob.o: tests/scheduler/sched_user_blob.S $(BUILD)/tests/scheduler/sched_user.bin
	$(CC) -m64 -Wa,-I,$(@D) -c $< -o $@

$(BUILD)/tests/sync/ipc_user.bin: $(IPC_USER_OBJECTS) tests/sync/ipc_user.ld Makefile
	$(LD) -nostdlib --oformat=binary -T tests/sync/ipc_user.ld $(filter %.o,$^) -o $@

$(BUILD)/tests/sync/ipc_user_blob.o: tests/sync/ipc_user_blob.S $(BUILD)/tests/sync/ipc_user.bin
	$(CC) -m64 -Wa,-I,$(@D) -c $< -o $@

$(BUILD)/kernel.elf: $(OBJECTS)
$(SCHED_TEST_ELFS): $(BUILD)/tests/sched-%.elf: $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(BUILD)/tests/scheduler/%_test.o $(BUILD)/tests/scheduler/sched_user_blob.o
$(SYNC_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(SYNC_TEST_OBJECT)
$(IPC_SYNC_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(IPC_SYNC_TEST_OBJECT) $(BUILD)/tests/sync/ipc_user_blob.o
$(FS_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(FS_TEST_OBJECT)
$(FAT32_DEMO_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(FAT32_DEMO_OBJECT)
$(FRAME_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(FRAME_TEST_OBJECT)
$(VERIFY_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(VERIFY_TEST_OBJECT)
$(TRAP_TEST_ELFS): $(BUILD)/tests/trap-%.elf: $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(BUILD)/tests/trap/%_test.o
$(BUILD)/kernel.elf $(SCHED_TEST_ELFS) $(SYNC_TEST_ELF) $(IPC_SYNC_TEST_ELF) $(FS_TEST_ELF) $(FAT32_DEMO_ELF) $(FRAME_TEST_ELF) $(VERIFY_TEST_ELF) $(TRAP_TEST_ELFS): linker.ld Makefile
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T linker.ld $(filter %.o,$^) -o $@

$(IMAGE): $(BUILD)/kernel.elf
$(SCHED_TEST_IMGS): $(BUILD)/tests/sched-%.img: $(BUILD)/tests/sched-%.elf
$(SYNC_TEST_IMG): $(SYNC_TEST_ELF)
$(IPC_SYNC_TEST_IMG): $(IPC_SYNC_TEST_ELF)
$(FS_TEST_IMG): $(FS_TEST_ELF)
$(FAT32_DEMO_IMG): $(FAT32_DEMO_ELF)
$(FRAME_TEST_IMG): $(FRAME_TEST_ELF)
$(VERIFY_TEST_IMG): $(VERIFY_TEST_ELF)
$(TRAP_TEST_IMGS): $(BUILD)/tests/trap-%.img: $(BUILD)/tests/trap-%.elf
$(IMAGE) $(SCHED_TEST_IMGS) $(SYNC_TEST_IMG) $(IPC_SYNC_TEST_IMG) $(FS_TEST_IMG) $(FAT32_DEMO_IMG) $(FRAME_TEST_IMG) $(VERIFY_TEST_IMG) $(TRAP_TEST_IMGS): $(STAGE1_BIN) $(STAGE2_BIN) scripts/make-boot-img.py Makefile
	python3 scripts/make-boot-img.py $(STAGE1_BIN) $(STAGE2_BIN) $(filter %.elf,$^) $@

$(DISK_IMAGE): $(FS_FAT32_IMG)
	cp $< $@

run: build $(DISK_IMAGE)
	qemu-system-x86_64 -drive file=$(IMAGE),format=raw,if=ide,index=0,file.locking=off \
	    -drive file=$(DISK_IMAGE),format=raw,if=ide,index=1 -boot c -m 128M \
	    -display none -serial stdio -monitor none -no-reboot

run-verify: $(VERIFY_TEST_IMG)
	qemu-system-x86_64 -drive file=$(VERIFY_TEST_IMG),format=raw,if=ide,index=0,file.locking=off \
	    -boot c -m 128M -display none -serial stdio -monitor none -no-reboot

$(BUILD)/tests/console_test: tests/console/console_test.cpp src/kernel/console.cpp include/kernel/console.hpp include/drivers/serial.hpp
	@mkdir -p $(@D)
	$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/console/console_test.cpp src/kernel/console.cpp -o $@

test-console: $(BUILD)/tests/console_test
	$(BUILD)/tests/console_test

test-boot: build $(FS_FAT32_IMG)
	sh scripts/test-boot.sh boot $(BUILD)

test-frames: $(FRAME_TEST_IMG)
	sh scripts/test-boot.sh frames $(BUILD)

test-verify: $(VERIFY_TEST_IMG)
	sh scripts/test-boot.sh verify $(BUILD)

test-sched-coop: $(BUILD)/tests/sched-coop.img
	sh scripts/test-boot.sh sched-coop $(BUILD)

test-sched-preempt: $(BUILD)/tests/sched-preempt.img
	sh scripts/test-boot.sh sched-preempt $(BUILD)

test-sync: $(SYNC_TEST_IMG)
	sh scripts/test-boot.sh sync $(BUILD)

test-ipc-sync: $(IPC_SYNC_TEST_IMG)
	sh scripts/test-boot.sh ipc-sync $(BUILD)

test-fs: $(FS_TEST_IMG) $(FS_FAT32_IMG)
	sh scripts/test-boot.sh fs $(BUILD)

test-fat32: $(FAT32_DEMO_IMG) $(FS_FAT32_IMG)
	sh scripts/test-boot.sh fat32 $(BUILD)

$(TRAP_TEST_TARGETS): test-%: $(BUILD)/tests/trap-%.img
	sh scripts/test-boot.sh $* $(BUILD)

test: test-console test-boot test-frames test-verify $(TRAP_TEST_TARGETS) $(SCHED_TEST_TARGETS) $(SYNC_TEST_TARGETS) test-fs test-fat32

clean:
	rm -rf $(BUILD)
