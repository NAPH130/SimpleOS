#include "font8x8.hpp"
#include <drivers/ata.hpp>
#include <drivers/pit.hpp>
#include <fs/fat32.hpp>
#include <gui/desktop.hpp>
#include <mm/memory.hpp>
#include <task/scheduler.hpp>
#include <stddef.h>
#include <stdint.h>

namespace gui::desktop {
namespace {

constexpr uint32_t col_bg = 0xffffffu;
constexpr uint32_t col_panel = 0xf8fafcu;
constexpr uint32_t col_header = 0xf1f5f9u;
constexpr uint32_t col_border = 0xcbd5e1u;
constexpr uint32_t col_meter_bg = 0xe2e8f0u;
constexpr uint32_t col_accent = 0x0284c7u;
constexpr uint32_t col_text = 0x0f172au;
constexpr uint32_t col_muted = 0x475569u;
constexpr uint32_t col_term_bg = 0xffffffu;
constexpr uint32_t col_red = 0xdc2626u;
constexpr uint32_t col_green = 0x15803du;
constexpr uint32_t col_yellow = 0xb45309u;
constexpr uint32_t col_blue = 0x1d4ed8u;

constexpr uint32_t cell_w = 8;
constexpr uint32_t cell_h = 12;
constexpr uint32_t top_bar_h = 32;
constexpr uint32_t margin = 12;
constexpr uint32_t card_header_h = 26;
constexpr size_t max_term_cols = 128;
constexpr size_t max_term_rows = 64;

struct Cell {
    char ch = ' ';
    uint32_t fg = col_text;
};

struct Rect {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t w = 0;
    uint32_t h = 0;
};

bool active = false;
boot::FramebufferInfo fb{};
Rect sys_card{};
Rect fs_card{};
Rect term_win{};
Rect term_body{};

size_t term_cols = 0;
size_t term_rows = 0;
size_t cur_col = 0;
size_t cur_row = 0;
uint32_t current_fg = col_text;
Cell cells[max_term_rows][max_term_cols]{};

enum class AnsiState { normal, esc, csi };
AnsiState ansi_state = AnsiState::normal;
unsigned ansi_code = 0;

uint32_t pack_rgb(uint32_t rgb) {
    const uint32_t r = (rgb >> 16) & 0xffu;
    const uint32_t g = (rgb >> 8) & 0xffu;
    const uint32_t b = rgb & 0xffu;
    return (r << fb.red_shift) | (g << fb.green_shift) | (b << fb.blue_shift);
}

void put_pixel(uint32_t x, uint32_t y, uint32_t packed) {
    if (x >= fb.width || y >= fb.height) {
        return;
    }
    auto* row = reinterpret_cast<uint32_t*>(
        static_cast<uint8_t*>(fb.address) + y * fb.pitch);
    row[x] = packed;
}

void fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
    if (!active || x >= fb.width || y >= fb.height) {
        return;
    }
    const uint32_t x_end = (x + w > fb.width) ? static_cast<uint32_t>(fb.width) : (x + w);
    const uint32_t y_end = (y + h > fb.height) ? static_cast<uint32_t>(fb.height) : (y + h);
    const uint32_t packed = pack_rgb(rgb);
    for (uint32_t py = y; py < y_end; ++py) {
        auto* row = reinterpret_cast<uint32_t*>(
            static_cast<uint8_t*>(fb.address) + py * fb.pitch);
        for (uint32_t px = x; px < x_end; ++px) {
            row[px] = packed;
        }
    }
}

void draw_border(const Rect& r, uint32_t rgb) {
    fill_rect(r.x, r.y, r.w, 1, rgb);
    fill_rect(r.x, r.y + r.h - 1, r.w, 1, rgb);
    fill_rect(r.x, r.y, 1, r.h, rgb);
    fill_rect(r.x + r.w - 1, r.y, 1, r.h, rgb);
}

void draw_glyph(uint32_t x, uint32_t y, char ch, uint32_t fg, uint32_t bg) {
    const uint8_t code = static_cast<uint8_t>(ch);
    const uint8_t* bitmap = (code >= 0x20 && code <= 0x7e)
        ? font8x8[code - 0x20] : font8x8[0];
    const uint32_t fg_packed = pack_rgb(fg);
    const uint32_t bg_packed = pack_rgb(bg);

    for (uint32_t row = 0; row < cell_h; ++row) {
        const uint8_t bits = (row >= 2 && row < 10) ? bitmap[row - 2] : 0;
        for (uint32_t col = 0; col < cell_w; ++col) {
            const bool set = (bits & (0x80u >> col)) != 0;
            put_pixel(x + col, y + row, set ? fg_packed : bg_packed);
        }
    }
}

void draw_text(uint32_t x, uint32_t y, const char* text, uint32_t fg, uint32_t bg) {
    if (text == nullptr) {
        return;
    }
    uint32_t cx = x;
    while (*text != '\0') {
        draw_glyph(cx, y, *text++, fg, bg);
        cx += cell_w;
    }
}

size_t append_str(char* dst, size_t pos, size_t cap, const char* src) {
    if (src == nullptr) {
        return pos;
    }
    while (*src != '\0' && pos + 1 < cap) {
        dst[pos++] = *src++;
    }
    dst[pos] = '\0';
    return pos;
}

size_t append_uint(char* dst, size_t pos, size_t cap, uint64_t val) {
    char tmp[24]{};
    size_t len = 0;
    do {
        tmp[len++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    } while (val != 0);
    while (len > 0 && pos + 1 < cap) {
        dst[pos++] = tmp[--len];
    }
    dst[pos] = '\0';
    return pos;
}

void draw_card_frame(const Rect& r, const char* title, bool dots) {
    fill_rect(r.x, r.y, r.w, r.h, col_panel);
    fill_rect(r.x, r.y, r.w, card_header_h, col_header);
    draw_border(r, col_border);
    fill_rect(r.x + 1, r.y + card_header_h, r.w - 2, 1, col_border);

    uint32_t tx = r.x + 10;
    if (dots) {
        fill_rect(r.x + 10, r.y + 9, 8, 8, col_red);
        fill_rect(r.x + 22, r.y + 9, 8, 8, col_yellow);
        fill_rect(r.x + 34, r.y + 9, 8, 8, col_green);
        tx = r.x + 50;
    }
    draw_text(tx, r.y + 7, title, col_accent, col_header);
}

void render_cell(size_t row, size_t col, bool cursor) {
    const uint32_t px = term_body.x + static_cast<uint32_t>(col) * cell_w;
    const uint32_t py = term_body.y + static_cast<uint32_t>(row) * cell_h;
    const Cell& c = cells[row][col];
    if (cursor) {
        draw_glyph(px, py, c.ch == ' ' ? ' ' : c.ch, col_term_bg, col_accent);
    } else {
        draw_glyph(px, py, c.ch, c.fg, col_term_bg);
    }
}

void redraw_terminal_all() {
    fill_rect(term_body.x - 6, term_body.y - 6, term_body.w + 12, term_body.h + 12, col_term_bg);
    for (size_t r = 0; r < term_rows; ++r) {
        for (size_t c = 0; c < term_cols; ++c) {
            render_cell(r, c, r == cur_row && c == cur_col);
        }
    }
}

void scroll_terminal() {
    for (size_t r = 1; r < term_rows; ++r) {
        for (size_t c = 0; c < term_cols; ++c) {
            cells[r - 1][c] = cells[r][c];
        }
    }
    for (size_t c = 0; c < term_cols; ++c) {
        cells[term_rows - 1][c] = {' ', col_text};
    }
    cur_row = term_rows - 1;
    redraw_terminal_all();
}

void advance_line() {
    render_cell(cur_row, cur_col, false);
    cur_col = 0;
    if (cur_row + 1 < term_rows) {
        ++cur_row;
        render_cell(cur_row, cur_col, true);
    } else {
        scroll_terminal();
    }
}

void apply_ansi_sgr(unsigned code) {
    switch (code) {
        case 0:  current_fg = col_text; break;
        case 31: current_fg = col_red; break;
        case 32: current_fg = col_green; break;
        case 33: current_fg = col_yellow; break;
        case 34: current_fg = col_blue; break;
        case 36: current_fg = col_accent; break;
        default: break;
    }
}

}

bool init(const boot::FramebufferInfo& info) {
    if (info.address == nullptr || info.bpp != 32 || info.width < 640 || info.height < 480) {
        return false;
    }
    fb = info;
    active = true;

    // 绘制桌面底色与顶部状态栏。
    fill_rect(0, 0, static_cast<uint32_t>(fb.width), static_cast<uint32_t>(fb.height), col_bg);
    fill_rect(0, 0, static_cast<uint32_t>(fb.width), top_bar_h, col_header);
    fill_rect(0, top_bar_h, static_cast<uint32_t>(fb.width), 2, col_accent);

    const uint32_t content_y = top_bar_h + 2 + margin;
    const uint32_t content_h = static_cast<uint32_t>(fb.height) - content_y - margin;
    const uint32_t sidebar_w = (fb.width >= 960) ? 284 : 220;

    const uint32_t sys_h = (content_h * 55) / 100;
    sys_card = {margin, content_y, sidebar_w, sys_h};
    fs_card = {margin, content_y + sys_h + margin, sidebar_w, content_h - sys_h - margin};

    const uint32_t term_x = margin + sidebar_w + margin;
    term_win = {term_x, content_y, static_cast<uint32_t>(fb.width) - term_x - margin, content_h};
    term_body = {
        term_win.x + 8,
        term_win.y + card_header_h + 8,
        term_win.w - 16,
        term_win.h - card_header_h - 16,
    };

    term_cols = term_body.w / cell_w;
    term_rows = term_body.h / cell_h;
    if (term_cols > max_term_cols) term_cols = max_term_cols;
    if (term_rows > max_term_rows) term_rows = max_term_rows;

    draw_card_frame(sys_card, "System Monitor", false);
    draw_card_frame(fs_card, "Storage / FAT32", false);
    draw_card_frame(term_win, "Terminal - /", true);
    terminal_clear();
    refresh_status();
    return true;
}

bool is_active() {
    return active;
}

void terminal_clear() {
    if (!active) {
        return;
    }
    for (size_t r = 0; r < term_rows; ++r) {
        for (size_t c = 0; c < term_cols; ++c) {
            cells[r][c] = {' ', col_text};
        }
    }
    cur_col = 0;
    cur_row = 0;
    current_fg = col_text;
    ansi_state = AnsiState::normal;
    redraw_terminal_all();
}

void set_terminal_cwd(const char* cwd) {
    if (!active) {
        return;
    }
    char title[64]{};
    size_t pos = append_str(title, 0, sizeof(title), "Terminal - ");
    (void)append_str(title, pos, sizeof(title), cwd != nullptr ? cwd : "/");
    fill_rect(term_win.x + 48, term_win.y + 4, term_win.w - 52, card_header_h - 6, col_header);
    draw_text(term_win.x + 50, term_win.y + 7, title, col_accent, col_header);
}

void terminal_put_char(char character) {
    if (!active || term_cols == 0 || term_rows == 0) {
        return;
    }

    if (ansi_state == AnsiState::esc) {
        if (character == '[') {
            ansi_state = AnsiState::csi;
            ansi_code = 0;
        } else {
            ansi_state = AnsiState::normal;
        }
        return;
    }
    if (ansi_state == AnsiState::csi) {
        if (character >= '0' && character <= '9') {
            ansi_code = ansi_code * 10 + static_cast<unsigned>(character - '0');
            return;
        }
        if (character == 'm') {
            apply_ansi_sgr(ansi_code);
        }
        ansi_state = AnsiState::normal;
        return;
    }
    if (character == '\x1b') {
        ansi_state = AnsiState::esc;
        return;
    }

    if (character == '\r') {
        render_cell(cur_row, cur_col, false);
        cur_col = 0;
        render_cell(cur_row, cur_col, true);
        return;
    }
    if (character == '\n') {
        advance_line();
        return;
    }
    if (character == '\b') {
        render_cell(cur_row, cur_col, false);
        if (cur_col > 0) {
            --cur_col;
            cells[cur_row][cur_col] = {' ', col_text};
        }
        render_cell(cur_row, cur_col, true);
        return;
    }
    if (static_cast<uint8_t>(character) < 0x20 || static_cast<uint8_t>(character) > 0x7e) {
        return;
    }

    cells[cur_row][cur_col] = {character, current_fg};
    render_cell(cur_row, cur_col, false);
    if (cur_col + 1 < term_cols) {
        ++cur_col;
        render_cell(cur_row, cur_col, true);
    } else {
        advance_line();
    }
}

void refresh_status() {
    if (!active) {
        return;
    }
    const auto mem = mm::memory_stats();
    const auto sched = task::scheduler_stats();
    const uint64_t ticks = drivers::pit::ticks();
    const uint32_t freq = drivers::pit::frequency_hz();
    const uint64_t uptime_s = freq > 0 ? (ticks / freq) : 0;
    const uint64_t used_kib = mem.used_frames * 4;
    const uint64_t total_kib = mem.total_frames * 4;
    const uint32_t pct = mem.total_frames > 0
        ? static_cast<uint32_t>((mem.used_frames * 100) / mem.total_frames) : 0;

    // 1. 顶部状态栏。
    fill_rect(0, 0, static_cast<uint32_t>(fb.width), top_bar_h, col_header);
    draw_text(14, 10, "SimpleOS x86_64 Desktop", col_accent, col_header);

    char bar[96]{};
    size_t p = append_str(bar, 0, sizeof(bar), "PIT:");
    p = append_uint(bar, p, sizeof(bar), freq);
    p = append_str(bar, p, sizeof(bar), "Hz  Mem:");
    p = append_uint(bar, p, sizeof(bar), used_kib / 1024);
    p = append_str(bar, p, sizeof(bar), "/");
    p = append_uint(bar, p, sizeof(bar), total_kib / 1024);
    p = append_str(bar, p, sizeof(bar), "MiB  Up:");
    p = append_uint(bar, p, sizeof(bar), uptime_s);
    p = append_str(bar, p, sizeof(bar), "s");
    const uint32_t bar_w = static_cast<uint32_t>(p) * cell_w;
    if (fb.width > bar_w + 16) {
        draw_text(static_cast<uint32_t>(fb.width) - bar_w - 14, 10, bar, col_text, col_header);
    }

    // 2. 左侧 System Monitor 卡片。
    const uint32_t sx = sys_card.x + 12;
    uint32_t sy = sys_card.y + card_header_h + 10;
    fill_rect(sys_card.x + 2, sys_card.y + card_header_h + 2,
              sys_card.w - 4, sys_card.h - card_header_h - 4, col_panel);

    draw_text(sx, sy, "Arch : x86_64 (Ring 0/3)", col_text, col_panel);
    sy += 18;
    draw_text(sx, sy, "Memory Usage:", col_muted, col_panel);
    sy += 16;

    const uint32_t meter_w = sys_card.w - 24;
    fill_rect(sx, sy, meter_w, 12, col_meter_bg);
    const uint32_t fill_w = (meter_w * (pct > 100 ? 100 : pct)) / 100;
    fill_rect(sx, sy, fill_w == 0 && mem.used_frames > 0 ? 4 : fill_w, 12, col_accent);
    draw_border({sx, sy, meter_w, 12}, col_border);
    sy += 18;

    char line[64]{};
    p = append_str(line, 0, sizeof(line), "Used : ");
    p = append_uint(line, p, sizeof(line), used_kib);
    p = append_str(line, p, sizeof(line), " KiB (");
    p = append_uint(line, p, sizeof(line), pct);
    (void)append_str(line, p, sizeof(line), "%)");
    draw_text(sx, sy, line, col_text, col_panel);
    sy += 16;

    p = append_str(line, 0, sizeof(line), "Free : ");
    p = append_uint(line, p, sizeof(line), mem.free_frames);
    (void)append_str(line, p, sizeof(line), " frames");
    draw_text(sx, sy, line, col_green, col_panel);
    sy += 22;

    p = append_str(line, 0, sizeof(line), "Sched: ");
    (void)append_str(line, p, sizeof(line),
                     task::scheduler_policy() == task::Policy::mlfq ? "MLFQ (3-lvl)" : "Round-Robin");
    draw_text(sx, sy, line, col_accent, col_panel);
    sy += 16;

    p = append_str(line, 0, sizeof(line), "Ticks: ");
    (void)append_uint(line, p, sizeof(line), ticks);
    draw_text(sx, sy, line, col_text, col_panel);
    sy += 16;

    p = append_str(line, 0, sizeof(line), "CtxSw: ");
    p = append_uint(line, p, sizeof(line), sched.context_switches);
    p = append_str(line, p, sizeof(line), " Pre:");
    (void)append_uint(line, p, sizeof(line), sched.preemptions);
    draw_text(sx, sy, line, col_muted, col_panel);

    // 3. 左侧 Storage / FAT32 卡片。
    const uint32_t fx = fs_card.x + 12;
    uint32_t fy = fs_card.y + card_header_h + 10;
    fill_rect(fs_card.x + 2, fs_card.y + card_header_h + 2,
              fs_card.w - 4, fs_card.h - card_header_h - 4, col_panel);

    if (drivers::ata::is_initialized()) {
        p = append_str(line, 0, sizeof(line), "Disk : ");
        (void)append_str(line, p, sizeof(line), drivers::ata::model_name());
        draw_text(fx, fy, line, col_text, col_panel);
        fy += 16;
    } else {
        draw_text(fx, fy, "Disk : (none)", col_yellow, col_panel);
        fy += 16;
    }

    if (fs::fat32::is_mounted()) {
        const auto& vol = fs::fat32::volume_info();
        p = append_str(line, 0, sizeof(line), "FS   : FAT32 '");
        p = append_str(line, p, sizeof(line), vol.volume_label);
        (void)append_str(line, p, sizeof(line), "'");
        draw_text(fx, fy, line, col_green, col_panel);
        fy += 16;

        p = append_str(line, 0, sizeof(line), "Clust: ");
        p = append_uint(line, p, sizeof(line), vol.cluster_count);
        p = append_str(line, p, sizeof(line), " x ");
        p = append_uint(line, p, sizeof(line),
                        static_cast<uint64_t>(vol.sectors_per_cluster) * vol.bytes_per_sector);
        (void)append_str(line, p, sizeof(line), "B");
        draw_text(fx, fy, line, col_muted, col_panel);
        fy += 20;
        draw_text(fx, fy, "Try: ls, tree, df, free", col_accent, col_panel);
        fy += 16;
        draw_text(fx, fy, "     readelf, exec, cat", col_accent, col_panel);
    } else {
        draw_text(fx, fy, "FS   : unmounted", col_yellow, col_panel);
    }
}

}
