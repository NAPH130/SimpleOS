SHELL := /bin/sh
.DELETE_ON_ERROR:

CC := gcc
CXX := g++
LD := ld
BUILD := build
LIMINE := $(BUILD)/deps/limine
LIMINE_COMMIT := 7a9013f305de0bea1f6310e76e7baba30499fef0
# 早期内核自行提供运行环境，异常入口和内核代码共用禁用 red zone 的约定。
CXXFLAGS := -std=c++17 -Wall -Wextra -Werror -O2 -g -ffreestanding \
    -fno-exceptions -fno-rtti -fno-stack-protector -fno-pie -fno-pic \
    -m64 -mno-red-zone -mcmodel=kernel -mgeneral-regs-only -Iinclude
# 用户自检需要复制到选定的用户虚拟地址，因此用位置无关的代码。
USER_CXXFLAGS := $(filter-out -fno-pie -mcmodel=kernel,$(CXXFLAGS)) -fpie
# 独立 ELF64 可执行程序固定链接在低半区 0x400000，使用 small 代码模型。
ELF_USER_CXXFLAGS := $(filter-out -mcmodel=kernel,$(CXXFLAGS)) -mcmodel=small
SOURCES := src/boot/limine.cpp src/kernel/main.cpp src/kernel/console.cpp src/kernel/shell.cpp \
    src/drivers/serial.cpp src/drivers/pic.cpp src/drivers/pit.cpp src/drivers/keyboard.cpp \
    src/drivers/mouse.cpp src/drivers/ata.cpp src/kernel/syscall.cpp src/arch/x86_64/gdt.cpp src/arch/x86_64/idt.cpp \
    src/arch/x86_64/paging.cpp src/arch/x86_64/trap.cpp src/mm/physical_frames.cpp \
    src/mm/address_space.cpp src/mm/kernel_heap.cpp src/sync/primitives.cpp \
    src/fs/fat32.cpp src/loader/elf.cpp src/gui/desktop.cpp \
    src/task/process.cpp src/task/scheduler.cpp
ASM_SOURCES := src/arch/x86_64/trap_entry.S src/arch/x86_64/gdt_load.S \
    src/arch/x86_64/enter_user_mode.S src/arch/x86_64/switch_to.S
OBJECTS := $(patsubst src/%.cpp,$(BUILD)/%.o,$(SOURCES)) \
    $(patsubst src/%.S,$(BUILD)/%.o,$(ASM_SOURCES))
TRAP_TESTS := ud gp pf de ss df ring3 syscall
TRAP_TEST_OBJECTS := $(TRAP_TESTS:%=$(BUILD)/tests/trap/%_test.o)
TRAP_TEST_ELFS := $(TRAP_TESTS:%=$(BUILD)/tests/trap-%.elf)
TRAP_TEST_ISOS := $(TRAP_TEST_ELFS:.elf=.iso)
TRAP_TEST_TARGETS := $(addprefix test-,$(TRAP_TESTS))
SYSCALL_USER_OBJECTS := $(BUILD)/tests/trap/syscall_user.o $(BUILD)/user/syscall.o
SCHED_USER_OBJECTS := $(BUILD)/tests/scheduler/sched_user.o $(BUILD)/user/syscall.o
FRAME_TEST_OBJECT := $(BUILD)/tests/mm/frames_test.o
FRAME_TEST_ELF := $(BUILD)/tests/frames.elf
FRAME_TEST_ISO := $(BUILD)/tests/frames.iso
SCHED_TESTS := timer coop preempt
SCHED_TEST_OBJECTS := $(SCHED_TESTS:%=$(BUILD)/tests/scheduler/%_test.o)
SCHED_TEST_ELFS := $(SCHED_TESTS:%=$(BUILD)/tests/sched-%.elf)
SCHED_TEST_ISOS := $(SCHED_TEST_ELFS:.elf=.iso)
SCHED_TEST_TARGETS := test-timer test-sched-coop test-sched-preempt
SYNC_TEST_OBJECT := $(BUILD)/tests/sync/sync_test.o
SYNC_TEST_ELF := $(BUILD)/tests/sync.elf
SYNC_TEST_ISO := $(BUILD)/tests/sync.iso
FS_TEST_OBJECT := $(BUILD)/tests/fs/fs_elf_test.o
FS_TEST_ELF := $(BUILD)/tests/fs-elf.elf
FS_TEST_ISO := $(BUILD)/tests/fs-elf.iso
FS_FAT32_IMG := $(BUILD)/tests/fat32.img
FS_USER_ELFS := $(BUILD)/tests/fs/hello.elf $(BUILD)/tests/fs/worker.elf
FS_USER_OBJECTS := $(BUILD)/tests/fs/elf_hello.o $(BUILD)/tests/fs/elf_worker.o
GUI_TEST_OBJECT := $(BUILD)/tests/gui/gui_shell_test.o
GUI_TEST_ELF := $(BUILD)/tests/gui-shell.elf
GUI_TEST_ISO := $(BUILD)/tests/gui-shell.iso

.PHONY: all build run run-gui test test-boot test-frames test-sync test-fs test-gui $(TRAP_TEST_TARGETS) $(SCHED_TEST_TARGETS) clean
all: build
build: $(BUILD)/simpleos.iso

$(BUILD)/%.o: src/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/%.S
	@mkdir -p $(@D)
	$(CC) -m64 -g -Iinclude -MMD -MP -c $< -o $@

$(BUILD)/tests/%_test.o: tests/%_test.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tests/trap/syscall_user.o: tests/trap/syscall_user.cpp
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tests/scheduler/sched_user.o: tests/scheduler/sched_user.cpp
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tests/fs/elf_%.o: tests/fs/elf_%.cpp
	@mkdir -p $(@D)
	$(CXX) $(ELF_USER_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/user/%.o: src/user/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d) $(TRAP_TEST_OBJECTS:.o=.d) $(SYSCALL_USER_OBJECTS:.o=.d) \
    $(SCHED_USER_OBJECTS:.o=.d) $(FRAME_TEST_OBJECT:.o=.d) $(SCHED_TEST_OBJECTS:.o=.d) \
    $(SYNC_TEST_OBJECT:.o=.d) $(FS_TEST_OBJECT:.o=.d) $(FS_USER_OBJECTS:.o=.d) \
    $(GUI_TEST_OBJECT:.o=.d)

$(BUILD)/tests/fs/%.elf: $(BUILD)/tests/fs/elf_%.o $(BUILD)/user/syscall.o tests/fs/elf_user.ld Makefile
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T tests/fs/elf_user.ld $(filter %.o,$^) -o $@

$(FS_FAT32_IMG): scripts/make-fat32.py $(FS_USER_ELFS)
	python3 scripts/make-fat32.py $@ $(BUILD)/tests/fs/hello.elf $(BUILD)/tests/fs/worker.elf

$(BUILD)/tests/trap/syscall_user.bin: $(SYSCALL_USER_OBJECTS) tests/trap/syscall_user.ld Makefile
	$(LD) -nostdlib --oformat=binary -T tests/trap/syscall_user.ld $(filter %.o,$^) -o $@

$(BUILD)/tests/trap/syscall_user_blob.o: tests/trap/syscall_user_blob.S $(BUILD)/tests/trap/syscall_user.bin
	$(CC) -m64 -Wa,-I,$(@D) -c $< -o $@

$(BUILD)/tests/scheduler/sched_user.bin: $(SCHED_USER_OBJECTS) tests/scheduler/sched_user.ld Makefile
	$(LD) -nostdlib --oformat=binary -T tests/scheduler/sched_user.ld $(filter %.o,$^) -o $@

$(BUILD)/tests/scheduler/sched_user_blob.o: tests/scheduler/sched_user_blob.S $(BUILD)/tests/scheduler/sched_user.bin
	$(CC) -m64 -Wa,-I,$(@D) -c $< -o $@

$(BUILD)/kernel.elf: $(OBJECTS)
# 自检镜像替换 kernel_main，复用相同的设备驱动、系统调用和内存管理对象。
$(TRAP_TEST_ELFS): $(BUILD)/tests/trap-%.elf: $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(BUILD)/tests/trap/%_test.o
$(BUILD)/tests/trap-syscall.elf: $(BUILD)/tests/trap/syscall_user_blob.o
$(FRAME_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(FRAME_TEST_OBJECT)
$(SCHED_TEST_ELFS): $(BUILD)/tests/sched-%.elf: $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(BUILD)/tests/scheduler/%_test.o
$(BUILD)/tests/sched-coop.elf $(BUILD)/tests/sched-preempt.elf: $(BUILD)/tests/scheduler/sched_user_blob.o
$(SYNC_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(SYNC_TEST_OBJECT)
$(FS_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(FS_TEST_OBJECT)
$(GUI_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(GUI_TEST_OBJECT)
$(BUILD)/kernel.elf $(TRAP_TEST_ELFS) $(FRAME_TEST_ELF) $(SCHED_TEST_ELFS) $(SYNC_TEST_ELF) $(FS_TEST_ELF) $(GUI_TEST_ELF): linker.ld Makefile
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T linker.ld $(filter %.o,$^) -o $@

# 拉取固定提交，避免上游分支变化导致构建行为改变。
$(LIMINE)/.ready:
	@mkdir -p $(LIMINE)
	git -C $(LIMINE) init
	git -C $(LIMINE) fetch --depth=1 https://github.com/limine-bootloader/limine.git $(LIMINE_COMMIT)
	git -C $(LIMINE) checkout --detach FETCH_HEAD
	$(MAKE) -C $(LIMINE)
	@touch $@

$(BUILD)/simpleos.iso: $(BUILD)/kernel.elf
$(TRAP_TEST_ISOS): $(BUILD)/tests/trap-%.iso: $(BUILD)/tests/trap-%.elf
$(FRAME_TEST_ISO): $(FRAME_TEST_ELF)
$(SCHED_TEST_ISOS): $(BUILD)/tests/sched-%.iso: $(BUILD)/tests/sched-%.elf
$(SYNC_TEST_ISO): $(SYNC_TEST_ELF)
$(FS_TEST_ISO): $(FS_TEST_ELF)
$(GUI_TEST_ISO): $(GUI_TEST_ELF)
$(BUILD)/simpleos.iso $(TRAP_TEST_ISOS) $(FRAME_TEST_ISOS) $(SCHED_TEST_ISOS) $(SYNC_TEST_ISO) $(FS_TEST_ISO) $(GUI_TEST_ISO): Makefile src/boot/limine.conf $(LIMINE)/.ready
	@mkdir -p $(@:.iso=-root)/boot/limine
	cp $(filter %.elf,$^) $(@:.iso=-root)/boot/kernel.elf
	cp src/boot/limine.conf $(@:.iso=-root)/boot/limine/limine.conf
	cp $(LIMINE)/limine-bios.sys $(LIMINE)/limine-bios-cd.bin $(@:.iso=-root)/boot/limine/
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
	    -no-emul-boot -boot-load-size 4 -boot-info-table $(@:.iso=-root) -o $@
	$(LIMINE)/limine bios-install $@

$(BUILD)/simpleos-disk.img: $(FS_FAT32_IMG)
	cp $< $@

run: build $(BUILD)/simpleos-disk.img
	qemu-system-x86_64 -cdrom $(BUILD)/simpleos.iso -boot d -m 128M \
	    -drive file=$(BUILD)/simpleos-disk.img,format=raw,if=ide,index=0 \
	    -display none -serial stdio -monitor none -no-reboot

run-gui: build $(BUILD)/simpleos-disk.img
	qemu-system-x86_64 -cdrom $(BUILD)/simpleos.iso -boot d -m 128M \
	    -drive file=$(BUILD)/simpleos-disk.img,format=raw,if=ide,index=0 \
	    -serial stdio -monitor none -no-reboot

$(BUILD)/tests/console_test: tests/console/console_test.cpp src/kernel/console.cpp include/kernel/console.hpp include/drivers/serial.hpp
	@mkdir -p $(@D)
	$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/console/console_test.cpp src/kernel/console.cpp -o $@

test: $(BUILD)/tests/console_test test-boot test-frames test-sync test-fs test-gui $(TRAP_TEST_TARGETS) $(SCHED_TEST_TARGETS)
	$(BUILD)/tests/console_test

test-boot: build $(FS_FAT32_IMG)
	sh scripts/test-boot.sh boot $(BUILD)

test-frames: $(FRAME_TEST_ISO)
	sh scripts/test-boot.sh frames $(BUILD)

test-sync: $(SYNC_TEST_ISO)
	sh scripts/test-boot.sh sync $(BUILD)

test-fs: $(FS_TEST_ISO) $(FS_FAT32_IMG)
	sh scripts/test-boot.sh fs $(BUILD)

test-gui: $(GUI_TEST_ISO) $(FS_FAT32_IMG)
	sh scripts/test-boot.sh gui $(BUILD)

test-timer: $(BUILD)/tests/sched-timer.iso
	sh scripts/test-boot.sh timer $(BUILD)

test-sched-coop: $(BUILD)/tests/sched-coop.iso
	sh scripts/test-boot.sh sched-coop $(BUILD)

test-sched-preempt: $(BUILD)/tests/sched-preempt.iso
	sh scripts/test-boot.sh sched-preempt $(BUILD)

$(TRAP_TEST_TARGETS): test-%: $(BUILD)/tests/trap-%.iso
	sh scripts/test-boot.sh $* $(BUILD)

clean:
	rm -rf $(BUILD)
