#include <arch/x86_64/cpu.hpp>
#include <drivers/ata.hpp>

namespace drivers::ata {
namespace {

constexpr uint16_t primary_io = 0x1f0;
constexpr uint16_t primary_ctrl = 0x3f6;

constexpr uint16_t reg_data = primary_io + 0;
constexpr uint16_t reg_sector_count = primary_io + 2;
constexpr uint16_t reg_lba_low = primary_io + 3;
constexpr uint16_t reg_lba_mid = primary_io + 4;
constexpr uint16_t reg_lba_high = primary_io + 5;
constexpr uint16_t reg_drive_head = primary_io + 6;
constexpr uint16_t reg_status = primary_io + 7;
constexpr uint16_t reg_command = primary_io + 7;

constexpr uint8_t ctrl_disable_irq = 0x02; // nIEN=1，轮询读取期间不触发 IRQ14。
constexpr uint8_t cmd_read_sectors = 0x20;
constexpr uint8_t cmd_write_sectors = 0x30;
constexpr uint8_t cmd_cache_flush = 0xe7;
constexpr uint8_t cmd_identify = 0xec;

constexpr uint8_t status_err = 0x01;
constexpr uint8_t status_drq = 0x08;
constexpr uint8_t status_df = 0x20;
constexpr uint8_t status_bsy = 0x80;

constexpr uint32_t poll_limit = 1000000;
constexpr uint32_t max_lba28 = 1u << 28;

bool ready = false;
uint8_t active_lba_head = 0xe0; // 0xe0 = Primary Master，0xf0 = Primary Slave（数据盘）
uint32_t total_sectors = 0;
char model[41]{};

void delay_400ns() {
    // 连续读取 4 次备用状态端口即可满足 ATA 规范要求的 400 ns 选盘延迟。
    for (int i = 0; i < 4; ++i) {
        (void)x86_64::in8(primary_ctrl);
    }
}

bool wait_not_busy() {
    for (uint32_t spin = 0; spin < poll_limit; ++spin) {
        if ((x86_64::in8(reg_status) & status_bsy) == 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

bool wait_data_ready() {
    for (uint32_t spin = 0; spin < poll_limit; ++spin) {
        const uint8_t status = x86_64::in8(reg_status);
        if ((status & status_bsy) != 0) {
            asm volatile("pause");
            continue;
        }
        if ((status & (status_err | status_df)) != 0) {
            return false;
        }
        if ((status & status_drq) != 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

void extract_model(const uint16_t (&identify)[256]) {
    // IDENTIFY 字 27..46 保存 40 字节型号字符串，每个 16 位字内高低字节互换。
    for (size_t word = 0; word < 20; ++word) {
        const uint16_t value = identify[27 + word];
        model[word * 2] = static_cast<char>(value >> 8);
        model[word * 2 + 1] = static_cast<char>(value & 0xffu);
    }
    size_t length = 40;
    while (length > 0 && (model[length - 1] == ' ' || model[length - 1] == '\0')) {
        --length;
    }
    model[length] = '\0';
}

bool probe_drive(uint8_t select_byte, uint8_t lba_base) {
    x86_64::out8(primary_ctrl, ctrl_disable_irq);
    x86_64::out8(reg_drive_head, select_byte);
    delay_400ns();

    x86_64::out8(reg_sector_count, 0);
    x86_64::out8(reg_lba_low, 0);
    x86_64::out8(reg_lba_mid, 0);
    x86_64::out8(reg_lba_high, 0);
    x86_64::out8(reg_command, cmd_identify);
    delay_400ns();

    const uint8_t st = x86_64::in8(reg_status);
    if (st == 0 || st == 0xffu) {
        return false;
    }
    if (!wait_not_busy()) {
        return false;
    }
    // 非零签名通常表示 ATAPI 光驱或 SATA 设备，而非标准 ATA 硬盘。
    if (x86_64::in8(reg_lba_mid) != 0 || x86_64::in8(reg_lba_high) != 0) {
        return false;
    }
    if (!wait_data_ready()) {
        return false;
    }

    uint16_t identify[256]{};
    for (size_t index = 0; index < 256; ++index) {
        identify[index] = x86_64::in16(reg_data);
    }

    const uint32_t sectors = static_cast<uint32_t>(identify[60])
        | (static_cast<uint32_t>(identify[61]) << 16);
    if (sectors == 0) {
        return false;
    }

    active_lba_head = lba_base;
    total_sectors = sectors;
    extract_model(identify);
    ready = true;
    return true;
}

}

bool init() {
    ready = false;
    active_lba_head = 0xe0;
    total_sectors = 0;
    model[0] = '\0';

    if (x86_64::in8(reg_status) == 0xffu) {
        return false;
    }
    // 启动盘挂载在 Primary Master (index=0)，FAT32 数据盘挂载在 Primary Slave (index=1)；
    // 因此优先探测 Primary Slave（0xb0），若未挂载从盘再回退主盘（0xa0）。
    return probe_drive(0xb0, 0xf0) || probe_drive(0xa0, 0xe0);
}

bool is_initialized() {
    return ready;
}

uint32_t sector_count() {
    return total_sectors;
}

const char* model_name() {
    return model;
}

bool read_sector(uint32_t lba, void* buffer) {
    if (!ready || buffer == nullptr || lba >= total_sectors || lba >= max_lba28) {
        return false;
    }
    if (!wait_not_busy()) {
        return false;
    }

    x86_64::out8(primary_ctrl, ctrl_disable_irq);
    x86_64::out8(reg_drive_head, static_cast<uint8_t>(active_lba_head | ((lba >> 24) & 0x0fu)));
    x86_64::out8(reg_sector_count, 1);
    x86_64::out8(reg_lba_low, static_cast<uint8_t>(lba & 0xffu));
    x86_64::out8(reg_lba_mid, static_cast<uint8_t>((lba >> 8) & 0xffu));
    x86_64::out8(reg_lba_high, static_cast<uint8_t>((lba >> 16) & 0xffu));
    x86_64::out8(reg_command, cmd_read_sectors);
    delay_400ns();

    if (!wait_data_ready()) {
        return false;
    }

    auto* words = static_cast<uint16_t*>(buffer);
    for (size_t index = 0; index < sector_size / sizeof(uint16_t); ++index) {
        words[index] = x86_64::in16(reg_data);
    }
    return true;
}

bool write_sector(uint32_t lba, const void* buffer) {
    if (!ready || buffer == nullptr || lba >= total_sectors || lba >= max_lba28) {
        return false;
    }
    if (!wait_not_busy()) {
        return false;
    }

    x86_64::out8(primary_ctrl, ctrl_disable_irq);
    x86_64::out8(reg_drive_head, static_cast<uint8_t>(active_lba_head | ((lba >> 24) & 0x0fu)));
    x86_64::out8(reg_sector_count, 1);
    x86_64::out8(reg_lba_low, static_cast<uint8_t>(lba & 0xffu));
    x86_64::out8(reg_lba_mid, static_cast<uint8_t>((lba >> 8) & 0xffu));
    x86_64::out8(reg_lba_high, static_cast<uint8_t>((lba >> 16) & 0xffu));
    x86_64::out8(reg_command, cmd_write_sectors);
    delay_400ns();

    if (!wait_data_ready()) {
        return false;
    }

    const auto* words = static_cast<const uint16_t*>(buffer);
    for (size_t index = 0; index < sector_size / sizeof(uint16_t); ++index) {
        x86_64::out16(reg_data, words[index]);
    }

    x86_64::out8(reg_command, cmd_cache_flush);
    delay_400ns();
    return wait_not_busy();
}

}
