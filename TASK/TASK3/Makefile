SHELL := /bin/sh
.DELETE_ON_ERROR:

CC := gcc
CXX := g++
LD := ld
OBJCOPY := objcopy
BUILD := build

# 最小内核 + 中断模块 + 内存模块编译参数：freestanding C++17、高半区 kernel 代码模型、禁用 red zone。
CXXFLAGS := -std=c++17 -Wall -Wextra -Werror -O2 -g -ffreestanding \
    -fno-exceptions -fno-rtti -fno-stack-protector -fno-pie -fno-pic \
    -m64 -mno-red-zone -mcmodel=kernel -mgeneral-regs-only -Iinclude
BOOT_CFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -ffreestanding \
    -fno-stack-protector -fno-pie -fno-pic -m32 -mgeneral-regs-only -Iinclude

STAGE1_BIN := $(BUILD)/boot/stage1.bin
STAGE2_BIN := $(BUILD)/boot/stage2.bin
IMAGE := $(BUILD)/simpleos-mm.img

SOURCES := src/boot/boot.cpp src/drivers/serial.cpp src/drivers/pic.cpp src/drivers/pit.cpp \
    src/arch/x86_64/gdt.cpp src/arch/x86_64/idt.cpp src/arch/x86_64/trap.cpp \
    src/arch/x86_64/paging.cpp src/mm/physical_frames.cpp src/mm/kernel_heap.cpp \
    src/mm/address_space.cpp src/kernel/console.cpp src/kernel/main.cpp
ASM_SOURCES := src/boot/entry.S src/arch/x86_64/gdt_load.S src/arch/x86_64/trap_entry.S
OBJECTS := $(patsubst src/%.cpp,$(BUILD)/%.o,$(SOURCES)) \
    $(patsubst src/%.S,$(BUILD)/%.o,$(ASM_SOURCES))

FRAME_TEST_OBJECT := $(BUILD)/tests/mm/frames_test.o
FRAME_TEST_ELF := $(BUILD)/tests/frames.elf
FRAME_TEST_IMG := $(BUILD)/tests/frames.img
VERIFY_TEST_OBJECT := $(BUILD)/tests/mm/memory_verify_test.o
VERIFY_TEST_ELF := $(BUILD)/tests/memory-verify.elf
VERIFY_TEST_IMG := $(BUILD)/tests/memory-verify.img
MM_TEST_OBJECT := $(BUILD)/tests/mm/mm_test.o
MM_TEST_ELF := $(BUILD)/tests/mm.elf
MM_TEST_IMG := $(BUILD)/tests/mm.img
TRAP_TESTS := ud pf df
TRAP_TEST_OBJECTS := $(TRAP_TESTS:%=$(BUILD)/tests/trap/%_test.o)
TRAP_TEST_ELFS := $(TRAP_TESTS:%=$(BUILD)/tests/trap-%.elf)
TRAP_TEST_IMGS := $(TRAP_TEST_ELFS:.elf=.img)
TRAP_TEST_TARGETS := $(addprefix test-,$(TRAP_TESTS))

.PHONY: all build run run-verify test test-console test-boot test-frames test-verify test-mm $(TRAP_TEST_TARGETS) clean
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

# ── 64 位内核、中断模块与内存模块编译 ──
$(BUILD)/%.o: src/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/%.S
	@mkdir -p $(@D)
	$(CC) -m64 -g -Iinclude -MMD -MP -c $< -o $@

$(BUILD)/tests/%_test.o: tests/%_test.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

-include $(BUILD)/boot/stage2.d $(OBJECTS:.o=.d) $(FRAME_TEST_OBJECT:.o=.d) \
    $(VERIFY_TEST_OBJECT:.o=.d) $(MM_TEST_OBJECT:.o=.d) $(TRAP_TEST_OBJECTS:.o=.d)

$(BUILD)/kernel.elf: $(OBJECTS)
$(FRAME_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(FRAME_TEST_OBJECT)
$(VERIFY_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(VERIFY_TEST_OBJECT)
$(MM_TEST_ELF): $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(MM_TEST_OBJECT)
$(TRAP_TEST_ELFS): $(BUILD)/tests/trap-%.elf: $(filter-out $(BUILD)/kernel/main.o,$(OBJECTS)) $(BUILD)/tests/trap/%_test.o
$(BUILD)/kernel.elf $(FRAME_TEST_ELF) $(VERIFY_TEST_ELF) $(MM_TEST_ELF) $(TRAP_TEST_ELFS): linker.ld Makefile
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T linker.ld $(filter %.o,$^) -o $@

$(IMAGE): $(BUILD)/kernel.elf
$(FRAME_TEST_IMG): $(FRAME_TEST_ELF)
$(VERIFY_TEST_IMG): $(VERIFY_TEST_ELF)
$(MM_TEST_IMG): $(MM_TEST_ELF)
$(TRAP_TEST_IMGS): $(BUILD)/tests/trap-%.img: $(BUILD)/tests/trap-%.elf
$(IMAGE) $(FRAME_TEST_IMG) $(VERIFY_TEST_IMG) $(MM_TEST_IMG) $(TRAP_TEST_IMGS): $(STAGE1_BIN) $(STAGE2_BIN) scripts/make-boot-img.py Makefile
	python3 scripts/make-boot-img.py $(STAGE1_BIN) $(STAGE2_BIN) $(filter %.elf,$^) $@

run: build
	qemu-system-x86_64 -drive file=$(IMAGE),format=raw,if=ide,index=0,file.locking=off \
	    -boot c -m 128M -display none -serial stdio -monitor none -no-reboot

run-verify: $(VERIFY_TEST_IMG)
	qemu-system-x86_64 -drive file=$(VERIFY_TEST_IMG),format=raw,if=ide,index=0,file.locking=off \
	    -boot c -m 128M -display none -serial stdio -monitor none -no-reboot

$(BUILD)/tests/console_test: tests/console/console_test.cpp src/kernel/console.cpp include/kernel/console.hpp include/drivers/serial.hpp
	@mkdir -p $(@D)
	$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/console/console_test.cpp src/kernel/console.cpp -o $@

test-console: $(BUILD)/tests/console_test
	$(BUILD)/tests/console_test

test-boot: build
	sh scripts/test-boot.sh boot $(BUILD)

test-frames: $(FRAME_TEST_IMG)
	sh scripts/test-boot.sh frames $(BUILD)

test-verify: $(VERIFY_TEST_IMG)
	sh scripts/test-boot.sh verify $(BUILD)

test-mm: $(MM_TEST_IMG)
	sh scripts/test-boot.sh mm $(BUILD)

$(TRAP_TEST_TARGETS): test-%: $(BUILD)/tests/trap-%.img
	sh scripts/test-boot.sh $* $(BUILD)

test: test-console test-boot test-frames test-verify test-mm $(TRAP_TEST_TARGETS)

clean:
	rm -rf $(BUILD)
