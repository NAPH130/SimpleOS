#include "font8x8.hpp"
#include <drivers/ata.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/pit.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>
#include <kernel/shell.hpp>
#include <loader/elf.hpp>
#include <mm/memory.hpp>
#include <task/scheduler.hpp>
#include <stddef.h>
#include <stdint.h>

namespace gui::desktop {
namespace {

// 高对比度白色浅色主题配色。
constexpr uint32_t col_bg = 0xffffffu;
constexpr uint32_t col_panel = 0xf8fafcu;
constexpr uint32_t col_header = 0xf1f5f9u;
constexpr uint32_t col_toolbar = 0xeff6ffu;
constexpr uint32_t col_select_bg = 0xe0f2feu;
constexpr uint32_t col_border = 0xcbd5e1u;
constexpr uint32_t col_accent = 0x0284c7u;
constexpr uint32_t col_shell_accent = 0x15803du;
constexpr uint32_t col_text = 0x0f172au;
constexpr uint32_t col_muted = 0x475569u;
constexpr uint32_t col_term_bg = 0xffffffu;
constexpr uint32_t col_red = 0xdc2626u;
constexpr uint32_t col_green = 0x15803du;
constexpr uint32_t col_yellow = 0xb45309u;
constexpr uint32_t col_blue = 0x1d4ed8u;
constexpr uint32_t col_input_bg = 0xfffbebu;

constexpr uint32_t cell_w = 8;
constexpr uint32_t cell_h = 12;
constexpr uint32_t top_bar_h = 32;
constexpr uint32_t margin = 12;
constexpr uint32_t card_header_h = 26;
constexpr size_t max_term_cols = 128;
constexpr size_t max_term_rows = 64;
constexpr size_t max_fm_entries = 64;
constexpr size_t max_input_len = 96;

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

enum class FmMode {
    browse,
    new_file,
    new_dir,
    edit_file,
    confirm_delete,
};

bool active = false;
boot::FramebufferInfo fb{};
Focus active_focus = Focus::shell;

Rect fm_win{};
Rect preview_win{};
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

char fm_cwd[128] = "/";
fs::fat32::EntryInfo fm_entries[max_fm_entries]{};
size_t fm_count = 0;
size_t fm_selected = 0;
size_t fm_scroll = 0;
FmMode fm_mode = FmMode::browse;
char fm_input[max_input_len]{};
size_t fm_input_len = 0;
char fm_status[96] = "Ready (Tab: switch Files/Shell)";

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

void draw_border(const Rect& r, uint32_t rgb, uint32_t thickness = 1) {
    fill_rect(r.x, r.y, r.w, thickness, rgb);
    fill_rect(r.x, r.y + r.h - thickness, r.w, thickness, rgb);
    fill_rect(r.x, r.y, thickness, r.h, rgb);
    fill_rect(r.x + r.w - thickness, r.y, thickness, r.h, rgb);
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

void draw_text_clipped(uint32_t x, uint32_t y, uint32_t max_chars,
                       const char* text, uint32_t fg, uint32_t bg) {
    if (text == nullptr) {
        return;
    }
    uint32_t cx = x;
    uint32_t drawn = 0;
    while (*text != '\0' && drawn < max_chars) {
        draw_glyph(cx, y, *text++, fg, bg);
        cx += cell_w;
        ++drawn;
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

void set_status_msg(const char* a, const char* b = nullptr) {
    size_t p = append_str(fm_status, 0, sizeof(fm_status), a);
    if (b != nullptr) {
        (void)append_str(fm_status, p, sizeof(fm_status), b);
    }
}

bool name_ends_with_elf(const char* name) {
    size_t len = 0;
    while (name[len] != '\0') {
        ++len;
    }
    if (len < 4) {
        return false;
    }
    auto up = [](char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; };
    return name[len - 4] == '.' && up(name[len - 3]) == 'E'
        && up(name[len - 2]) == 'L' && up(name[len - 1]) == 'F';
}

void build_child_path(const char* child_name, char (&out)[128]) {
    size_t p = append_str(out, 0, sizeof(out), fm_cwd);
    if (p == 0 || out[p - 1] != '/') {
        p = append_str(out, p, sizeof(out), "/");
    }
    (void)append_str(out, p, sizeof(out), child_name);
}

void draw_window_frame(const Rect& r, const char* title, bool dots, bool focused, uint32_t accent) {
    fill_rect(r.x, r.y, r.w, card_header_h, col_header);
    fill_rect(r.x + 1, r.y + card_header_h, r.w - 2, 1, col_border);
    draw_border(r, focused ? accent : col_border, focused ? 2 : 1);

    uint32_t tx = r.x + 10;
    if (dots) {
        fill_rect(r.x + 10, r.y + 9, 8, 8, col_red);
        fill_rect(r.x + 22, r.y + 9, 8, 8, col_yellow);
        fill_rect(r.x + 34, r.y + 9, 8, 8, col_green);
        tx = r.x + 50;
    }
    const uint32_t max_chars = (r.w > (tx - r.x) + 12) ? ((r.w - (tx - r.x) - 12) / cell_w) : 0;
    draw_text_clipped(tx, r.y + 7, max_chars, title, focused ? accent : col_text, col_header);
}

void render_cell(size_t row, size_t col, bool cursor) {
    const uint32_t px = term_body.x + static_cast<uint32_t>(col) * cell_w;
    const uint32_t py = term_body.y + static_cast<uint32_t>(row) * cell_h;
    const Cell& c = cells[row][col];
    if (cursor) {
        draw_glyph(px, py, c.ch == ' ' ? ' ' : c.ch, col_term_bg,
                   active_focus == Focus::shell ? col_shell_accent : col_muted);
    } else {
        draw_glyph(px, py, c.ch, c.fg, col_term_bg);
    }
}

void redraw_terminal_all() {
    fill_rect(term_win.x + 2, term_win.y + card_header_h + 1,
              term_win.w - 4, term_win.h - card_header_h - 3, col_term_bg);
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

void draw_preview_panel() {
    if (!active) {
        return;
    }
    char title[80]{};
    if (fm_mode == FmMode::edit_file && fm_selected < fm_count) {
        size_t p = append_str(title, 0, sizeof(title), "Edit: ");
        (void)append_str(title, p, sizeof(title), fm_entries[fm_selected].name);
    } else {
        (void)append_str(title, 0, sizeof(title), "Preview / FAT32 & ELF Inspector");
    }

    fill_rect(preview_win.x + 2, preview_win.y + card_header_h + 1,
              preview_win.w - 4, preview_win.h - card_header_h - 3, col_panel);
    draw_window_frame(preview_win, title, false,
                      active_focus == Focus::files && fm_mode == FmMode::edit_file, col_accent);

    const uint32_t px = preview_win.x + 10;
    uint32_t py = preview_win.y + card_header_h + 8;
    const uint32_t max_chars = (preview_win.w > 24) ? ((preview_win.w - 24) / cell_w) : 0;
    const uint32_t y_limit = preview_win.y + preview_win.h - 16;

    if (!fs::fat32::is_mounted()) {
        draw_text_clipped(px, py, max_chars, "FAT32 volume not mounted.", col_yellow, col_panel);
        return;
    }
    if (fm_count == 0 || fm_selected >= fm_count) {
        draw_text_clipped(px, py, max_chars, "(Empty directory - press N for file, M for folder)",
                          col_muted, col_panel);
        return;
    }

    const auto& entry = fm_entries[fm_selected];
    char full_path[128]{};
    build_child_path(entry.name, full_path);

    if (fm_mode == FmMode::edit_file) {
        draw_text_clipped(px, py, max_chars, "Mode: Text Editor  [Enter] Save to FAT32  [Esc] Cancel",
                          col_accent, col_panel);
        py += 18;
        const uint32_t box_h = (y_limit > py + 8) ? (y_limit - py) : 24;
        Rect box{px, py, preview_win.w - 20, box_h};
        fill_rect(box.x, box.y, box.w, box.h, col_input_bg);
        draw_border(box, col_accent);
        char display[max_input_len + 2]{};
        size_t p = append_str(display, 0, sizeof(display), fm_input);
        (void)append_str(display, p, sizeof(display), "_");
        draw_text_clipped(box.x + 6, box.y + 8, max_chars > 2 ? max_chars - 2 : 0,
                          display, col_text, col_input_bg);
        return;
    }

    // 元数据与 FAT 簇链展示。
    char line[128]{};
    size_t p = append_str(line, 0, sizeof(line), "Path : ");
    p = append_str(line, p, sizeof(line), full_path);
    p = append_str(line, p, sizeof(line), entry.is_directory ? "  [DIR]" : "  [FILE]");
    draw_text_clipped(px, py, max_chars, line, col_text, col_panel);
    py += 15;

    p = append_str(line, 0, sizeof(line), "Size : ");
    p = append_uint(line, p, sizeof(line), entry.file_size);
    p = append_str(line, p, sizeof(line), " B   Start Cluster: ");
    (void)append_uint(line, p, sizeof(line), entry.first_cluster);
    draw_text_clipped(px, py, max_chars, line, col_muted, col_panel);
    py += 15;

    if (entry.first_cluster != 0) {
        uint32_t chain[32]{};
        size_t chain_len = 0;
        if (fs::fat32::read_cluster_chain(entry.first_cluster, chain, 32, chain_len)) {
            p = append_str(line, 0, sizeof(line), "FAT  : ");
            const size_t show = chain_len < 6 ? chain_len : 6;
            for (size_t i = 0; i < show; ++i) {
                p = append_uint(line, p, sizeof(line), chain[i]);
                p = append_str(line, p, sizeof(line), "->");
            }
            if (chain_len > show) {
                p = append_str(line, p, sizeof(line), "...(");
                p = append_uint(line, p, sizeof(line), chain_len);
                (void)append_str(line, p, sizeof(line), " clust)");
            } else {
                (void)append_str(line, p, sizeof(line), "EOC");
            }
            draw_text_clipped(px, py, max_chars, line, col_blue, col_panel);
            py += 16;
        }
    }

    fill_rect(px, py, preview_win.w - 20, 1, col_border);
    py += 8;

    if (entry.is_directory) {
        draw_text_clipped(px, py, max_chars, "Press [Enter] to open directory, [D] to delete if empty.",
                          col_muted, col_panel);
        return;
    }

    if (name_ends_with_elf(entry.name)) {
        uint8_t hdr_buf[512]{};
        size_t got = 0;
        loader::ElfInfo info{};
        if (fs::read_file(full_path, 0, hdr_buf, sizeof(hdr_buf), got)
            && loader::inspect_elf(hdr_buf, got, info)) {
            draw_text_clipped(px, py, max_chars, "ELF64 Executable (ET_EXEC, x86_64)",
                              col_green, col_panel);
            py += 15;
            p = append_str(line, 0, sizeof(line), "Entry: 0x400000   PT_LOAD segments: ");
            (void)append_uint(line, p, sizeof(line), info.load_segment_count);
            draw_text_clipped(px, py, max_chars, line, col_text, col_panel);
            py += 18;
        }
        draw_text_clipped(px, py, max_chars, "Press [Enter] to load & execute in Terminal.",
                          col_accent, col_panel);
        return;
    }

    // 文本文件内容预览。
    char preview_buf[512]{};
    size_t got = 0;
    if (!fs::read_file(full_path, 0, preview_buf, sizeof(preview_buf) - 1, got)) {
        draw_text_clipped(px, py, max_chars, "(Cannot read file preview)", col_red, col_panel);
        return;
    }
    if (got == 0) {
        draw_text_clipped(px, py, max_chars, "(Empty file - press [E] to write content)",
                          col_muted, col_panel);
        return;
    }
    preview_buf[got] = '\0';

    size_t idx = 0;
    while (idx < got && py + cell_h <= y_limit) {
        char row_text[96]{};
        size_t col = 0;
        while (idx < got && preview_buf[idx] != '\n' && col + 1 < sizeof(row_text)
               && col < max_chars) {
            const char ch = preview_buf[idx++];
            if (ch != '\r') {
                row_text[col++] = (static_cast<uint8_t>(ch) >= 0x20 && static_cast<uint8_t>(ch) <= 0x7e)
                    ? ch : '.';
            }
        }
        if (idx < got && preview_buf[idx] == '\n') {
            ++idx;
        }
        row_text[col] = '\0';
        draw_text_clipped(px, py, max_chars, row_text, col_text, col_panel);
        py += 13;
    }
}

void draw_file_manager() {
    if (!active) {
        return;
    }
    char title[80]{};
    size_t p = append_str(title, 0, sizeof(title), "Files: ");
    (void)append_str(title, p, sizeof(title), fm_cwd);

    fill_rect(fm_win.x + 2, fm_win.y + card_header_h + 1,
              fm_win.w - 4, fm_win.h - card_header_h - 3, col_panel);
    draw_window_frame(fm_win, title, false, active_focus == Focus::files, col_accent);

    // 快捷键工具条。
    const uint32_t tb_y = fm_win.y + card_header_h + 2;
    fill_rect(fm_win.x + 2, tb_y, fm_win.w - 4, 18, col_toolbar);
    fill_rect(fm_win.x + 2, tb_y + 18, fm_win.w - 4, 1, col_border);
    const uint32_t max_chars = (fm_win.w > 20) ? ((fm_win.w - 20) / cell_w) : 0;
    draw_text_clipped(fm_win.x + 10, tb_y + 3, max_chars,
                      "[Enter]Open [Bksp]Up [N]File [M]Dir [E]Edit [D]Del",
                      col_accent, col_toolbar);

    // 底部操作/状态条（用于展示反馈或 New File / Mkdir / Confirm Delete 输入框）。
    const uint32_t footer_h = 24;
    const uint32_t footer_y = fm_win.y + fm_win.h - footer_h - 2;
    const uint32_t list_y = tb_y + 22;
    const uint32_t list_h = (footer_y > list_y + 4) ? (footer_y - list_y - 4) : 0;
    const uint32_t row_h = 18;
    const size_t visible_rows = list_h / row_h;

    if (fm_selected < fm_scroll) {
        fm_scroll = fm_selected;
    } else if (visible_rows > 0 && fm_selected >= fm_scroll + visible_rows) {
        fm_scroll = fm_selected - visible_rows + 1;
    }

    if (!fs::fat32::is_mounted()) {
        draw_text_clipped(fm_win.x + 12, list_y + 4, max_chars,
                          "No FAT32 disk mounted.", col_yellow, col_panel);
    } else if (fm_count == 0) {
        draw_text_clipped(fm_win.x + 12, list_y + 4, max_chars,
                          "(Empty directory)", col_muted, col_panel);
    } else {
        for (size_t i = 0; i < visible_rows && fm_scroll + i < fm_count; ++i) {
            const size_t idx = fm_scroll + i;
            const auto& item = fm_entries[idx];
            const bool selected = (idx == fm_selected);
            const uint32_t ry = list_y + static_cast<uint32_t>(i) * row_h;
            const uint32_t bg = selected ? col_select_bg : col_panel;
            fill_rect(fm_win.x + 6, ry, fm_win.w - 12, row_h - 1, bg);

            uint32_t x = fm_win.x + 10;
            draw_text_clipped(x, ry + 3, 2, selected ? ">" : " ", col_accent, bg);
            x += 16;

            const char* badge = item.is_directory ? "[DIR ]"
                : (name_ends_with_elf(item.name) ? "[ELF ]" : "[FILE]");
            const uint32_t badge_col = item.is_directory ? col_blue
                : (name_ends_with_elf(item.name) ? col_green : col_muted);
            draw_text_clipped(x, ry + 3, 6, badge, badge_col, bg);
            x += 56;

            char label[20]{};
            p = append_str(label, 0, sizeof(label), item.name);
            if (item.is_directory) {
                (void)append_str(label, p, sizeof(label), "/");
            }
            draw_text_clipped(x, ry + 3, 14, label, col_text, bg);

            char meta[32]{};
            if (item.is_directory) {
                p = append_str(meta, 0, sizeof(meta), "clust=");
                (void)append_uint(meta, p, sizeof(meta), item.first_cluster);
            } else {
                p = append_uint(meta, 0, sizeof(meta), item.file_size);
                (void)append_str(meta, p, sizeof(meta), " B");
            }
            const uint32_t meta_x = fm_win.x + fm_win.w - 104;
            if (meta_x > x + 96) {
                draw_text_clipped(meta_x, ry + 3, 12, meta, col_muted, bg);
            }
        }
    }

    // 绘制底部状态/输入条。
    fill_rect(fm_win.x + 2, footer_y - 1, fm_win.w - 4, 1, col_border);
    const bool prompting = (fm_mode == FmMode::new_file || fm_mode == FmMode::new_dir
                            || fm_mode == FmMode::confirm_delete);
    const uint32_t fbg = prompting ? col_input_bg : col_header;
    fill_rect(fm_win.x + 2, footer_y, fm_win.w - 4, footer_h, fbg);

    char bar[128]{};
    if (fm_mode == FmMode::new_file) {
        p = append_str(bar, 0, sizeof(bar), "New file (8.3): ");
        p = append_str(bar, p, sizeof(bar), fm_input);
        (void)append_str(bar, p, sizeof(bar), "_");
        draw_text_clipped(fm_win.x + 10, footer_y + 6, max_chars, bar, col_accent, fbg);
    } else if (fm_mode == FmMode::new_dir) {
        p = append_str(bar, 0, sizeof(bar), "New dir (8.3): ");
        p = append_str(bar, p, sizeof(bar), fm_input);
        (void)append_str(bar, p, sizeof(bar), "_");
        draw_text_clipped(fm_win.x + 10, footer_y + 6, max_chars, bar, col_accent, fbg);
    } else if (fm_mode == FmMode::confirm_delete && fm_selected < fm_count) {
        p = append_str(bar, 0, sizeof(bar), "Delete ");
        p = append_str(bar, p, sizeof(bar), fm_entries[fm_selected].name);
        (void)append_str(bar, p, sizeof(bar), "? Press [Y]es or [N]o");
        draw_text_clipped(fm_win.x + 10, footer_y + 6, max_chars, bar, col_red, fbg);
    } else {
        draw_text_clipped(fm_win.x + 10, footer_y + 6, max_chars, fm_status, col_muted, fbg);
    }

    draw_preview_panel();
}

void draw_terminal_chrome() {
    char title[80]{};
    size_t p = append_str(title, 0, sizeof(title), "Terminal - ");
    (void)append_str(title, p, sizeof(title), fm_cwd);
    draw_window_frame(term_win, title, true, active_focus == Focus::shell, col_shell_accent);
    render_cell(cur_row, cur_col, true);
}

void reload_entries_and_select(const char* select_name = nullptr) {
    fm_count = 0;
    if (fs::fat32::is_mounted()) {
        (void)fs::fat32::list_entries(fm_cwd, fm_entries, max_fm_entries, fm_count);
    }
    if (select_name != nullptr) {
        for (size_t i = 0; i < fm_count; ++i) {
            const char* a = fm_entries[i].name;
            const char* b = select_name;
            bool match = true;
            while (*a != '\0' || *b != '\0') {
                auto up = [](char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; };
                if (up(*a++) != up(*b++)) {
                    match = false;
                    break;
                }
            }
            if (match) {
                fm_selected = i;
                break;
            }
        }
    }
    if (fm_selected >= fm_count) {
        fm_selected = fm_count > 0 ? (fm_count - 1) : 0;
    }
    draw_file_manager();
}

}

bool init(const boot::FramebufferInfo& info) {
    if (info.address == nullptr || info.bpp != 32 || info.width < 640 || info.height < 480) {
        return false;
    }
    fb = info;
    active = true;
    active_focus = Focus::shell;
    fm_mode = FmMode::browse;
    fm_input_len = 0;
    fm_input[0] = '\0';

    fill_rect(0, 0, static_cast<uint32_t>(fb.width), static_cast<uint32_t>(fb.height), col_bg);
    fill_rect(0, 0, static_cast<uint32_t>(fb.width), top_bar_h, col_header);
    fill_rect(0, top_bar_h, static_cast<uint32_t>(fb.width), 2, col_accent);

    const uint32_t content_y = top_bar_h + 2 + margin;
    const uint32_t content_h = static_cast<uint32_t>(fb.height) - content_y - margin;
    const uint32_t left_w = (fb.width * 43) / 100;

    const uint32_t fm_h = (content_h * 56) / 100;
    fm_win = {margin, content_y, left_w, fm_h};
    preview_win = {margin, content_y + fm_h + margin, left_w, content_h - fm_h - margin};

    const uint32_t term_x = margin + left_w + margin;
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

    terminal_clear();
    draw_terminal_chrome();
    reload_entries_and_select();
    refresh_status();
    return true;
}

bool is_active() {
    return active;
}

Focus current_focus() {
    return active_focus;
}

void set_focus(Focus target) {
    if (!active) {
        return;
    }
    active_focus = target;
    if (target == Focus::shell) {
        fm_mode = FmMode::browse;
    }
    draw_file_manager();
    draw_terminal_chrome();
    refresh_status();
}

void toggle_focus() {
    set_focus(active_focus == Focus::shell ? Focus::files : Focus::shell);
}

void handle_file_manager_key(char key) {
    if (!active) {
        return;
    }

    // 1. 新建文件 / 新建目录 / 文本编辑输入态。
    if (fm_mode == FmMode::new_file || fm_mode == FmMode::new_dir || fm_mode == FmMode::edit_file) {
        if (key == '\x1b') {
            fm_mode = FmMode::browse;
            fm_input_len = 0;
            fm_input[0] = '\0';
            set_status_msg("Canceled.");
            draw_file_manager();
            return;
        }
        if (key == '\b' || key == 0x7f) {
            if (fm_input_len > 0) {
                fm_input[--fm_input_len] = '\0';
                draw_file_manager();
            }
            return;
        }
        if (key == '\n' || key == '\r') {
            fm_input[fm_input_len] = '\0';
            const FmMode mode = fm_mode;
            fm_mode = FmMode::browse;
            if (mode == FmMode::edit_file) {
                if (fm_selected < fm_count) {
                    char target[128]{};
                    build_child_path(fm_entries[fm_selected].name, target);
                    char payload[max_input_len + 2]{};
                    size_t p = append_str(payload, 0, sizeof(payload), fm_input);
                    if (p > 0 && payload[p - 1] != '\n') {
                        payload[p++] = '\n';
                    }
                    if (fs::fat32::write_file(target, payload, p)) {
                        set_status_msg("Saved: ", target);
                    } else {
                        set_status_msg("Save failed: ", target);
                    }
                    reload_entries_and_select(fm_entries[fm_selected].name);
                }
            } else if (fm_input_len > 0) {
                char target[128]{};
                build_child_path(fm_input, target);
                const bool ok = (mode == FmMode::new_file)
                    ? fs::fat32::create_file(target)
                    : fs::fat32::create_directory(target);
                if (ok) {
                    set_status_msg(mode == FmMode::new_file ? "Created file: " : "Created dir: ", target);
                    reload_entries_and_select(fm_input);
                } else {
                    set_status_msg("Create failed (use 8.3 name): ", fm_input);
                    draw_file_manager();
                }
            } else {
                draw_file_manager();
            }
            fm_input_len = 0;
            fm_input[0] = '\0';
            refresh_status();
            return;
        }
        if (static_cast<uint8_t>(key) >= 0x20 && static_cast<uint8_t>(key) <= 0x7e
            && fm_input_len + 1 < max_input_len) {
            if ((fm_mode == FmMode::new_file || fm_mode == FmMode::new_dir) && key == ' ') {
                return;
            }
            fm_input[fm_input_len++] = key;
            fm_input[fm_input_len] = '\0';
            draw_file_manager();
        }
        return;
    }

    // 2. 删除确认态。
    if (fm_mode == FmMode::confirm_delete) {
        if ((key == 'y' || key == 'Y') && fm_selected < fm_count) {
            char target[128]{};
            build_child_path(fm_entries[fm_selected].name, target);
            fm_mode = FmMode::browse;
            if (fs::fat32::remove(target)) {
                set_status_msg("Deleted: ", target);
            } else {
                set_status_msg("Delete failed (dir not empty?): ", target);
            }
            reload_entries_and_select();
            refresh_status();
            return;
        }
        if (key == 'n' || key == 'N' || key == '\x1b') {
            fm_mode = FmMode::browse;
            set_status_msg("Delete canceled.");
            draw_file_manager();
        }
        return;
    }

    // 3. 浏览态（方向键选择、Enter 打开/执行、Backspace 上级、N/M/E/D 操作）。
    if (key == drivers::keyboard::key_up || key == 'k') {
        if (fm_selected > 0) {
            --fm_selected;
            draw_file_manager();
        }
        return;
    }
    if (key == drivers::keyboard::key_down || key == 'j') {
        if (fm_selected + 1 < fm_count) {
            ++fm_selected;
            draw_file_manager();
        }
        return;
    }
    if (key == '\b' || key == 0x7f) {
        if (kernel::shell::change_dir("..")) {
            set_status_msg("Opened: ", fm_cwd);
            draw_file_manager();
        }
        return;
    }
    if (key == 'n' || key == 'N') {
        fm_mode = FmMode::new_file;
        fm_input_len = 0;
        fm_input[0] = '\0';
        draw_file_manager();
        return;
    }
    if (key == 'm' || key == 'M') {
        fm_mode = FmMode::new_dir;
        fm_input_len = 0;
        fm_input[0] = '\0';
        draw_file_manager();
        return;
    }
    if ((key == 'd' || key == 'D' || key == drivers::keyboard::key_delete) && fm_selected < fm_count) {
        fm_mode = FmMode::confirm_delete;
        draw_file_manager();
        return;
    }
    if ((key == 'e' || key == 'E') && fm_selected < fm_count) {
        const auto& item = fm_entries[fm_selected];
        if (item.is_directory || name_ends_with_elf(item.name)) {
            set_status_msg("Only text files can be edited.");
            draw_file_manager();
            return;
        }
        char target[128]{};
        build_child_path(item.name, target);
        fm_input_len = 0;
        fm_input[0] = '\0';
        char existing[max_input_len]{};
        size_t got = 0;
        if (fs::read_file(target, 0, existing, max_input_len - 1, got)) {
            for (size_t i = 0; i < got && fm_input_len + 1 < max_input_len; ++i) {
                if (existing[i] == '\n' || existing[i] == '\r') {
                    break;
                }
                if (static_cast<uint8_t>(existing[i]) >= 0x20
                    && static_cast<uint8_t>(existing[i]) <= 0x7e) {
                    fm_input[fm_input_len++] = existing[i];
                }
            }
            fm_input[fm_input_len] = '\0';
        }
        fm_mode = FmMode::edit_file;
        draw_file_manager();
        return;
    }
    if ((key == '\n' || key == '\r') && fm_selected < fm_count) {
        const auto& item = fm_entries[fm_selected];
        char target[128]{};
        build_child_path(item.name, target);
        if (item.is_directory) {
            if (kernel::shell::change_dir(target)) {
                set_status_msg("Entered dir: ", target);
                draw_file_manager();
            }
        } else if (name_ends_with_elf(item.name)) {
            set_status_msg("Executed ELF: ", target);
            draw_file_manager();
            kprintf("\n[GUI] exec %s\n", target);
            kernel::shell::run_elf(target);
            kprintf("simpleos:%s$ ", kernel::shell::current_dir());
            refresh_status();
        } else {
            set_status_msg("Opened: ", target);
            draw_file_manager();
        }
    }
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
    if (cwd != nullptr) {
        (void)append_str(fm_cwd, 0, sizeof(fm_cwd), cwd);
    } else {
        fm_cwd[0] = '/';
        fm_cwd[1] = '\0';
    }
    fm_selected = 0;
    fm_scroll = 0;
    if (!active) {
        return;
    }
    draw_terminal_chrome();
    reload_entries_and_select();
}

void refresh_files() {
    if (!active) {
        return;
    }
    reload_entries_and_select();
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
    const uint64_t ticks = drivers::pit::ticks();
    const uint32_t freq = drivers::pit::frequency_hz();
    const uint64_t uptime_s = freq > 0 ? (ticks / freq) : 0;
    const uint64_t used_kib = mem.used_frames * 4;
    const uint64_t total_kib = mem.total_frames * 4;

    fill_rect(0, 0, static_cast<uint32_t>(fb.width), top_bar_h, col_header);
    draw_text_clipped(14, 10, 24, "SimpleOS Desktop", col_accent, col_header);

    // 顶部焦点指示胶囊：清晰提示当前键盘焦点属于文件管理器还是 Shell。
    const uint32_t pill_x = 166;
    const bool in_files = (active_focus == Focus::files);
    const uint32_t pill_bg = in_files ? col_accent : col_shell_accent;
    fill_rect(pill_x, 6, 116, 20, pill_bg);
    draw_text_clipped(pill_x + 8, 10, 14, in_files ? "Focus: FILES" : "Focus: SHELL", col_bg, pill_bg);
    draw_text_clipped(pill_x + 126, 10, 16, "[Tab: Switch]", col_muted, col_header);

    char bar[96]{};
    size_t p = append_str(bar, 0, sizeof(bar), "FAT32:");
    p = append_str(bar, p, sizeof(bar), fs::fat32::is_mounted() ? fs::fat32::volume_info().volume_label : "none");
    p = append_str(bar, p, sizeof(bar), "  Mem:");
    p = append_uint(bar, p, sizeof(bar), used_kib / 1024);
    p = append_str(bar, p, sizeof(bar), "/");
    p = append_uint(bar, p, sizeof(bar), total_kib / 1024);
    p = append_str(bar, p, sizeof(bar), "MiB  Up:");
    p = append_uint(bar, p, sizeof(bar), uptime_s);
    p = append_str(bar, p, sizeof(bar), "s");
    const uint32_t bar_w = static_cast<uint32_t>(p) * cell_w;
    if (fb.width > bar_w + 16) {
        draw_text_clipped(static_cast<uint32_t>(fb.width) - bar_w - 14, 10, 64, bar, col_text, col_header);
    }
}

}
