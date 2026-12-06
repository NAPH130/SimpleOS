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
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

namespace gui::desktop {
namespace {

// 白色浅色主题配色（高对比度、浏览器标签风）。
constexpr uint32_t col_bg = 0xffffffu;
constexpr uint32_t col_panel = 0xf8fafcu;
constexpr uint32_t col_header = 0xf1f5f9u;
constexpr uint32_t col_tab_bar = 0xe2e8f0u;
constexpr uint32_t col_tab_inactive = 0xedf2f7u;
constexpr uint32_t col_toolbar = 0xeff6ffu;
constexpr uint32_t col_select_bg = 0xe0f2feu;
constexpr uint32_t col_border = 0xcbd5e1u;
constexpr uint32_t col_accent = 0x0284c7u;
constexpr uint32_t col_shell_accent = 0x15803du;
constexpr uint32_t col_debug_accent = 0x6d28d9u;
constexpr uint32_t col_debug_toolbar = 0xf5f3ffu;
constexpr uint32_t col_text = 0x0f172au;
constexpr uint32_t col_muted = 0x475569u;
constexpr uint32_t col_term_bg = 0xffffffu;
constexpr uint32_t col_red = 0xdc2626u;
constexpr uint32_t col_green = 0x15803du;
constexpr uint32_t col_yellow = 0xb45309u;
constexpr uint32_t col_blue = 0x1d4ed8u;
constexpr uint32_t col_input_bg = 0xfffbebu;
constexpr uint32_t col_btn_bg = 0xffffffu;
constexpr uint32_t col_btn_border = 0x94a3b8u;
constexpr uint32_t col_chart_grid = 0xe2e8f0u;
constexpr uint32_t col_chart_cpu_fill = 0xdbeafeu;
constexpr uint32_t col_chart_mem_fill = 0xdcfce7u;
constexpr uint32_t col_cursor_outline = 0x0f172au;
constexpr uint32_t col_cursor_fill = 0xffffffu;

constexpr uint32_t cell_w = 8;
constexpr uint32_t cell_h = 12;
constexpr uint32_t top_bar_h = 32;
constexpr uint32_t margin = 12;
constexpr uint32_t card_header_h = 26;
constexpr uint32_t tab_bar_h = 30;
constexpr uint32_t cursor_w = 12;
constexpr uint32_t cursor_h = 16;
constexpr uint64_t double_click_ticks = 45; // 100 Hz 下 450 ms 内双击同一行即打开。
constexpr size_t max_term_cols = 128;
constexpr size_t max_term_rows = 64;
constexpr size_t max_fm_entries = 64;
constexpr size_t max_input_len = 160;
constexpr size_t pinned_tabs = 2; // Tab 0 固定为 * Shell，Tab 1 固定为 * Debug，均不可关闭。
constexpr size_t max_tabs = 7;    // 2 个固定标签 + 最多 5 个可关闭文件标签。
constexpr size_t max_debug_lines = 128;
constexpr size_t max_debug_line_len = 112;

// 12x16 经典黑白描边箭头指针：'#' 黑色描边，'.' 白色填充，' ' 透明。
constexpr const char* cursor_sprite[cursor_h] = {
    "#           ",
    "##          ",
    "#.#         ",
    "#..#        ",
    "#...#       ",
    "#....#      ",
    "#.....#     ",
    "#......#    ",
    "#.......#   ",
    "#........#  ",
    "#.....##### ",
    "#..#..#     ",
    "#.# #..#    ",
    "##  #..#    ",
    "#    #..#   ",
    "     ###    ",
};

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

struct OpenTab {
    bool is_shell = false;
    bool is_debug = false;
    bool is_elf = false;
    char title[20]{};
    char path[128]{};
};

enum class FmMode {
    browse,
    new_file,
    new_dir,
    confirm_delete,
};

bool active = false;
boot::FramebufferInfo fb{};
Focus active_focus = Focus::shell;

Rect fm_win{};
Rect right_win{};
Rect mon_win{};
Rect tab_content{};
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

// 左侧文件管理器状态。
char fm_cwd[128] = "/";
fs::fat32::EntryInfo fm_entries[max_fm_entries]{};
size_t fm_count = 0;
size_t fm_selected = 0;
size_t fm_scroll = 0;
FmMode fm_mode = FmMode::browse;
char fm_input[max_input_len]{};
size_t fm_input_len = 0;
char fm_status[96] = "Enter:Open  N:File  M:Dir  D:Del";

// 右侧仿浏览器标签页状态（tabs[0] = * Shell，tabs[1] = * Debug，均永久固定不可关闭）。
OpenTab tabs[max_tabs]{};
size_t num_tabs = pinned_tabs;
size_t current_tab = 0;
bool tab_editing = false;
char edit_buf[max_input_len]{};
size_t edit_len = 0;
char tab_status[96] = "";

// 固定 * Debug 控制台标签页的环形日志缓冲区（零堆分配，不写入 COM1 串口）。
struct DebugEntry {
    uint64_t tick = 0;
    char text[max_debug_line_len]{};
};
DebugEntry debug_ring[max_debug_lines]{};
size_t debug_head = 0;
size_t debug_count = 0;
uint64_t debug_total_events = 0;
Rect debug_btn_clear{};

bool is_pinned_tab(size_t index) {
    return index < pinned_tabs;
}

Focus focus_for_tab(size_t index) {
    if (index == 0) return Focus::shell;
    if (index == 1) return Focus::debug_tab;
    return Focus::file_tab;
}

// 软件鼠标光标（背景像素保存/恢复，无闪烁拖影）与可点击控件命中区域。
bool cursor_enabled = false;
bool cursor_visible = false;
int32_t cur_mouse_x = 0;
int32_t cur_mouse_y = 0;
int cursor_hide_depth = 0;
uint32_t cursor_saved[cursor_h][cursor_w]{};

size_t last_click_row = max_fm_entries;
uint64_t last_click_tick = 0;

Rect focus_pill_rect{};
Rect fm_btn_open{};
Rect fm_btn_up{};
Rect fm_btn_new_file{};
Rect fm_btn_new_dir{};
Rect fm_btn_delete{};
Rect fm_btn_confirm_yes{};
Rect fm_btn_confirm_no{};
uint32_t fm_list_y = 0;
uint32_t fm_list_row_h = 20;
size_t fm_visible_rows = 0;

Rect tab_rects[max_tabs]{};
Rect tab_close_rects[max_tabs]{};
Rect tab_btn_edit{};
Rect tab_btn_save{};
Rect tab_btn_cancel{};
Rect tab_btn_run{};
Rect tab_btn_close{};

// 右侧常驻任务管理器（系统状态曲线 + 进程状态表 + 快捷演示按钮，全部静态零堆分配）。
constexpr size_t mon_history_len = 32;
constexpr size_t max_task_records = 16;

struct TaskRecord {
    uint32_t pid = 0;
    char name[16]{};
    uintptr_t cr3 = 0;
    uint64_t ticks = 0;
    uint64_t scheds = 0;
    uint32_t demotes = 0;
    int exit_status = 0;
    bool running = false;
};

TaskRecord task_records[max_task_records]{};
size_t task_record_count = 0;
uint8_t cpu_hist[mon_history_len]{};
uint64_t mem_hist_frames[mon_history_len]{};
size_t hist_head = 0;
uint64_t mon_total_switches = 0;
uint64_t mon_total_preemptions = 0;
uint64_t mon_total_boosts = 0;
uint64_t mon_peak_frames = 0;
uint8_t mon_last_cpu_pct = 4;
uint32_t mon_running_users = 0;
uint64_t mon_last_live_tick = 0;

Rect mon_btn_refresh{};
Rect mon_btn_clear{};

uint32_t pack_rgb(uint32_t rgb) {
    const uint32_t r = (rgb >> 16) & 0xffu;
    const uint32_t g = (rgb >> 8) & 0xffu;
    const uint32_t b = rgb & 0xffu;
    return (r << fb.red_shift) | (g << fb.green_shift) | (b << fb.blue_shift);
}

uint32_t get_pixel(uint32_t x, uint32_t y) {
    if (x >= fb.width || y >= fb.height) {
        return 0;
    }
    const auto* row = reinterpret_cast<const uint32_t*>(
        static_cast<const uint8_t*>(fb.address) + y * fb.pitch);
    return row[x];
}

void put_pixel(uint32_t x, uint32_t y, uint32_t packed) {
    if (x >= fb.width || y >= fb.height) {
        return;
    }
    auto* row = reinterpret_cast<uint32_t*>(
        static_cast<uint8_t*>(fb.address) + y * fb.pitch);
    row[x] = packed;
}

int32_t clamp_mouse_x(int32_t x) {
    if (x < 0) return 0;
    if (fb.width == 0) return 0;
    const int32_t limit = static_cast<int32_t>(fb.width - 1);
    return x > limit ? limit : x;
}

int32_t clamp_mouse_y(int32_t y) {
    if (y < 0) return 0;
    if (fb.height == 0) return 0;
    const int32_t limit = static_cast<int32_t>(fb.height - 1);
    return y > limit ? limit : y;
}

void draw_cursor_raw() {
    if (!active || !cursor_enabled || cursor_visible) {
        return;
    }
    const uint32_t outline = pack_rgb(col_cursor_outline);
    const uint32_t fill = pack_rgb(col_cursor_fill);
    for (uint32_t r = 0; r < cursor_h; ++r) {
        const int32_t py = cur_mouse_y + static_cast<int32_t>(r);
        if (py < 0 || static_cast<uint32_t>(py) >= fb.height) {
            continue;
        }
        for (uint32_t c = 0; c < cursor_w; ++c) {
            const char mask = cursor_sprite[r][c];
            if (mask == ' ') {
                continue;
            }
            const int32_t px = cur_mouse_x + static_cast<int32_t>(c);
            if (px < 0 || static_cast<uint32_t>(px) >= fb.width) {
                continue;
            }
            const uint32_t ux = static_cast<uint32_t>(px);
            const uint32_t uy = static_cast<uint32_t>(py);
            cursor_saved[r][c] = get_pixel(ux, uy);
            put_pixel(ux, uy, mask == '#' ? outline : fill);
        }
    }
    cursor_visible = true;
}

void erase_cursor_raw() {
    if (!active || !cursor_visible) {
        return;
    }
    for (uint32_t r = 0; r < cursor_h; ++r) {
        const int32_t py = cur_mouse_y + static_cast<int32_t>(r);
        if (py < 0 || static_cast<uint32_t>(py) >= fb.height) {
            continue;
        }
        for (uint32_t c = 0; c < cursor_w; ++c) {
            if (cursor_sprite[r][c] == ' ') {
                continue;
            }
            const int32_t px = cur_mouse_x + static_cast<int32_t>(c);
            if (px < 0 || static_cast<uint32_t>(px) >= fb.width) {
                continue;
            }
            put_pixel(static_cast<uint32_t>(px), static_cast<uint32_t>(py), cursor_saved[r][c]);
        }
    }
    cursor_visible = false;
}

// 嵌套安全的光标隐藏守卫：绘制任何界面区域前恢复底层像素，绘制完毕再重画指针，避免光标残影。
struct CursorHideGuard {
    CursorHideGuard() {
        if (cursor_hide_depth == 0) {
            erase_cursor_raw();
        }
        ++cursor_hide_depth;
    }
    ~CursorHideGuard() {
        --cursor_hide_depth;
        if (cursor_hide_depth == 0 && cursor_enabled) {
            draw_cursor_raw();
        }
    }
};

bool rect_contains(const Rect& r, int32_t x, int32_t y) {
    return r.w > 0 && r.h > 0
        && x >= static_cast<int32_t>(r.x) && x < static_cast<int32_t>(r.x + r.w)
        && y >= static_cast<int32_t>(r.y) && y < static_cast<int32_t>(r.y + r.h);
}

bool rect_center(const Rect& r, int32_t& x, int32_t& y) {
    if (r.w == 0 || r.h == 0) {
        return false;
    }
    x = static_cast<int32_t>(r.x + r.w / 2);
    y = static_cast<int32_t>(r.y + r.h / 2);
    return true;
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

void draw_button(const Rect& r, const char* label, uint32_t fg, uint32_t bg, uint32_t border_col) {
    if (r.w < 4 || r.h < 4) {
        return;
    }
    fill_rect(r.x, r.y, r.w, r.h, bg);
    draw_border(r, border_col, 1);
    size_t len = 0;
    while (label != nullptr && label[len] != '\0') {
        ++len;
    }
    const uint32_t max_chars = (r.w > 4) ? ((r.w - 4) / cell_w) : 0;
    const uint32_t show = (len > max_chars) ? max_chars : static_cast<uint32_t>(len);
    const uint32_t text_w = show * cell_w;
    const uint32_t tx = r.x + (r.w > text_w ? (r.w - text_w) / 2 : 2);
    const uint32_t ty = r.y + (r.h > cell_h ? (r.h - cell_h) / 2 : 1);
    draw_text_clipped(tx, ty, show, label, fg, bg);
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

size_t append_hex(char* dst, size_t pos, size_t cap, uint64_t val) {
    static constexpr char hex[] = "0123456789abcdef";
    char tmp[16]{};
    size_t len = 0;
    do {
        tmp[len++] = hex[val & 0xfu];
        val >>= 4;
    } while (val != 0);
    pos = append_str(dst, pos, cap, "0x");
    while (len > 0 && pos + 1 < cap) {
        dst[pos++] = tmp[--len];
    }
    dst[pos] = '\0';
    return pos;
}

char to_upper(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

bool str_eq_ci(const char* a, const char* b) {
    while (*a != '\0' || *b != '\0') {
        if (to_upper(*a++) != to_upper(*b++)) {
            return false;
        }
    }
    return true;
}

bool name_ends_with_elf(const char* name) {
    size_t len = 0;
    while (name[len] != '\0') {
        ++len;
    }
    if (len < 4) {
        return false;
    }
    return name[len - 4] == '.' && to_upper(name[len - 3]) == 'E'
        && to_upper(name[len - 2]) == 'L' && to_upper(name[len - 1]) == 'F';
}

void set_fm_status(const char* a, const char* b = nullptr) {
    size_t p = append_str(fm_status, 0, sizeof(fm_status), a);
    if (b != nullptr) {
        (void)append_str(fm_status, p, sizeof(fm_status), b);
    }
}

void set_tab_status(const char* a, const char* b = nullptr) {
    size_t p = append_str(tab_status, 0, sizeof(tab_status), a);
    if (b != nullptr) {
        (void)append_str(tab_status, p, sizeof(tab_status), b);
    }
}

void build_child_path(const char* child_name, char (&out)[128]) {
    size_t p = append_str(out, 0, sizeof(out), fm_cwd);
    if (p == 0 || out[p - 1] != '/') {
        p = append_str(out, p, sizeof(out), "/");
    }
    (void)append_str(out, p, sizeof(out), child_name);
}

void render_cell(size_t row, size_t col, bool cursor) {
    if (!active || current_tab != 0) {
        return;
    }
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
    if (!active || current_tab != 0) {
        return;
    }
    CursorHideGuard guard;
    debug_btn_clear = {};
    tab_btn_edit = {};
    tab_btn_save = {};
    tab_btn_cancel = {};
    tab_btn_run = {};
    tab_btn_close = {};
    fill_rect(tab_content.x, tab_content.y, tab_content.w, tab_content.h, col_term_bg);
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

// 绘制右侧仿浏览器顶部标签栏：Tab 0 (* Shell) 与 Tab 1 (* Debug) 永久固定不可关闭，其余为已打开文件标签（带可点击 x 关闭按钮）。
void draw_browser_tab_bar() {
    if (!active) {
        return;
    }
    CursorHideGuard guard;
    const bool right_focused = (active_focus != Focus::files);
    uint32_t active_accent = col_accent;
    if (current_tab == 0) {
        active_accent = col_shell_accent;
    } else if (current_tab == 1) {
        active_accent = col_debug_accent;
    }
    const uint32_t frame_col = right_focused ? active_accent : col_border;

    fill_rect(right_win.x, right_win.y, right_win.w, tab_bar_h, col_tab_bar);
    fill_rect(right_win.x, right_win.y + tab_bar_h - 1, right_win.w, 1, col_border);

    for (size_t i = 0; i < max_tabs; ++i) {
        tab_rects[i] = {};
        tab_close_rects[i] = {};
    }

    uint32_t tx = right_win.x + 6;
    const uint32_t avail_w = right_win.w > 12 ? (right_win.w - 12) : 0;
    const uint32_t tab_w = (num_tabs > 0 && avail_w / num_tabs < 138)
        ? static_cast<uint32_t>(avail_w / num_tabs) : 138;

    for (size_t i = 0; i < num_tabs; ++i) {
        const bool is_active = (i == current_tab);
        const uint32_t ty = is_active ? (right_win.y + 3) : (right_win.y + 6);
        const uint32_t th = is_active ? (tab_bar_h - 3) : (tab_bar_h - 6);
        const uint32_t tbg = is_active ? col_bg : col_tab_inactive;
        tab_rects[i] = {tx, ty, tab_w > 4 ? (tab_w - 4) : tab_w, th};

        fill_rect(tx, ty, tab_w - 4, th, tbg);
        fill_rect(tx, ty, tab_w - 4, 1, col_border);
        fill_rect(tx, ty, 1, th, col_border);
        fill_rect(tx + tab_w - 5, ty, 1, th, col_border);

        if (is_active) {
            uint32_t bar_col = col_accent;
            if (tabs[i].is_shell) bar_col = col_shell_accent;
            else if (tabs[i].is_debug) bar_col = col_debug_accent;
            // 活动标签顶部高亮色条，底部与白色内容区无缝连通。
            fill_rect(tx + 1, ty, tab_w - 6, 3, bar_col);
            fill_rect(tx + 1, right_win.y + tab_bar_h - 1, tab_w - 6, 1, col_bg);
        }

        char label[20]{};
        if (tabs[i].is_shell) {
            (void)append_str(label, 0, sizeof(label), "* Shell");
        } else if (tabs[i].is_debug) {
            (void)append_str(label, 0, sizeof(label), "* Debug");
        } else {
            (void)append_str(label, 0, sizeof(label), tabs[i].title);
        }
        const bool pinned = is_pinned_tab(i);
        const uint32_t pad_right = pinned ? 14u : 30u;
        const uint32_t text_max = (tab_w > pad_right) ? ((tab_w - pad_right) / cell_w) : 1;
        draw_text_clipped(tx + 8, ty + (is_active ? 8 : 6), text_max, label,
                          is_active ? col_text : col_muted, tbg);

        if (!pinned && tab_w >= 36) {
            const uint32_t cx = tx + tab_w - 22;
            const uint32_t cy = ty + (is_active ? 5 : 4);
            const uint32_t ch = th > 9 ? (th - 9) : th;
            tab_close_rects[i] = {cx, cy, 16, ch};
            draw_glyph(cx + 4, ty + (is_active ? 8 : 6), 'x',
                       is_active ? col_red : col_muted, tbg);
        }
        tx += tab_w;
    }

    draw_border(right_win, frame_col, right_focused ? 2 : 1);
}

void draw_debug_tab_body() {
    if (!active || current_tab != 1) {
        return;
    }
    CursorHideGuard guard;
    tab_btn_edit = {};
    tab_btn_save = {};
    tab_btn_cancel = {};
    tab_btn_run = {};
    tab_btn_close = {};

    fill_rect(tab_content.x, tab_content.y, tab_content.w, tab_content.h, col_bg);

    // 顶部 Debug 控制台工具栏 + 可点击 [Clear] 按钮。
    constexpr uint32_t tb_h = 28;
    fill_rect(tab_content.x, tab_content.y, tab_content.w, tb_h, col_debug_toolbar);
    fill_rect(tab_content.x, tab_content.y + tb_h, tab_content.w, 1, col_border);

    const uint32_t btn_w = 58;
    debug_btn_clear = {tab_content.x + tab_content.w - btn_w - 10, tab_content.y + 4, btn_w, 20};
    draw_button(debug_btn_clear, "Clear", col_debug_accent, col_btn_bg, col_debug_accent);

    const uint32_t px = tab_content.x + 12;
    char hdr[96]{};
    size_t p = append_str(hdr, 0, sizeof(hdr), "Debug Console (GUI-only)  |  buffered=");
    p = append_uint(hdr, p, sizeof(hdr), debug_count);
    p = append_str(hdr, p, sizeof(hdr), "  total=");
    p = append_uint(hdr, p, sizeof(hdr), debug_total_events);
    const uint32_t hdr_max = (tab_content.w > btn_w + 34) ? ((tab_content.w - btn_w - 34) / cell_w) : 0;
    draw_text_clipped(px, tab_content.y + 8, hdr_max, hdr, col_debug_accent, col_debug_toolbar);

    const uint32_t footer_h = 24;
    const uint32_t footer_y = tab_content.y + tab_content.h - footer_h;
    const uint32_t list_y = tab_content.y + tb_h + 8;
    const uint32_t line_h = 14;
    const uint32_t avail_h = (footer_y > list_y + 4) ? (footer_y - list_y - 4) : 0;
    const size_t max_rows = avail_h / line_h;
    const uint32_t max_chars = (tab_content.w > 24) ? ((tab_content.w - 24) / cell_w) : 0;

    if (debug_count == 0) {
        draw_text_clipped(px, list_y, max_chars,
                          "(No debug events yet - interact with GUI, FAT32, or Shell to trace.)",
                          col_muted, col_bg);
    } else if (max_rows > 0) {
        const size_t show = (debug_count < max_rows) ? debug_count : max_rows;
        const size_t oldest = (debug_head + max_debug_lines - debug_count) % max_debug_lines;
        const size_t start_offset = debug_count - show;
        for (size_t i = 0; i < show; ++i) {
            const DebugEntry& entry = debug_ring[(oldest + start_offset + i) % max_debug_lines];
            const uint32_t ry = list_y + static_cast<uint32_t>(i) * line_h;

            char prefix[24]{};
            size_t pp = append_str(prefix, 0, sizeof(prefix), "[");
            pp = append_uint(prefix, pp, sizeof(prefix), entry.tick);
            pp = append_str(prefix, pp, sizeof(prefix), "]");
            while (pp < 7) {
                prefix[pp++] = ' ';
            }
            prefix[pp] = '\0';

            uint32_t cx = px;
            draw_text_clipped(cx, ry, pp, prefix, col_muted, col_bg);
            cx += static_cast<uint32_t>(pp) * cell_w;
            draw_text_clipped(cx, ry, 8, "[DEBUG] ", col_blue, col_bg);
            cx += 8 * cell_w;
            const uint32_t used_cols = static_cast<uint32_t>(pp) + 8;
            if (max_chars > used_cols) {
                draw_text_clipped(cx, ry, max_chars - used_cols, entry.text, col_text, col_bg);
            }
        }
    }

    fill_rect(tab_content.x, footer_y - 1, tab_content.w, 1, col_border);
    fill_rect(tab_content.x, footer_y, tab_content.w, footer_h, col_header);
    draw_text_clipped(px, footer_y + 6, max_chars,
                      "Pinned Debug tab (unclosable) | [C] Clear  [</>] Tabs  [Tab] Files",
                      col_muted, col_header);
}

void draw_file_tab_body() {
    if (!active || is_pinned_tab(current_tab) || current_tab >= num_tabs) {
        return;
    }
    CursorHideGuard guard;
    debug_btn_clear = {};
    tab_btn_edit = {};
    tab_btn_save = {};
    tab_btn_cancel = {};
    tab_btn_run = {};
    tab_btn_close = {};

    const OpenTab& tab = tabs[current_tab];
    fill_rect(tab_content.x, tab_content.y, tab_content.w, tab_content.h, col_bg);

    const uint32_t max_chars = (tab_content.w > 24) ? ((tab_content.w - 24) / cell_w) : 0;
    const uint32_t px = tab_content.x + 12;

    // 顶部文件地址栏 + 可点击操作按钮（仿浏览器地址/工具栏）。
    constexpr uint32_t tb_h = 28;
    fill_rect(tab_content.x, tab_content.y, tab_content.w, tb_h, col_toolbar);
    fill_rect(tab_content.x, tab_content.y + tb_h, tab_content.w, 1, col_border);

    const uint32_t btn_y = tab_content.y + 4;
    const uint32_t btn_h = 20;
    uint32_t right_edge = tab_content.x + tab_content.w - 10;

    if (tab_editing) {
        tab_btn_cancel = {right_edge - 64, btn_y, 64, btn_h};
        right_edge -= 70;
        tab_btn_save = {right_edge - 56, btn_y, 56, btn_h};
        right_edge -= 64;
        draw_button(tab_btn_save, "Save", col_bg, col_green, col_green);
        draw_button(tab_btn_cancel, "Cancel", col_text, col_btn_bg, col_btn_border);
    } else if (tab.is_elf) {
        tab_btn_close = {right_edge - 58, btn_y, 58, btn_h};
        right_edge -= 64;
        tab_btn_run = {right_edge - 74, btn_y, 74, btn_h};
        right_edge -= 82;
        draw_button(tab_btn_run, "Run ELF", col_bg, col_green, col_green);
        draw_button(tab_btn_close, "Close", col_red, col_btn_bg, col_btn_border);
    } else {
        tab_btn_close = {right_edge - 58, btn_y, 58, btn_h};
        right_edge -= 64;
        tab_btn_edit = {right_edge - 56, btn_y, 56, btn_h};
        right_edge -= 64;
        draw_button(tab_btn_edit, "Edit", col_bg, col_accent, col_accent);
        draw_button(tab_btn_close, "Close", col_red, col_btn_bg, col_btn_border);
    }

    char addr[128]{};
    size_t p = append_str(addr, 0, sizeof(addr), "File: ");
    p = append_str(addr, p, sizeof(addr), tab.path);
    const uint32_t addr_chars = (right_edge > px + 8) ? ((right_edge - px - 8) / cell_w) : 0;
    draw_text_clipped(px, tab_content.y + 8, addr_chars, addr, col_accent, col_toolbar);
    uint32_t py = tab_content.y + tb_h + 10;

    fs::fat32::EntryInfo info{};
    if (!fs::fat32::lookup(tab.path, info)) {
        draw_text_clipped(px, py, max_chars, "File no longer exists on FAT32.", col_red, col_bg);
        return;
    }

    // FAT32 元数据与簇链摘要条。
    char meta[128]{};
    p = append_str(meta, 0, sizeof(meta), "FAT32: size=");
    p = append_uint(meta, p, sizeof(meta), info.file_size);
    p = append_str(meta, p, sizeof(meta), " B, start_cluster=");
    p = append_uint(meta, p, sizeof(meta), info.first_cluster);
    if (info.first_cluster != 0) {
        uint32_t chain[32]{};
        size_t chain_len = 0;
        if (fs::fat32::read_cluster_chain(info.first_cluster, chain, 32, chain_len)) {
            p = append_str(meta, p, sizeof(meta), ", chain=");
            const size_t show = chain_len < 6 ? chain_len : 6;
            for (size_t i = 0; i < show; ++i) {
                p = append_uint(meta, p, sizeof(meta), chain[i]);
                p = append_str(meta, p, sizeof(meta), "->");
            }
            if (chain_len > show) {
                p = append_str(meta, p, sizeof(meta), "...(");
                p = append_uint(meta, p, sizeof(meta), chain_len);
                (void)append_str(meta, p, sizeof(meta), ")");
            } else {
                (void)append_str(meta, p, sizeof(meta), "EOC");
            }
        }
    }
    draw_text_clipped(px, py, max_chars, meta, col_muted, col_bg);
    py += 18;
    fill_rect(px, py, tab_content.w - 24, 1, col_border);
    py += 10;

    const uint32_t footer_h = 24;
    const uint32_t footer_y = tab_content.y + tab_content.h - footer_h;

    if (tab_editing) {
        draw_text_clipped(px, py, max_chars, "Type new file content below, press Enter to save to FAT32:",
                          col_text, col_bg);
        py += 18;
        const uint32_t box_h = (footer_y > py + 16) ? (footer_y - py - 12) : 32;
        Rect box{px, py, tab_content.w - 24, box_h};
        fill_rect(box.x, box.y, box.w, box.h, col_input_bg);
        draw_border(box, col_accent, 2);
        char display[max_input_len + 2]{};
        p = append_str(display, 0, sizeof(display), edit_buf);
        (void)append_str(display, p, sizeof(display), "_");
        draw_text_clipped(box.x + 8, box.y + 10, max_chars > 3 ? max_chars - 3 : 0,
                          display, col_text, col_input_bg);
    } else if (tab.is_elf) {
        uint8_t hdr[1024]{};
        size_t got = 0;
        loader::ElfInfo elf{};
        if (fs::read_file(tab.path, 0, hdr, sizeof(hdr), got)
            && loader::inspect_elf_header(hdr, got, info.file_size, elf)) {
            draw_text_clipped(px, py, max_chars, "ELF64 Executable Binary (ET_EXEC / x86_64)",
                              col_green, col_bg);
            py += 20;
            char row[112]{};
            p = append_str(row, 0, sizeof(row), "Entry Point      : ");
            (void)append_hex(row, p, sizeof(row), elf.entry);
            draw_text_clipped(px, py, max_chars, row, col_text, col_bg);
            py += 16;
            p = append_str(row, 0, sizeof(row), "Program Headers  : ");
            p = append_uint(row, p, sizeof(row), elf.phnum);
            p = append_str(row, p, sizeof(row), " (PT_LOAD: ");
            p = append_uint(row, p, sizeof(row), elf.load_segment_count);
            (void)append_str(row, p, sizeof(row), ")");
            draw_text_clipped(px, py, max_chars, row, col_text, col_bg);
            py += 20;

            const size_t seg_show = elf.load_segment_count < loader::ElfInfo::max_segments
                ? elf.load_segment_count : loader::ElfInfo::max_segments;
            for (size_t i = 0; i < seg_show && py + 44 < footer_y; ++i) {
                const auto& seg = elf.segments[i];
                char perms[4] = {
                    (seg.flags & 4u) ? 'R' : '-',
                    (seg.flags & 2u) ? 'W' : '-',
                    (seg.flags & 1u) ? 'X' : '-',
                    '\0',
                };
                p = append_str(row, 0, sizeof(row), "  PT_LOAD[");
                p = append_uint(row, p, sizeof(row), i);
                p = append_str(row, p, sizeof(row), "]: vaddr=");
                p = append_hex(row, p, sizeof(row), seg.vaddr);
                p = append_str(row, p, sizeof(row), " off=");
                p = append_hex(row, p, sizeof(row), seg.offset);
                p = append_str(row, p, sizeof(row), " file=");
                p = append_uint(row, p, sizeof(row), seg.filesz);
                p = append_str(row, p, sizeof(row), " mem=");
                p = append_uint(row, p, sizeof(row), seg.memsz);
                p = append_str(row, p, sizeof(row), " ");
                (void)append_str(row, p, sizeof(row), perms);
                draw_text_clipped(px, py, max_chars, row, col_muted, col_bg);
                py += 16;
            }
            py += 10;
            draw_text_clipped(px, py, max_chars,
                              "Click [Run ELF] or press [Enter]/[R] to load into isolated Ring 3 & run.",
                              col_accent, col_bg);
        } else {
            draw_text_clipped(px, py, max_chars, "Invalid ELF64 header.", col_red, col_bg);
        }
    } else {
        char text_buf[2048]{};
        size_t got = 0;
        if (!fs::read_file(tab.path, 0, text_buf, sizeof(text_buf) - 1, got)) {
            draw_text_clipped(px, py, max_chars, "Failed to read file.", col_red, col_bg);
        } else if (got == 0) {
            draw_text_clipped(px, py, max_chars, "(Empty file - press [E] to write text)",
                              col_muted, col_bg);
        } else {
            text_buf[got] = '\0';
            size_t idx = 0;
            while (idx < got && py + cell_h + 4 < footer_y) {
                char line[128]{};
                size_t col = 0;
                while (idx < got && text_buf[idx] != '\n' && col + 1 < sizeof(line)
                       && col < max_chars) {
                    const char ch = text_buf[idx++];
                    if (ch != '\r') {
                        line[col++] = (static_cast<uint8_t>(ch) >= 0x20
                                       && static_cast<uint8_t>(ch) <= 0x7e) ? ch : '.';
                    }
                }
                if (idx < got && text_buf[idx] == '\n') {
                    ++idx;
                }
                line[col] = '\0';
                draw_text_clipped(px, py, max_chars, line, col_text, col_bg);
                py += 14;
            }
        }
    }

    // 底部标签状态栏。
    fill_rect(tab_content.x, footer_y - 1, tab_content.w, 1, col_border);
    fill_rect(tab_content.x, footer_y, tab_content.w, footer_h, col_header);
    draw_text_clipped(px, footer_y + 6, max_chars,
                      tab_status[0] != '\0' ? tab_status : "Tip: Left/Right switches tabs, Shell tab is pinned.",
                      col_muted, col_header);
}

void draw_right_workspace() {
    if (!active) {
        return;
    }
    CursorHideGuard guard;
    draw_browser_tab_bar();
    if (current_tab == 0) {
        redraw_terminal_all();
    } else if (current_tab == 1) {
        draw_debug_tab_body();
    } else {
        draw_file_tab_body();
    }
}

void draw_line_clipped(const Rect& clip, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t rgb) {
    const uint32_t packed = pack_rgb(rgb);
    int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 >= y0) ? (y1 - y0) : (y0 - y1);
    const int32_t sx = (x0 < x1) ? 1 : -1;
    const int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx - dy;

    const int32_t min_x = static_cast<int32_t>(clip.x);
    const int32_t min_y = static_cast<int32_t>(clip.y);
    const int32_t max_x = static_cast<int32_t>(clip.x + clip.w);
    const int32_t max_y = static_cast<int32_t>(clip.y + clip.h);

    for (int step = 0; step < 512; ++step) {
        if (x0 >= min_x && x0 < max_x && y0 >= min_y && y0 < max_y) {
            put_pixel(static_cast<uint32_t>(x0), static_cast<uint32_t>(y0), packed);
            if (y0 + 1 < max_y) {
                put_pixel(static_cast<uint32_t>(x0), static_cast<uint32_t>(y0 + 1), packed);
            }
        }
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int32_t e2 = err * 2;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void draw_sparkline(const Rect& box, const uint8_t (&samples)[mon_history_len],
                    uint32_t line_col, uint32_t fill_col) {
    if (box.w < 12 || box.h < 12) {
        return;
    }
    fill_rect(box.x, box.y, box.w, box.h, col_bg);
    // Windows 任务管理器风格浅灰网格线。
    for (uint32_t gy = 1; gy < 4; ++gy) {
        const uint32_t y = box.y + (box.h * gy) / 4;
        fill_rect(box.x + 1, y, box.w - 2, 1, col_chart_grid);
    }
    for (uint32_t gx = 1; gx < 6; ++gx) {
        const uint32_t x = box.x + (box.w * gx) / 6;
        fill_rect(x, box.y + 1, 1, box.h - 2, col_chart_grid);
    }

    const uint32_t inner_w = box.w - 4;
    const uint32_t inner_h = box.h - 4;
    int32_t prev_x = 0;
    int32_t prev_y = 0;
    for (size_t i = 0; i < mon_history_len; ++i) {
        const size_t idx = (hist_head + i) % mon_history_len;
        const uint32_t val = samples[idx] > 100 ? 100u : static_cast<uint32_t>(samples[idx]);
        const int32_t px = static_cast<int32_t>(box.x + 2 + (inner_w * i) / (mon_history_len - 1));
        const int32_t py = static_cast<int32_t>(box.y + box.h - 2 - (inner_h * val) / 100);
        if (i > 0) {
            // 柔和面积填充 + 2px 折线。
            const int32_t span = (px > prev_x) ? (px - prev_x) : 1;
            for (int32_t fx = prev_x; fx <= px; ++fx) {
                const int32_t fy = prev_y + ((py - prev_y) * (fx - prev_x)) / span;
                const uint32_t top_y = static_cast<uint32_t>(fy < static_cast<int32_t>(box.y + 1)
                                                             ? static_cast<int32_t>(box.y + 1) : fy);
                const uint32_t bot_y = box.y + box.h - 1;
                if (bot_y > top_y) {
                    fill_rect(static_cast<uint32_t>(fx), top_y, 1, bot_y - top_y, fill_col);
                }
            }
            draw_line_clipped(box, prev_x, prev_y, px, py, line_col);
        }
        prev_x = px;
        prev_y = py;
    }
    draw_border(box, col_btn_border, 1);
}

void push_monitor_sample(uint8_t cpu_pct, uint64_t used_frames) {
    cpu_hist[hist_head] = cpu_pct > 100 ? 100 : cpu_pct;
    mem_hist_frames[hist_head] = used_frames;
    hist_head = (hist_head + 1) % mon_history_len;
    mon_last_cpu_pct = cpu_pct > 100 ? 100 : cpu_pct;
    if (used_frames > mon_peak_frames) {
        mon_peak_frames = used_frames;
    }
}

void short_basename(const char* path, char (&dst)[16]) {
    const char* base = (path != nullptr) ? path : "?";
    for (const char* p = base; *p != '\0'; ++p) {
        if (*p == '/' && p[1] != '\0') {
            base = p + 1;
        }
    }
    (void)append_str(dst, 0, sizeof(dst), base);
}

void draw_task_manager() {
    if (!active || mon_win.w < 160 || mon_win.h < 320) {
        return;
    }
    CursorHideGuard guard;

    fill_rect(mon_win.x, mon_win.y, mon_win.w, card_header_h, col_header);
    fill_rect(mon_win.x + 1, mon_win.y + card_header_h, mon_win.w - 2, 1, col_border);
    fill_rect(mon_win.x + 2, mon_win.y + card_header_h + 1,
              mon_win.w - 4, mon_win.h - card_header_h - 3, col_panel);
    draw_border(mon_win, col_border, 1);

    const uint32_t px = mon_win.x + 10;
    const uint32_t inner_w = mon_win.w - 20;
    const uint32_t max_chars = inner_w / cell_w;

    draw_text_clipped(px, mon_win.y + 7, 16, "Task Manager", col_text, col_header);
    const Rect pol_rect{mon_win.x + mon_win.w - 52, mon_win.y + 4, 44, 18};
    fill_rect(pol_rect.x, pol_rect.y, pol_rect.w, pol_rect.h, col_green);
    draw_text_clipped(pol_rect.x + 6, pol_rect.y + 3, 6, "MLFQ", col_bg, col_green);

    uint32_t y = mon_win.y + card_header_h + 8;

    // ── 区块 1：CPU 与调度器实时折线图 ──
    char line[80]{};
    size_t p = append_str(line, 0, sizeof(line), "CPU / Sched   ");
    p = append_uint(line, p, sizeof(line), mon_last_cpu_pct);
    p = append_str(line, p, sizeof(line), "%  ");
    (void)append_str(line, p, sizeof(line), mon_running_users > 0 ? "[BUSY]" : "[IDLE]");
    draw_text_clipped(px, y, max_chars, line, col_accent, col_panel);
    y += 14;

    const Rect cpu_box{px, y, inner_w, 64};
    draw_sparkline(cpu_box, cpu_hist, col_accent, col_chart_cpu_fill);
    y += cpu_box.h + 6;

    const auto cur_sched = task::scheduler_stats();
    const uint64_t show_switches = mon_total_switches + (mon_running_users > 0 ? cur_sched.context_switches : 0);
    const uint64_t show_preempts = mon_total_preemptions + (mon_running_users > 0 ? cur_sched.preemptions : 0);
    const uint64_t show_boosts = mon_total_boosts + (mon_running_users > 0 ? cur_sched.boost_count : 0);

    p = append_str(line, 0, sizeof(line), "Switch:");
    p = append_uint(line, p, sizeof(line), show_switches);
    p = append_str(line, p, sizeof(line), "  Preempt:");
    (void)append_uint(line, p, sizeof(line), show_preempts);
    draw_text_clipped(px, y, max_chars, line, col_text, col_panel);
    y += 14;

    const uint64_t ticks = drivers::pit::ticks();
    const uint32_t freq = drivers::pit::frequency_hz();
    const uint64_t secs = freq > 0 ? (ticks / freq) : 0;
    const uint64_t cs = freq > 0 ? ((ticks % freq) * 100 / freq) : 0;
    p = append_str(line, 0, sizeof(line), "Boost :");
    p = append_uint(line, p, sizeof(line), show_boosts);
    p = append_str(line, p, sizeof(line), "  Up:");
    p = append_uint(line, p, sizeof(line), secs);
    p = append_str(line, p, sizeof(line), ".");
    if (cs < 10) {
        p = append_str(line, p, sizeof(line), "0");
    }
    p = append_uint(line, p, sizeof(line), cs);
    (void)append_str(line, p, sizeof(line), "s");
    draw_text_clipped(px, y, max_chars, line, col_muted, col_panel);
    y += 18;

    fill_rect(px, y, inner_w, 1, col_border);
    y += 8;

    // ── 区块 2：物理内存页帧进度条 + 自适应峰值折线图 ──
    const auto mem = mm::memory_stats();
    uint64_t scale_frames = 64;
    for (size_t i = 0; i < mon_history_len; ++i) {
        if (mem_hist_frames[i] > scale_frames) {
            scale_frames = mem_hist_frames[i];
        }
    }
    uint8_t mem_pct_hist[mon_history_len]{};
    for (size_t i = 0; i < mon_history_len; ++i) {
        const uint64_t scaled = (mem_hist_frames[i] * 100) / scale_frames;
        mem_pct_hist[i] = static_cast<uint8_t>(scaled > 100 ? 100 : scaled);
    }

    p = append_str(line, 0, sizeof(line), "Memory  ");
    p = append_uint(line, p, sizeof(line), mem.used_frames);
    p = append_str(line, p, sizeof(line), "/");
    p = append_uint(line, p, sizeof(line), mem.total_frames);
    (void)append_str(line, p, sizeof(line), " fr");
    draw_text_clipped(px, y, max_chars, line, col_green, col_panel);
    y += 14;

    // 进度条。
    const Rect bar_box{px, y, inner_w, 10};
    fill_rect(bar_box.x, bar_box.y, bar_box.w, bar_box.h, col_tab_bar);
    if (mem.total_frames > 0 && mem.used_frames > 0) {
        uint32_t fill_w = static_cast<uint32_t>((mem.used_frames * (bar_box.w - 2)) / mem.total_frames);
        if (fill_w < 3) fill_w = 3;
        if (fill_w > bar_box.w - 2) fill_w = bar_box.w - 2;
        fill_rect(bar_box.x + 1, bar_box.y + 1, fill_w, bar_box.h - 2, col_green);
    }
    draw_border(bar_box, col_btn_border, 1);
    y += bar_box.h + 5;

    const Rect mem_box{px, y, inner_w, 52};
    draw_sparkline(mem_box, mem_pct_hist, col_green, col_chart_mem_fill);
    y += mem_box.h + 6;

    p = append_str(line, 0, sizeof(line), "Used:");
    p = append_uint(line, p, sizeof(line), mem.used_frames * 4);
    p = append_str(line, p, sizeof(line), "K  Peak:");
    p = append_uint(line, p, sizeof(line), mon_peak_frames);
    (void)append_str(line, p, sizeof(line), "fr");
    draw_text_clipped(px, y, max_chars, line, col_text, col_panel);
    y += 14;

    p = append_str(line, 0, sizeof(line), "IRQ PIT:");
    p = append_uint(line, p, sizeof(line), ticks);
    p = append_str(line, p, sizeof(line), " K:");
    p = append_uint(line, p, sizeof(line), drivers::keyboard::irq_count());
    p = append_str(line, p, sizeof(line), " M:");
    (void)append_uint(line, p, sizeof(line), drivers::mouse::irq_count());
    draw_text_clipped(px, y, max_chars, line, col_muted, col_panel);
    y += 18;

    fill_rect(px, y, inner_w, 1, col_border);
    y += 8;

    // ── 区块 3：进程监控表与通用按钮（手动刷新 / 清空历史） ──
    draw_text_clipped(px, y, max_chars, "Processes (Live & History)", col_text, col_panel);
    y += 16;

    const uint32_t btn_gap = 8;
    const uint32_t btn_w = (inner_w - btn_gap) / 2;
    mon_btn_refresh = {px, y, btn_w, 20};
    mon_btn_clear = {px + btn_w + btn_gap, y, inner_w - btn_w - btn_gap, 20};
    draw_button(mon_btn_refresh, "Refresh", col_accent, col_btn_bg, col_btn_border);
    draw_button(mon_btn_clear, "Clear History", col_red, col_btn_bg, col_btn_border);
    y += 26;

    // 表头。
    fill_rect(px, y, inner_w, 16, col_header);
    draw_text_clipped(px + 2, y + 2, max_chars, "PID NAME      STAT  TK  DM", col_muted, col_header);
    y += 18;

    const uint32_t footer_y = mon_win.y + mon_win.h - 24;
    const uint32_t row_h = 16;

    // 第 0 行：常驻内核/Shell 主控进程。
    if (y + row_h <= footer_y) {
        fill_rect(px, y, inner_w, row_h, col_bg);
        const char* kstat = (mon_running_users > 0) ? "WAIT " : "RUN  ";
        p = append_str(line, 0, sizeof(line), " 0  kernel    ");
        p = append_str(line, p, sizeof(line), kstat);
        (void)append_str(line, p, sizeof(line), "--   0");
        draw_text_clipped(px + 2, y + 2, max_chars, line,
                          mon_running_users > 0 ? col_muted : col_green, col_bg);
        y += row_h;
    }

    // 用户态 ELF 进程列表（最新记录置顶显示）。
    for (size_t i = 0; i < task_record_count && y + row_h <= footer_y; ++i) {
        const TaskRecord& rec = task_records[task_record_count - 1 - i];
        const uint32_t bg = (i % 2 == 0) ? col_panel : col_bg;
        fill_rect(px, y, inner_w, row_h, bg);

        char row[64]{};
        size_t rp = 0;
        if (rec.pid < 10) {
            row[rp++] = ' ';
        }
        rp = append_uint(row, rp, sizeof(row), rec.pid);
        while (rp < 4) row[rp++] = ' ';
        size_t np = 0;
        while (rec.name[np] != '\0' && np < 9 && rp + 1 < sizeof(row)) {
            row[rp++] = rec.name[np++];
        }
        while (rp < 14) row[rp++] = ' ';

        uint32_t fg = col_text;
        if (rec.running) {
            rp = append_str(row, rp, sizeof(row), "RUN   ");
            fg = col_green;
        } else if (rec.exit_status < 0) {
            rp = append_str(row, rp, sizeof(row), "FLT   ");
            fg = col_red;
        } else {
            rp = append_str(row, rp, sizeof(row), "OK    ");
            fg = col_muted;
        }
        if (rec.ticks < 10) row[rp++] = ' ';
        rp = append_uint(row, rp, sizeof(row), rec.ticks);
        rp = append_str(row, rp, sizeof(row), "  ");
        if (rec.demotes < 10) row[rp++] = ' ';
        (void)append_uint(row, rp, sizeof(row), rec.demotes);
        draw_text_clipped(px + 2, y + 2, max_chars, row, fg, bg);
        y += row_h;
    }

    // 底部摘要条：显示最近进程 CR3 与退出码。
    fill_rect(mon_win.x + 2, footer_y - 1, mon_win.w - 4, 1, col_border);
    fill_rect(mon_win.x + 2, footer_y, mon_win.w - 4, 22, col_header);
    if (task_record_count > 0) {
        const TaskRecord& last = task_records[task_record_count - 1];
        p = append_str(line, 0, sizeof(line), "Last P");
        p = append_uint(line, p, sizeof(line), last.pid);
        p = append_str(line, p, sizeof(line), " cr3=");
        p = append_hex(line, p, sizeof(line), last.cr3);
        p = append_str(line, p, sizeof(line), " ex=");
        if (last.exit_status < 0) {
            p = append_str(line, p, sizeof(line), "-");
            (void)append_uint(line, p, sizeof(line), static_cast<uint64_t>(-last.exit_status));
        } else {
            (void)append_uint(line, p, sizeof(line), static_cast<uint64_t>(last.exit_status));
        }
        draw_text_clipped(px, footer_y + 5, max_chars, line, col_text, col_header);
    } else {
        draw_text_clipped(px, footer_y + 5, max_chars, "Idle - run ELF from Files/Shell",
                          col_muted, col_header);
    }
}

void draw_file_manager() {
    if (!active) {
        return;
    }
    CursorHideGuard guard;
    const bool focused = (active_focus == Focus::files);
    char title[80]{};
    size_t p = append_str(title, 0, sizeof(title), "Files: ");
    (void)append_str(title, p, sizeof(title), fm_cwd);

    fill_rect(fm_win.x, fm_win.y, fm_win.w, card_header_h, col_header);
    fill_rect(fm_win.x + 1, fm_win.y + card_header_h, fm_win.w - 2, 1, col_border);
    fill_rect(fm_win.x + 2, fm_win.y + card_header_h + 1,
              fm_win.w - 4, fm_win.h - card_header_h - 3, col_panel);
    draw_border(fm_win, focused ? col_accent : col_border, focused ? 2 : 1);

    const uint32_t max_chars = (fm_win.w > 20) ? ((fm_win.w - 20) / cell_w) : 0;
    draw_text_clipped(fm_win.x + 10, fm_win.y + 7, max_chars, title,
                      focused ? col_accent : col_text, col_header);

    // 可点击操作按钮工具栏：Open / Up / +File / +Dir / Del。
    const uint32_t tb_y = fm_win.y + card_header_h + 2;
    constexpr uint32_t tb_h = 28;
    fill_rect(fm_win.x + 2, tb_y, fm_win.w - 4, tb_h, col_toolbar);
    fill_rect(fm_win.x + 2, tb_y + tb_h, fm_win.w - 4, 1, col_border);

    const uint32_t pad_x = 6;
    const uint32_t gap = 4;
    const uint32_t avail_w = fm_win.w > (pad_x * 2 + gap * 4) ? (fm_win.w - pad_x * 2 - gap * 4) : 50;
    const uint32_t btn_w = avail_w / 5;
    const uint32_t btn_y = tb_y + 4;
    const uint32_t btn_h = 20;
    uint32_t bx = fm_win.x + pad_x;

    fm_btn_open = {bx, btn_y, btn_w, btn_h}; bx += btn_w + gap;
    fm_btn_up = {bx, btn_y, btn_w, btn_h}; bx += btn_w + gap;
    fm_btn_new_file = {bx, btn_y, btn_w, btn_h}; bx += btn_w + gap;
    fm_btn_new_dir = {bx, btn_y, btn_w, btn_h}; bx += btn_w + gap;
    fm_btn_delete = {bx, btn_y, btn_w, btn_h};

    draw_button(fm_btn_open, "Open", col_bg, col_accent, col_accent);
    draw_button(fm_btn_up, "Up", col_text, col_btn_bg, col_btn_border);
    draw_button(fm_btn_new_file, "+File", col_accent, col_btn_bg, col_btn_border);
    draw_button(fm_btn_new_dir, "+Dir", col_blue, col_btn_bg, col_btn_border);
    draw_button(fm_btn_delete, "Del", col_red, col_btn_bg, col_btn_border);

    const uint32_t footer_h = 28;
    const uint32_t footer_y = fm_win.y + fm_win.h - footer_h - 2;
    const uint32_t list_y = tb_y + tb_h + 4;
    const uint32_t list_h = (footer_y > list_y + 4) ? (footer_y - list_y - 4) : 0;
    const uint32_t row_h = 20;
    const size_t visible_rows = list_h / row_h;

    fm_list_y = list_y;
    fm_list_row_h = row_h;
    fm_visible_rows = visible_rows;

    if (fm_selected < fm_scroll) {
        fm_scroll = fm_selected;
    } else if (visible_rows > 0 && fm_selected >= fm_scroll + visible_rows) {
        fm_scroll = fm_selected - visible_rows + 1;
    }

    if (!fs::fat32::is_mounted()) {
        draw_text_clipped(fm_win.x + 10, list_y + 4, max_chars,
                          "No FAT32 disk mounted.", col_yellow, col_panel);
    } else if (fm_count == 0) {
        draw_text_clipped(fm_win.x + 10, list_y + 4, max_chars,
                          "(Empty directory)", col_muted, col_panel);
    } else {
        for (size_t i = 0; i < visible_rows && fm_scroll + i < fm_count; ++i) {
            const size_t idx = fm_scroll + i;
            const auto& item = fm_entries[idx];
            const bool selected = (idx == fm_selected);
            const uint32_t ry = list_y + static_cast<uint32_t>(i) * row_h;
            const uint32_t bg = selected ? col_select_bg : col_panel;
            fill_rect(fm_win.x + 6, ry, fm_win.w - 12, row_h - 2, bg);

            uint32_t x = fm_win.x + 10;
            draw_text_clipped(x, ry + 4, 2, selected ? ">" : " ", col_accent, bg);
            x += 14;

            const char* badge = item.is_directory ? "[DIR]"
                : (name_ends_with_elf(item.name) ? "[ELF]" : "[TXT]");
            const uint32_t badge_col = item.is_directory ? col_blue
                : (name_ends_with_elf(item.name) ? col_green : col_muted);
            draw_text_clipped(x, ry + 4, 5, badge, badge_col, bg);
            x += 46;

            char label[18]{};
            p = append_str(label, 0, sizeof(label), item.name);
            if (item.is_directory) {
                (void)append_str(label, p, sizeof(label), "/");
            }
            draw_text_clipped(x, ry + 4, 14, label, col_text, bg);

            if (!item.is_directory && fm_win.w > 260) {
                char sz[20]{};
                p = append_uint(sz, 0, sizeof(sz), item.file_size);
                (void)append_str(sz, p, sizeof(sz), "B");
                draw_text_clipped(fm_win.x + fm_win.w - 68, ry + 4, 8, sz, col_muted, bg);
            }
        }
    }

    // 底部操作/输入栏。
    fm_btn_confirm_yes = {};
    fm_btn_confirm_no = {};
    fill_rect(fm_win.x + 2, footer_y - 1, fm_win.w - 4, 1, col_border);
    const bool prompting = (fm_mode != FmMode::browse);
    const uint32_t fbg = prompting ? col_input_bg : col_header;
    fill_rect(fm_win.x + 2, footer_y, fm_win.w - 4, footer_h, fbg);

    char bar[128]{};
    if (fm_mode == FmMode::new_file) {
        p = append_str(bar, 0, sizeof(bar), "New file: ");
        p = append_str(bar, p, sizeof(bar), fm_input);
        (void)append_str(bar, p, sizeof(bar), "_");
        draw_text_clipped(fm_win.x + 8, footer_y + 8, max_chars, bar, col_accent, fbg);
    } else if (fm_mode == FmMode::new_dir) {
        p = append_str(bar, 0, sizeof(bar), "New dir: ");
        p = append_str(bar, p, sizeof(bar), fm_input);
        (void)append_str(bar, p, sizeof(bar), "_");
        draw_text_clipped(fm_win.x + 8, footer_y + 8, max_chars, bar, col_accent, fbg);
    } else if (fm_mode == FmMode::confirm_delete && fm_selected < fm_count) {
        fm_btn_confirm_no = {fm_win.x + fm_win.w - 42, footer_y + 4, 34, 20};
        fm_btn_confirm_yes = {fm_win.x + fm_win.w - 84, footer_y + 4, 38, 20};
        draw_button(fm_btn_confirm_yes, "Yes", col_bg, col_red, col_red);
        draw_button(fm_btn_confirm_no, "No", col_text, col_btn_bg, col_btn_border);
        p = append_str(bar, 0, sizeof(bar), "Del ");
        p = append_str(bar, p, sizeof(bar), fm_entries[fm_selected].name);
        (void)append_str(bar, p, sizeof(bar), "?");
        const uint32_t prompt_chars = (fm_win.w > 100) ? ((fm_win.w - 100) / cell_w) : 0;
        draw_text_clipped(fm_win.x + 8, footer_y + 8, prompt_chars, bar, col_red, fbg);
    } else {
        draw_text_clipped(fm_win.x + 8, footer_y + 8, max_chars, fm_status, col_muted, fbg);
    }
}

void activate_tab(size_t index, bool focus_right) {
    if (index >= num_tabs) {
        index = num_tabs - 1;
    }
    current_tab = index;
    tab_editing = false;
    tab_status[0] = '\0';
    if (focus_right) {
        active_focus = focus_for_tab(current_tab);
    }
    draw_file_manager();
    draw_right_workspace();
    refresh_status();
}

void open_file_in_tab(const char* name, const char* full_path) {
    // 若该文件已在标签栏打开，直接切到该标签页。
    for (size_t i = pinned_tabs; i < num_tabs; ++i) {
        if (str_eq_ci(tabs[i].path, full_path)) {
            debug_log("GUI tab reuse[%u]: %s", static_cast<unsigned>(i), full_path);
            activate_tab(i, true);
            return;
        }
    }
    if (num_tabs >= max_tabs) {
        set_fm_status("Max tabs reached (press W in tab to close).");
        draw_file_manager();
        return;
    }

    OpenTab& slot = tabs[num_tabs];
    slot = {};
    slot.is_shell = false;
    slot.is_debug = false;
    slot.is_elf = name_ends_with_elf(name);
    (void)append_str(slot.title, 0, sizeof(slot.title), name);
    (void)append_str(slot.path, 0, sizeof(slot.path), full_path);
    const size_t new_index = num_tabs++;
    set_fm_status("Opened tab: ", name);
    debug_log("GUI tab open[%u]: %s (%s)", static_cast<unsigned>(new_index), full_path,
              slot.is_elf ? "ELF64" : "text");
    activate_tab(new_index, true);
}

void prune_deleted_tabs() {
    if (!fs::fat32::is_mounted()) {
        return;
    }
    size_t write = pinned_tabs;
    for (size_t read = pinned_tabs; read < num_tabs; ++read) {
        fs::fat32::EntryInfo info{};
        if (fs::fat32::lookup(tabs[read].path, info) && !info.is_directory) {
            if (write != read) {
                tabs[write] = tabs[read];
            }
            ++write;
        } else if (current_tab == read) {
            current_tab = 0;
            tab_editing = false;
            if (active_focus == Focus::file_tab) {
                active_focus = Focus::shell;
            }
        } else if (current_tab > read) {
            --current_tab;
        }
    }
    num_tabs = write;
    if (current_tab >= num_tabs) {
        current_tab = 0;
    }
}

void reload_entries_and_select(const char* select_name = nullptr) {
    fm_count = 0;
    if (fs::fat32::is_mounted()) {
        (void)fs::fat32::list_entries(fm_cwd, fm_entries, max_fm_entries, fm_count);
    }
    if (select_name != nullptr) {
        for (size_t i = 0; i < fm_count; ++i) {
            if (str_eq_ci(fm_entries[i].name, select_name)) {
                fm_selected = i;
                break;
            }
        }
    }
    if (fm_selected >= fm_count) {
        fm_selected = fm_count > 0 ? (fm_count - 1) : 0;
    }
    prune_deleted_tabs();
    draw_file_manager();
    draw_right_workspace();
}

bool close_tab_at(size_t index) {
    // 索引 0 (* Shell) 与索引 1 (* Debug) 均为永久固定标签，永远不可关闭。
    if (!active || is_pinned_tab(index) || index >= num_tabs) {
        set_fm_status(index == 1 ? "Debug tab is pinned and cannot be closed."
                                 : "Shell tab is pinned and cannot be closed.");
        debug_log("GUI tab close refused: tab[%u] is pinned", static_cast<unsigned>(index));
        draw_file_manager();
        return false;
    }
    char closed_path[128]{};
    (void)append_str(closed_path, 0, sizeof(closed_path), tabs[index].path);
    for (size_t i = index; i + 1 < num_tabs; ++i) {
        tabs[i] = tabs[i + 1];
    }
    --num_tabs;
    debug_log("GUI tab close[%u]: %s (remaining=%u)", static_cast<unsigned>(index),
              closed_path, static_cast<unsigned>(num_tabs));
    if (current_tab == index) {
        const size_t next = (index >= num_tabs) ? (num_tabs == pinned_tabs ? 0 : num_tabs - 1) : index;
        activate_tab(next, true);
    } else {
        if (current_tab > index) {
            --current_tab;
        }
        draw_file_manager();
        draw_right_workspace();
        refresh_status();
    }
    return true;
}

void start_tab_edit() {
    if (is_pinned_tab(current_tab) || current_tab >= num_tabs || tabs[current_tab].is_elf) {
        return;
    }
    const OpenTab& tab = tabs[current_tab];
    edit_len = 0;
    edit_buf[0] = '\0';
    char existing[max_input_len]{};
    size_t got = 0;
    if (fs::read_file(tab.path, 0, existing, max_input_len - 1, got)) {
        for (size_t i = 0; i < got && edit_len + 1 < max_input_len; ++i) {
            if (existing[i] == '\n' || existing[i] == '\r') {
                break;
            }
            if (static_cast<uint8_t>(existing[i]) >= 0x20
                && static_cast<uint8_t>(existing[i]) <= 0x7e) {
                edit_buf[edit_len++] = existing[i];
            }
        }
        edit_buf[edit_len] = '\0';
    }
    active_focus = Focus::file_tab;
    tab_editing = true;
    draw_file_manager();
    draw_right_workspace();
    refresh_status();
}

void commit_tab_edit() {
    if (is_pinned_tab(current_tab) || current_tab >= num_tabs || !tab_editing) {
        return;
    }
    const OpenTab& tab = tabs[current_tab];
    edit_buf[edit_len] = '\0';
    char payload[max_input_len + 2]{};
    size_t p = append_str(payload, 0, sizeof(payload), edit_buf);
    if (p > 0 && payload[p - 1] != '\n') {
        payload[p++] = '\n';
    }
    tab_editing = false;
    if (fs::fat32::write_file(tab.path, payload, p)) {
        set_tab_status("Saved to FAT32: ", tab.path);
        debug_log("GUI save file: %s (%u B)", tab.path, static_cast<unsigned>(p));
    } else {
        set_tab_status("Save failed: ", tab.path);
        debug_log("GUI save failed: %s", tab.path);
    }
    reload_entries_and_select();
    refresh_status();
}

void cancel_tab_edit() {
    if (!tab_editing) {
        return;
    }
    tab_editing = false;
    set_tab_status("Edit canceled.");
    draw_right_workspace();
}

void run_active_elf_tab() {
    if (is_pinned_tab(current_tab) || current_tab >= num_tabs || !tabs[current_tab].is_elf) {
        return;
    }
    char exec_path[128]{};
    (void)append_str(exec_path, 0, sizeof(exec_path), tabs[current_tab].path);
    debug_log("GUI run ELF64: %s", exec_path);
    const bool nested = kernel::shell::has_running_tasks();
    // 切回固定 Shell 标签页以观察 ELF64 实时运行输出。
    activate_tab(0, true);
    kprintf("\n[GUI] exec %s\n", exec_path);
    kernel::shell::run_elf(exec_path);
    if (!nested) {
        kprintf("simpleos:%s$ ", kernel::shell::current_dir());
    }
    refresh_status();
}

void open_selected_entry() {
    if (fm_selected >= fm_count) {
        return;
    }
    const auto& item = fm_entries[fm_selected];
    char target[128]{};
    build_child_path(item.name, target);
    if (item.is_directory) {
        if (kernel::shell::change_dir(target)) {
            set_fm_status("Dir: ", target);
            draw_file_manager();
        }
    } else {
        open_file_in_tab(item.name, target);
    }
}

void confirm_delete_selected() {
    if (fm_selected >= fm_count) {
        fm_mode = FmMode::browse;
        draw_file_manager();
        return;
    }
    char target[128]{};
    build_child_path(fm_entries[fm_selected].name, target);
    fm_mode = FmMode::browse;
    if (fs::fat32::remove(target)) {
        set_fm_status("Deleted: ", target);
    } else {
        set_fm_status("Delete failed (not empty?): ", target);
    }
    reload_entries_and_select();
    refresh_status();
}

void handle_debug_tab_key(char key) {
    if (key == drivers::keyboard::key_left) {
        switch_tab_prev();
        return;
    }
    if (key == drivers::keyboard::key_right) {
        switch_tab_next();
        return;
    }
    if (key >= '1' && key <= '7') {
        const size_t idx = static_cast<size_t>(key - '1');
        if (idx < num_tabs) {
            activate_tab(idx, true);
        }
        return;
    }
    if (key == 'c' || key == 'C') {
        debug_clear();
        return;
    }
    if (key == 'w' || key == 'W' || key == '\x1b') {
        (void)close_active_tab();
    }
}

void handle_file_tab_key(char key) {
    if (is_pinned_tab(current_tab) || current_tab >= num_tabs) {
        return;
    }
    const OpenTab& tab = tabs[current_tab];

    if (tab_editing) {
        if (key == '\x1b') {
            cancel_tab_edit();
            return;
        }
        if (key == '\b' || key == 0x7f) {
            if (edit_len > 0) {
                edit_buf[--edit_len] = '\0';
                draw_file_tab_body();
            }
            return;
        }
        if (key == '\n' || key == '\r') {
            commit_tab_edit();
            return;
        }
        if (static_cast<uint8_t>(key) >= 0x20 && static_cast<uint8_t>(key) <= 0x7e
            && edit_len + 1 < max_input_len) {
            edit_buf[edit_len++] = key;
            edit_buf[edit_len] = '\0';
            draw_file_tab_body();
        }
        return;
    }

    if (key == drivers::keyboard::key_left) {
        switch_tab_prev();
        return;
    }
    if (key == drivers::keyboard::key_right) {
        switch_tab_next();
        return;
    }
    if (key >= '1' && key <= '7') {
        const size_t idx = static_cast<size_t>(key - '1');
        if (idx < num_tabs) {
            activate_tab(idx, true);
        }
        return;
    }
    if (key == 'w' || key == 'W' || key == 'x' || key == 'X' || key == '\x1b') {
        (void)close_active_tab();
        return;
    }
    if (tab.is_elf && (key == '\n' || key == '\r' || key == 'r' || key == 'R')) {
        run_active_elf_tab();
        return;
    }
    if (!tab.is_elf && (key == 'e' || key == 'E')) {
        start_tab_edit();
    }
}

void handle_files_pane_key(char key) {
    if (fm_mode == FmMode::new_file || fm_mode == FmMode::new_dir) {
        if (key == '\x1b') {
            fm_mode = FmMode::browse;
            fm_input_len = 0;
            fm_input[0] = '\0';
            set_fm_status("Canceled.");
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
            if (fm_input_len > 0) {
                char target[128]{};
                build_child_path(fm_input, target);
                const bool ok = (mode == FmMode::new_file)
                    ? fs::fat32::create_file(target)
                    : fs::fat32::create_directory(target);
                if (ok) {
                    set_fm_status(mode == FmMode::new_file ? "Created: " : "Mkdir: ", fm_input);
                    reload_entries_and_select(fm_input);
                } else {
                    set_fm_status("Create failed (8.3 name): ", fm_input);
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
        if (static_cast<uint8_t>(key) > 0x20 && static_cast<uint8_t>(key) <= 0x7e
            && fm_input_len + 1 < 24) {
            fm_input[fm_input_len++] = key;
            fm_input[fm_input_len] = '\0';
            draw_file_manager();
        }
        return;
    }

    if (fm_mode == FmMode::confirm_delete) {
        if ((key == 'y' || key == 'Y') && fm_selected < fm_count) {
            confirm_delete_selected();
            return;
        }
        if (key == 'n' || key == 'N' || key == '\x1b') {
            fm_mode = FmMode::browse;
            set_fm_status("Delete canceled.");
            draw_file_manager();
        }
        return;
    }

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
    if (key == drivers::keyboard::key_left) {
        switch_tab_prev();
        return;
    }
    if (key == drivers::keyboard::key_right) {
        switch_tab_next();
        return;
    }
    if (key == '\b' || key == 0x7f) {
        if (kernel::shell::change_dir("..")) {
            set_fm_status("Dir: ", fm_cwd);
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
    if ((key == '\n' || key == '\r') && fm_selected < fm_count) {
        open_selected_entry();
    }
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
    tab_editing = false;
    tab_status[0] = '\0';
    cursor_enabled = false;
    cursor_visible = false;
    cursor_hide_depth = 0;
    cur_mouse_x = static_cast<int32_t>(fb.width / 2);
    cur_mouse_y = static_cast<int32_t>(fb.height / 2);
    last_click_row = max_fm_entries;
    last_click_tick = 0;

    // Tab 0 固定为 * Shell，Tab 1 固定为 * Debug，均永久不可关闭。
    num_tabs = pinned_tabs;
    current_tab = 0;
    tabs[0] = {};
    tabs[0].is_shell = true;
    (void)append_str(tabs[0].title, 0, sizeof(tabs[0].title), "Shell");
    tabs[1] = {};
    tabs[1].is_debug = true;
    (void)append_str(tabs[1].title, 0, sizeof(tabs[1].title), "Debug");

    debug_head = 0;
    debug_count = 0;
    debug_total_events = 0;
    debug_btn_clear = {};

    task_record_count = 0;
    hist_head = 0;
    for (size_t i = 0; i < mon_history_len; ++i) {
        cpu_hist[i] = 4;
        mem_hist_frames[i] = 0;
    }
    mon_total_switches = 0;
    mon_total_preemptions = 0;
    mon_total_boosts = 0;
    mon_peak_frames = 0;
    mon_last_cpu_pct = 4;
    mon_running_users = 0;
    mon_last_live_tick = 0;
    mon_btn_refresh = {};
    mon_btn_clear = {};

    fill_rect(0, 0, static_cast<uint32_t>(fb.width), static_cast<uint32_t>(fb.height), col_bg);
    fill_rect(0, 0, static_cast<uint32_t>(fb.width), top_bar_h, col_header);
    fill_rect(0, top_bar_h, static_cast<uint32_t>(fb.width), 2, col_accent);

    const uint32_t content_y = top_bar_h + 2 + margin;
    const uint32_t content_h = static_cast<uint32_t>(fb.height) - content_y - margin;
    const uint32_t left_w = (fb.width >= 1000) ? 276 : 216;
    const uint32_t mon_w = (fb.width >= 1000) ? 292 : 224;

    fm_win = {margin, content_y, left_w, content_h};

    const uint32_t right_x = margin + left_w + margin;
    const uint32_t mon_x = static_cast<uint32_t>(fb.width) - margin - mon_w;
    right_win = {right_x, content_y, mon_x - margin - right_x, content_h};
    mon_win = {mon_x, content_y, mon_w, content_h};
    tab_content = {
        right_win.x + 2,
        right_win.y + tab_bar_h,
        right_win.w - 4,
        right_win.h - tab_bar_h - 2,
    };
    term_body = {
        tab_content.x + 8,
        tab_content.y + 8,
        tab_content.w - 16,
        tab_content.h - 16,
    };

    term_cols = term_body.w / cell_w;
    term_rows = term_body.h / cell_h;
    if (term_cols > max_term_cols) term_cols = max_term_cols;
    if (term_rows > max_term_rows) term_rows = max_term_rows;

    terminal_clear();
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
    if (target == Focus::file_tab && is_pinned_tab(current_tab)) {
        target = focus_for_tab(current_tab);
    } else if (target == Focus::debug_tab && current_tab != 1) {
        current_tab = 1;
    } else if (target == Focus::shell && current_tab != 0) {
        current_tab = 0;
    }
    active_focus = target;
    if (target != Focus::files) {
        fm_mode = FmMode::browse;
    }
    if (target != Focus::file_tab) {
        tab_editing = false;
    }
    draw_file_manager();
    draw_right_workspace();
    refresh_status();
}

void toggle_focus() {
    if (active_focus == Focus::files) {
        set_focus(focus_for_tab(current_tab));
    } else {
        set_focus(Focus::files);
    }
}

size_t tab_count() {
    return num_tabs;
}

size_t active_tab_index() {
    return current_tab;
}

void switch_tab_prev() {
    if (!active || num_tabs <= 1) {
        return;
    }
    const size_t next = (current_tab == 0) ? (num_tabs - 1) : (current_tab - 1);
    activate_tab(next, active_focus != Focus::files);
}

void switch_tab_next() {
    if (!active || num_tabs <= 1) {
        return;
    }
    const size_t next = (current_tab + 1) % num_tabs;
    activate_tab(next, active_focus != Focus::files);
}

bool close_active_tab() {
    return close_tab_at(current_tab);
}

void handle_gui_key(char key) {
    if (!active) {
        return;
    }
    if (active_focus == Focus::files) {
        handle_files_pane_key(key);
    } else if (active_focus == Focus::debug_tab) {
        handle_debug_tab_key(key);
    } else if (active_focus == Focus::file_tab) {
        handle_file_tab_key(key);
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

    CursorHideGuard guard;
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
    CursorHideGuard guard;
    const auto mem = mm::memory_stats();
    const uint64_t ticks = drivers::pit::ticks();
    const uint32_t freq = drivers::pit::frequency_hz();
    const uint64_t uptime_s = freq > 0 ? (ticks / freq) : 0;
    const uint64_t used_kib = mem.used_frames * 4;
    const uint64_t total_kib = mem.total_frames * 4;

    fill_rect(0, 0, static_cast<uint32_t>(fb.width), top_bar_h, col_header);
    draw_text_clipped(14, 10, 20, "SimpleOS Desktop", col_accent, col_header);

    const uint32_t pill_x = 158;
    focus_pill_rect = {pill_x, 6, 114, 20};
    const char* focus_label = "Focus: SHELL";
    uint32_t pill_bg = col_shell_accent;
    if (active_focus == Focus::files) {
        focus_label = "Focus: FILES";
        pill_bg = col_accent;
    } else if (active_focus == Focus::debug_tab) {
        focus_label = "Focus: DEBUG";
        pill_bg = col_debug_accent;
    } else if (active_focus == Focus::file_tab) {
        focus_label = "Focus: TAB";
        pill_bg = col_blue;
    }
    fill_rect(focus_pill_rect.x, focus_pill_rect.y, focus_pill_rect.w, focus_pill_rect.h, pill_bg);
    draw_text_clipped(pill_x + 8, 10, 14, focus_label, col_bg, pill_bg);
    draw_text_clipped(pill_x + 124, 10, 28, "[Click/Tab:Pane </Tabs]", col_muted, col_header);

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

    const uint8_t idle_cpu = (mon_running_users > 0) ? 88u
        : static_cast<uint8_t>(mon_last_cpu_pct > 12 ? (mon_last_cpu_pct / 2) : 4u);
    push_monitor_sample(idle_cpu, mem.used_frames);
    draw_task_manager();
}

void enable_mouse_cursor(int32_t x, int32_t y) {
    if (!active) {
        return;
    }
    erase_cursor_raw();
    cur_mouse_x = clamp_mouse_x(x);
    cur_mouse_y = clamp_mouse_y(y);
    cursor_enabled = true;
    if (cursor_hide_depth == 0) {
        draw_cursor_raw();
    }
}

int32_t mouse_x() {
    return cur_mouse_x;
}

int32_t mouse_y() {
    return cur_mouse_y;
}

void handle_mouse_event(const drivers::mouse::MouseEvent& event) {
    if (!active) {
        return;
    }
    const int32_t nx = clamp_mouse_x(event.x);
    const int32_t ny = clamp_mouse_y(event.y);
    if (!cursor_enabled) {
        enable_mouse_cursor(nx, ny);
    } else if (nx != cur_mouse_x || ny != cur_mouse_y) {
        erase_cursor_raw();
        cur_mouse_x = nx;
        cur_mouse_y = ny;
        if (cursor_hide_depth == 0) {
            draw_cursor_raw();
        }
    }

    if (!event.left_pressed) {
        return;
    }

    // 1. 顶部状态栏焦点徽章：点击在左侧文件管理器与中间活动标签页间切换焦点。
    if (rect_contains(focus_pill_rect, nx, ny)) {
        debug_log("mouse click (%d,%d) -> focus_pill", nx, ny);
        toggle_focus();
        return;
    }

    // 1.5 右侧常驻任务管理器通用按钮：立即刷新指标、清空已退出历史。
    if (rect_contains(mon_btn_refresh, nx, ny)) {
        debug_log("mouse click (%d,%d) -> TaskMgr [Refresh]", nx, ny);
        refresh_status();
        return;
    }
    if (rect_contains(mon_btn_clear, nx, ny)) {
        debug_log("mouse click (%d,%d) -> TaskMgr [Clear]", nx, ny);
        task_manager_clear();
        return;
    }

    // 2. 右侧仿浏览器顶部标签栏：优先命中文件标签的关闭按钮 'x'，其次切换标签页。
    for (size_t i = 0; i < num_tabs; ++i) {
        if (!is_pinned_tab(i) && rect_contains(tab_close_rects[i], nx, ny)) {
            debug_log("mouse click (%d,%d) -> close tab[%u]", nx, ny, static_cast<unsigned>(i));
            (void)close_tab_at(i);
            return;
        }
        if (rect_contains(tab_rects[i], nx, ny)) {
            debug_log("mouse click (%d,%d) -> tab[%u] (%s)", nx, ny,
                      static_cast<unsigned>(i), tabs[i].title);
            activate_tab(i, true);
            return;
        }
    }

    // 3. 左侧文件管理器删除确认按钮 [Yes] / [No]。
    if (fm_mode == FmMode::confirm_delete) {
        if (rect_contains(fm_btn_confirm_yes, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [Yes] delete", nx, ny);
            active_focus = Focus::files;
            confirm_delete_selected();
            return;
        }
        if (rect_contains(fm_btn_confirm_no, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [No] cancel delete", nx, ny);
            active_focus = Focus::files;
            fm_mode = FmMode::browse;
            set_fm_status("Delete canceled.");
            draw_file_manager();
            refresh_status();
            return;
        }
    }

    // 4. 左侧文件管理器工具栏按钮：Open / Up / +File / +Dir / Del。
    if (rect_contains(fm_btn_open, nx, ny)) {
        debug_log("mouse click (%d,%d) -> [Open]", nx, ny);
        active_focus = Focus::files;
        fm_mode = FmMode::browse;
        open_selected_entry();
        return;
    }
    if (rect_contains(fm_btn_up, nx, ny)) {
        debug_log("mouse click (%d,%d) -> [Up]", nx, ny);
        active_focus = Focus::files;
        fm_mode = FmMode::browse;
        if (kernel::shell::change_dir("..")) {
            set_fm_status("Dir: ", fm_cwd);
        }
        draw_file_manager();
        refresh_status();
        return;
    }
    if (rect_contains(fm_btn_new_file, nx, ny)) {
        debug_log("mouse click (%d,%d) -> [+File]", nx, ny);
        active_focus = Focus::files;
        tab_editing = false;
        fm_mode = FmMode::new_file;
        fm_input_len = 0;
        fm_input[0] = '\0';
        draw_file_manager();
        draw_right_workspace();
        refresh_status();
        return;
    }
    if (rect_contains(fm_btn_new_dir, nx, ny)) {
        debug_log("mouse click (%d,%d) -> [+Dir]", nx, ny);
        active_focus = Focus::files;
        tab_editing = false;
        fm_mode = FmMode::new_dir;
        fm_input_len = 0;
        fm_input[0] = '\0';
        draw_file_manager();
        draw_right_workspace();
        refresh_status();
        return;
    }
    if (rect_contains(fm_btn_delete, nx, ny)) {
        debug_log("mouse click (%d,%d) -> [Del]", nx, ny);
        active_focus = Focus::files;
        tab_editing = false;
        if (fm_selected < fm_count) {
            fm_mode = FmMode::confirm_delete;
        }
        draw_file_manager();
        draw_right_workspace();
        refresh_status();
        return;
    }

    // 5. 左侧文件管理器列表行：单击选中，双击（450 ms 内）进入目录或在标签页打开文件。
    if (rect_contains(fm_win, nx, ny)) {
        if (fm_visible_rows > 0 && fm_list_row_h > 0
            && ny >= static_cast<int32_t>(fm_list_y)
            && nx >= static_cast<int32_t>(fm_win.x + 6)
            && nx < static_cast<int32_t>(fm_win.x + fm_win.w - 6)) {
            const size_t row = static_cast<size_t>((ny - static_cast<int32_t>(fm_list_y))
                                                   / static_cast<int32_t>(fm_list_row_h));
            if (row < fm_visible_rows && fm_scroll + row < fm_count) {
                const size_t idx = fm_scroll + row;
                const uint64_t now = drivers::pit::ticks();
                const bool is_double_click = (last_click_row == idx)
                    && (now >= last_click_tick)
                    && (now - last_click_tick <= double_click_ticks);
                fm_selected = idx;
                fm_mode = FmMode::browse;
                active_focus = Focus::files;
                if (is_double_click) {
                    debug_log("mouse dblclick (%d,%d) -> %s", nx, ny, fm_entries[idx].name);
                    last_click_row = max_fm_entries;
                    open_selected_entry();
                } else {
                    debug_log("mouse select (%d,%d) -> %s", nx, ny, fm_entries[idx].name);
                    last_click_row = idx;
                    last_click_tick = now;
                    draw_file_manager();
                    draw_right_workspace();
                    refresh_status();
                }
                return;
            }
        }
        set_focus(Focus::files);
        return;
    }

    // 6. 固定 * Debug 标签页工具栏 [Clear] 按钮。
    if (current_tab == 1 && rect_contains(debug_btn_clear, nx, ny)) {
        debug_clear();
        return;
    }

    // 7. 右侧已打开文件标签页的工具栏按钮（Edit / Save / Cancel / Run ELF / Close）。
    if (!is_pinned_tab(current_tab) && current_tab < num_tabs) {
        if (rect_contains(tab_btn_save, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [Save]", nx, ny);
            commit_tab_edit();
            return;
        }
        if (rect_contains(tab_btn_cancel, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [Cancel]", nx, ny);
            cancel_tab_edit();
            return;
        }
        if (rect_contains(tab_btn_edit, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [Edit]", nx, ny);
            start_tab_edit();
            return;
        }
        if (rect_contains(tab_btn_run, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [Run ELF]", nx, ny);
            run_active_elf_tab();
            return;
        }
        if (rect_contains(tab_btn_close, nx, ny)) {
            debug_log("mouse click (%d,%d) -> [Close]", nx, ny);
            (void)close_active_tab();
            return;
        }
    }

    // 8. 右侧内容区：点击 Shell、Debug 或已打开文件窗口，自动聚焦右侧面板。
    if (rect_contains(tab_content, nx, ny)) {
        set_focus(focus_for_tab(current_tab));
    }
}

bool control_center(Control ctrl, int32_t& x, int32_t& y) {
    switch (ctrl) {
        case Control::focus_pill:     return rect_center(focus_pill_rect, x, y);
        case Control::fm_open:        return rect_center(fm_btn_open, x, y);
        case Control::fm_up:          return rect_center(fm_btn_up, x, y);
        case Control::fm_new_file:    return rect_center(fm_btn_new_file, x, y);
        case Control::fm_new_dir:     return rect_center(fm_btn_new_dir, x, y);
        case Control::fm_delete:      return rect_center(fm_btn_delete, x, y);
        case Control::fm_confirm_yes: return rect_center(fm_btn_confirm_yes, x, y);
        case Control::fm_confirm_no:  return rect_center(fm_btn_confirm_no, x, y);
        case Control::debug_clear:    return rect_center(debug_btn_clear, x, y);
        case Control::tab_edit:       return rect_center(tab_btn_edit, x, y);
        case Control::tab_save:       return rect_center(tab_btn_save, x, y);
        case Control::tab_cancel:     return rect_center(tab_btn_cancel, x, y);
        case Control::tab_run:           return rect_center(tab_btn_run, x, y);
        case Control::tab_close:         return rect_center(tab_btn_close, x, y);
        case Control::mon_refresh:       return rect_center(mon_btn_refresh, x, y);
        case Control::mon_clear:         return rect_center(mon_btn_clear, x, y);
    }
    return false;
}

bool tab_center(size_t index, int32_t& x, int32_t& y) {
    if (index >= num_tabs) {
        return false;
    }
    return rect_center(tab_rects[index], x, y);
}

bool tab_close_center(size_t index, int32_t& x, int32_t& y) {
    if (is_pinned_tab(index) || index >= num_tabs) {
        return false;
    }
    return rect_center(tab_close_rects[index], x, y);
}

bool file_row_center(size_t row_index, int32_t& x, int32_t& y) {
    if (row_index >= fm_count || row_index < fm_scroll || row_index >= fm_scroll + fm_visible_rows) {
        return false;
    }
    const size_t vis = row_index - fm_scroll;
    const uint32_t ry = fm_list_y + static_cast<uint32_t>(vis) * fm_list_row_h;
    x = static_cast<int32_t>(fm_win.x + fm_win.w / 2);
    y = static_cast<int32_t>(ry + fm_list_row_h / 2);
    return true;
}

namespace {

size_t fmt_append_uint_base(char* dst, size_t pos, size_t cap, uint64_t val,
                            unsigned base, bool upper) {
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[24]{};
    size_t len = 0;
    do {
        tmp[len++] = digits[val % base];
        val /= base;
    } while (val != 0);
    while (len > 0 && pos + 1 < cap) {
        dst[pos++] = tmp[--len];
    }
    dst[pos] = '\0';
    return pos;
}

}

void debug_log(const char* format, ...) {
    if (!active || format == nullptr) {
        return;
    }
    DebugEntry& slot = debug_ring[debug_head];
    slot.tick = drivers::pit::ticks();
    size_t pos = 0;
    slot.text[0] = '\0';

    va_list args;
    va_start(args, format);
    while (*format != '\0' && pos + 1 < max_debug_line_len) {
        if (*format != '%') {
            const char ch = *format++;
            if (ch != '\n' && ch != '\r') {
                slot.text[pos++] = ch;
            }
            continue;
        }
        ++format;
        if (*format == '\0') {
            break;
        }
        switch (*format++) {
            case '%':
                slot.text[pos++] = '%';
                break;
            case 'c':
                slot.text[pos++] = static_cast<char>(va_arg(args, int));
                break;
            case 's': {
                const char* s = va_arg(args, const char*);
                pos = append_str(slot.text, pos, max_debug_line_len, s != nullptr ? s : "(null)");
                break;
            }
            case 'd':
            case 'i': {
                const int v = va_arg(args, int);
                unsigned mag = static_cast<unsigned>(v);
                if (v < 0 && pos + 1 < max_debug_line_len) {
                    slot.text[pos++] = '-';
                    mag = 0u - mag;
                }
                pos = fmt_append_uint_base(slot.text, pos, max_debug_line_len, mag, 10, false);
                break;
            }
            case 'u':
                pos = fmt_append_uint_base(slot.text, pos, max_debug_line_len,
                                           va_arg(args, unsigned), 10, false);
                break;
            case 'x':
                pos = fmt_append_uint_base(slot.text, pos, max_debug_line_len,
                                           va_arg(args, unsigned), 16, false);
                break;
            case 'X':
                pos = fmt_append_uint_base(slot.text, pos, max_debug_line_len,
                                           va_arg(args, unsigned), 16, true);
                break;
            case 'p':
                pos = append_str(slot.text, pos, max_debug_line_len, "0x");
                pos = fmt_append_uint_base(slot.text, pos, max_debug_line_len,
                                           reinterpret_cast<uintptr_t>(va_arg(args, void*)), 16, false);
                break;
            default:
                break;
        }
    }
    va_end(args);
    slot.text[pos] = '\0';

    debug_head = (debug_head + 1) % max_debug_lines;
    if (debug_count < max_debug_lines) {
        ++debug_count;
    }
    ++debug_total_events;

    if (current_tab == 1) {
        draw_debug_tab_body();
    }
}

void debug_clear() {
    debug_head = 0;
    debug_count = 0;
    if (active && current_tab == 1) {
        draw_debug_tab_body();
    }
}

size_t debug_log_count() {
    return debug_count;
}

void task_record_spawn(uint32_t pid, const char* path, uintptr_t cr3) {
    if (!active) {
        return;
    }
    if (task_record_count >= max_task_records) {
        for (size_t i = 1; i < max_task_records; ++i) {
            task_records[i - 1] = task_records[i];
        }
        task_record_count = max_task_records - 1;
    }
    TaskRecord& rec = task_records[task_record_count++];
    rec = {};
    rec.pid = pid;
    short_basename(path, rec.name);
    rec.cr3 = cr3;
    rec.running = true;
    ++mon_running_users;

    const auto mem = mm::memory_stats();
    push_monitor_sample(85, mem.used_frames);
    draw_task_manager();
}

void task_record_tick(uint32_t pid, uint64_t ticks, uint64_t scheds, uint32_t demotes) {
    if (!active) {
        return;
    }
    for (size_t i = task_record_count; i > 0; --i) {
        TaskRecord& rec = task_records[i - 1];
        if (rec.pid == pid) {
            rec.ticks = ticks;
            rec.scheds = scheds;
            rec.demotes = demotes;
            break;
        }
    }
    // 节流至每 10 ticks（100 ms ≈ 10 FPS）采样重绘一次，让长任务在 32 点折线图上平滑滚动 3.2 秒窗口。
    const uint64_t now = drivers::pit::ticks();
    if (now < mon_last_live_tick + 10) {
        return;
    }
    mon_last_live_tick = now;
    const auto mem = mm::memory_stats();
    const uint8_t busy = (mon_running_users > 1) ? 98u : 88u;
    push_monitor_sample(busy, mem.used_frames);
    draw_task_manager();
}

void task_record_exit(uint32_t pid, int status, uint64_t ticks, uint64_t scheds, uint32_t demotes) {
    if (!active) {
        return;
    }
    for (size_t i = task_record_count; i > 0; --i) {
        TaskRecord& rec = task_records[i - 1];
        if (rec.pid == pid) {
            rec.exit_status = status;
            rec.ticks = ticks;
            rec.scheds = scheds;
            rec.demotes = demotes;
            if (rec.running && mon_running_users > 0) {
                --mon_running_users;
            }
            rec.running = false;
            break;
        }
    }
    const auto mem = mm::memory_stats();
    push_monitor_sample(mon_running_users > 0 ? 75u : 22u, mem.used_frames);
    draw_task_manager();
}

void task_record_scheduler_batch(uint64_t switches, uint64_t preemptions, uint64_t boosts) {
    if (!active) {
        return;
    }
    mon_total_switches += switches;
    mon_total_preemptions += preemptions;
    mon_total_boosts += boosts;
}

void task_manager_clear() {
    size_t kept = 0;
    for (size_t i = 0; i < task_record_count; ++i) {
        if (task_records[i].running) {
            task_records[kept++] = task_records[i];
        }
    }
    task_record_count = kept;
    if (active) {
        draw_task_manager();
    }
}

size_t task_manager_count() {
    return task_record_count;
}

}
