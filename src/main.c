/*
 * main.c - YM3812 VGM player for Windows.
 *
 * A custom-drawn Win32 interface: playlist on the left, track information,
 * oscilloscope and transport controls on the right.  All UI text is Russian.
 * There are no child windows, which keeps the dark theme and DPI scaling
 * consistent and avoids the visual quirks of themed native controls.
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "audio.h"
#include "util.h"
#include "vgm.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef WM_MOUSELEAVE
#define WM_MOUSELEAVE 0x02A3
#endif

#define APP_TITLE       L"YM3812 — VGM-плеер"
#define APP_CLASS_NAME  L"Ym3812VgmPlayer"
#define APP_ICON_ID     101
#define MAX_TRACKS      512
#define TIMER_FRAME     1
#define FRAME_MS        33
#define FONT_COUNT      7

#define COL_BG          RGB(11, 13, 17)
#define COL_PANEL       RGB(21, 25, 32)
#define COL_PANEL2      RGB(28, 33, 42)
#define COL_PANEL3      RGB(36, 43, 54)
#define COL_BORDER      RGB(42, 50, 63)
#define COL_BORDER_HI   RGB(63, 76, 94)
#define COL_TEXT        RGB(233, 238, 246)
#define COL_MUTED       RGB(145, 157, 176)
#define COL_DIM         RGB(84, 95, 112)
#define COL_ACCENT      RGB(86, 184, 255)
#define COL_ACCENT_HI   RGB(130, 208, 255)
#define COL_ACCENT_LO   RGB(50, 128, 194)
#define COL_ON_ACCENT   RGB(7, 21, 33)
#define COL_AMBER       RGB(255, 189, 88)
#define COL_RED         RGB(255, 119, 119)
#define COL_GREEN       RGB(103, 222, 164)

enum {
    HIT_NONE = 0,
    HIT_OPEN,
    HIT_PLAY,
    HIT_STOP,
    HIT_LOOP,
    HIT_SEEK,
    HIT_VOLUME,
    HIT_TRACK
};

enum {
    FONT_LOGO = 0,
    FONT_TITLE,
    FONT_HEADING,
    FONT_BODY,
    FONT_SMALL,
    FONT_TINY,
    FONT_TIME
};

typedef struct {
    char    path[1024];
    wchar_t file[260];
    wchar_t title[256];
    double  duration;
    int     has_loop;
} Track;

typedef struct {
    RECT header;
    RECT logo;
    RECT pl_panel;
    RECT pl_header;
    RECT pl_list;
    RECT pl_footer;
    RECT pl_open;
    RECT info_panel;
    RECT scope_panel;
    RECT transport_panel;
    RECT btn_play;
    RECT btn_stop;
    RECT btn_loop;
    RECT btn_open;
    RECT seek;
    RECT seek_hit;
    RECT volume;
    RECT volume_hit;
    int  row_height;
    int  visible_rows;
} Layout;

static HWND        g_hwnd;
static vgm_player *g_player;
static int         g_audio_ok;
static wchar_t     g_audio_error[512];

static Track g_tracks[MAX_TRACKS];
static int   g_track_count;
static int   g_current = -1;
static int   g_selected = -1;
static int   g_scroll;

static vgm_metadata g_meta;
static vgm_info     g_info;
static int          g_loaded;
static wchar_t      g_status[512];

static float g_volume = 0.7f;
static int   g_seek_dragging;
static int   g_volume_dragging;
static double g_seek_preview;

static int g_hover;
static int g_hover_track = -1;

static int   g_dpi = 96;
static HFONT g_fonts[FONT_COUNT];
static Layout g_layout;

static HDC     g_back_dc;
static HBITMAP g_back_bmp;
static int     g_back_w;
static int     g_back_h;

static int S(int value)
{
    return MulDiv(value, g_dpi, 96);
}

static void set_rect(RECT *r, int left, int top, int right, int bottom)
{
    r->left = left;
    r->top = top;
    r->right = right;
    r->bottom = bottom;
}

static int rect_w(const RECT *r)
{
    return r->right - r->left;
}

static int rect_h(const RECT *r)
{
    return r->bottom - r->top;
}

static int rect_in(const RECT *r, int x, int y)
{
    return x >= r->left && x < r->right && y >= r->top && y < r->bottom;
}

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static void copy_wide(wchar_t *dst, size_t cap, const wchar_t *src)
{
    if (dst == NULL || cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = L'\0';
        return;
    }
    wcsncpy(dst, src, cap - 1u);
    dst[cap - 1u] = L'\0';
}

static void utf8_to_wide_buf(const char *src, wchar_t *dst, size_t cap)
{
    wchar_t *wide;

    if (dst == NULL || cap == 0u) {
        return;
    }
    dst[0] = L'\0';
    if (src == NULL || src[0] == '\0') {
        return;
    }
    wide = util_utf8_to_wide(src);
    if (wide != NULL) {
        copy_wide(dst, cap, wide);
        free(wide);
    }
}

static void file_basename(const char *path, wchar_t *out, size_t cap)
{
    const char *base = path;
    const char *p;

    for (p = path; *p != '\0'; p++) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
    }
    utf8_to_wide_buf(base, out, cap);
}

static void strip_extension(wchar_t *name)
{
    wchar_t *dot = wcsrchr(name, L'.');
    if (dot != NULL && dot != name) {
        *dot = L'\0';
    }
}

static void format_time(double seconds, wchar_t *out, size_t cap)
{
    int total;
    int h;
    int m;
    int s;

    if (out == NULL || cap == 0u) {
        return;
    }
    if (!(seconds >= 0.0) || seconds > 359999.0) {
        seconds = 0.0;
    }
    total = (int)(seconds + 0.5);
    h = total / 3600;
    m = (total / 60) % 60;
    s = total % 60;
    if (h > 0) {
        swprintf(out, cap, L"%d:%02d:%02d", h, m, s);
    } else {
        swprintf(out, cap, L"%d:%02d", m, s);
    }
}

static void fill_rect(HDC dc, const RECT *r, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    RECT rr = *r;

    FillRect(dc, &rr, brush);
    DeleteObject(brush);
}

static void fill_round(HDC dc, const RECT *r, int radius, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_NULL, 0, color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);

    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
}

static void frame_round(HDC dc, const RECT *r, int radius, COLORREF color)
{
    HBRUSH brush = (HBRUSH)GetStockObject(NULL_BRUSH);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);

    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

static void draw_line(HDC dc, int x1, int y1, int x2, int y2,
                      COLORREF color, int width)
{
    HPEN pen = CreatePen(PS_SOLID, width, color);
    HGDIOBJ old = SelectObject(dc, pen);

    MoveToEx(dc, x1, y1, NULL);
    LineTo(dc, x2, y2);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void draw_text(HDC dc, const wchar_t *text, RECT r, HFONT font,
                      COLORREF color, UINT format)
{
    HGDIOBJ old = SelectObject(dc, font);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, format | DT_NOPREFIX);
    SelectObject(dc, old);
}

static int text_width(HDC dc, const wchar_t *text, HFONT font)
{
    SIZE size;
    HGDIOBJ old = SelectObject(dc, font);

    if (!GetTextExtentPoint32W(dc, text, (int)wcslen(text), &size)) {
        size.cx = 0;
    }
    SelectObject(dc, old);
    return size.cx;
}

static void create_fonts(void)
{
    struct {
        int  points;
        int  weight;
        const wchar_t *face;
    } specs[FONT_COUNT] = {
        { 22, FW_BOLD,     L"Segoe UI" },
        { 21, FW_SEMIBOLD, L"Segoe UI" },
        { 14, FW_SEMIBOLD, L"Segoe UI" },
        { 11, FW_NORMAL,   L"Segoe UI" },
        {  9, FW_NORMAL,   L"Segoe UI" },
        {  8, FW_NORMAL,   L"Segoe UI" },
        { 12, FW_NORMAL,   L"Consolas" }
    };
    int i;

    for (i = 0; i < FONT_COUNT; i++) {
        if (g_fonts[i] != NULL) {
            DeleteObject(g_fonts[i]);
        }
        g_fonts[i] = CreateFontW(-MulDiv(specs[i].points, g_dpi, 72),
                                 0, 0, 0, specs[i].weight, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, specs[i].face);
    }
}

static UINT query_dpi(HWND hwnd)
{
    typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn fn;
    static int tried;
    HDC dc;
    UINT dpi = 96u;

    if (!tried) {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 != NULL) {
            fn = (GetDpiForWindowFn)(void *)GetProcAddress(user32,
                                                          "GetDpiForWindow");
        }
        tried = 1;
    }
    if (fn != NULL && hwnd != NULL) {
        UINT value = fn(hwnd);
        if (value >= 72u && value <= 480u) {
            return value;
        }
    }
    dc = GetDC(hwnd);
    if (dc != NULL) {
        int value = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(hwnd, dc);
        if (value >= 72 && value <= 480) {
            dpi = (UINT)value;
        }
    }
    return dpi;
}

static wchar_t g_disp_title[256];
static wchar_t g_disp_game[256];
static wchar_t g_disp_system[128];
static wchar_t g_disp_author[256];
static wchar_t g_disp_date[128];
static wchar_t g_disp_warning[256];

static void refresh_display_strings(void)
{
    utf8_to_wide_buf(g_meta.title, g_disp_title, 256u);
    utf8_to_wide_buf(g_meta.game, g_disp_game, 256u);
    utf8_to_wide_buf(g_meta.system, g_disp_system, 128u);
    utf8_to_wide_buf(g_meta.author, g_disp_author, 256u);
    utf8_to_wide_buf(g_meta.date, g_disp_date, 128u);
    utf8_to_wide_buf(g_info.warning, g_disp_warning, 256u);
    if (g_disp_title[0] == L'\0' && g_current >= 0
            && g_current < g_track_count) {
        copy_wide(g_disp_title, 256u, g_tracks[g_current].title);
    }
}

static void layout_update(void)
{
    RECT client;
    int pad;
    int header_h;
    int gap;
    int pl_w;
    int content_top;
    int content_bottom;
    int main_left;
    int main_right;
    int transport_h;
    int inner;

    if (g_hwnd == NULL) {
        return;
    }
    GetClientRect(g_hwnd, &client);
    pad = S(16);
    header_h = S(56);
    gap = S(12);
    pl_w = S(314);
    content_top = pad + header_h + gap;
    content_bottom = client.bottom - pad;

    set_rect(&g_layout.header, pad, pad, client.right - pad, pad + header_h);
    set_rect(&g_layout.logo, pad, pad + S(4), pad + S(48), pad + S(52));

    set_rect(&g_layout.pl_panel, pad, content_top, pad + pl_w, content_bottom);
    set_rect(&g_layout.pl_header, g_layout.pl_panel.left,
             g_layout.pl_panel.top,
             g_layout.pl_panel.right, g_layout.pl_panel.top + S(52));
    set_rect(&g_layout.pl_footer, g_layout.pl_panel.left,
             g_layout.pl_panel.bottom - S(40),
             g_layout.pl_panel.right, g_layout.pl_panel.bottom);
    set_rect(&g_layout.pl_list, g_layout.pl_panel.left + S(8),
             g_layout.pl_header.bottom,
             g_layout.pl_panel.right - S(8),
             g_layout.pl_footer.top);
    set_rect(&g_layout.pl_open, g_layout.pl_header.right - S(96),
             g_layout.pl_header.top + S(12),
             g_layout.pl_header.right - S(14),
             g_layout.pl_header.top + S(40));

    main_left = g_layout.pl_panel.right + gap;
    main_right = client.right - pad;
    set_rect(&g_layout.info_panel, main_left, content_top, main_right,
             content_top + S(138));
    transport_h = S(164);
    set_rect(&g_layout.transport_panel, main_left,
             content_bottom - transport_h, main_right, content_bottom);
    set_rect(&g_layout.scope_panel, main_left,
             g_layout.info_panel.bottom + gap, main_right,
             g_layout.transport_panel.top - gap);
    if (g_layout.scope_panel.bottom < g_layout.scope_panel.top + S(40)) {
        g_layout.scope_panel.bottom = g_layout.scope_panel.top + S(40);
    }

    inner = S(20);
    set_rect(&g_layout.seek, g_layout.transport_panel.left + inner,
             g_layout.transport_panel.top + S(37),
             g_layout.transport_panel.right - inner,
             g_layout.transport_panel.top + S(43));
    set_rect(&g_layout.seek_hit, g_layout.seek.left,
             g_layout.seek.top - S(13), g_layout.seek.right,
             g_layout.seek.bottom + S(13));

    set_rect(&g_layout.btn_play, g_layout.transport_panel.left + inner,
             g_layout.transport_panel.top + S(58),
             g_layout.transport_panel.left + inner + S(52),
             g_layout.transport_panel.top + S(110));
    set_rect(&g_layout.btn_stop, g_layout.btn_play.right + S(10),
             g_layout.transport_panel.top + S(64),
             g_layout.btn_play.right + S(10) + S(40),
             g_layout.transport_panel.top + S(104));
    set_rect(&g_layout.btn_loop, g_layout.btn_stop.right + S(10),
             g_layout.transport_panel.top + S(64),
             g_layout.btn_stop.right + S(10) + S(104),
             g_layout.transport_panel.top + S(104));
    set_rect(&g_layout.btn_open, g_layout.btn_loop.right + S(10),
             g_layout.transport_panel.top + S(64),
             g_layout.btn_loop.right + S(10) + S(112),
             g_layout.transport_panel.top + S(104));

    set_rect(&g_layout.volume,
             g_layout.transport_panel.right - inner - S(170),
             g_layout.transport_panel.top + S(84),
             g_layout.transport_panel.right - inner,
             g_layout.transport_panel.top + S(90));
    set_rect(&g_layout.volume_hit, g_layout.volume.left - S(6),
             g_layout.volume.top - S(22), g_layout.volume.right + S(6),
             g_layout.volume.bottom + S(16));

    g_layout.row_height = S(52);
    g_layout.visible_rows = rect_h(&g_layout.pl_list)
                          / g_layout.row_height;
}

static int hit_test(int x, int y, int *track_index)
{
    int index = -1;
    int kind = HIT_NONE;

    if (track_index != NULL) {
        *track_index = -1;
    }
    if (g_loaded && rect_in(&g_layout.seek_hit, x, y)) {
        return HIT_SEEK;
    }
    if (rect_in(&g_layout.volume_hit, x, y)) {
        return HIT_VOLUME;
    }
    if (rect_in(&g_layout.btn_play, x, y)) {
        return HIT_PLAY;
    }
    if (rect_in(&g_layout.btn_stop, x, y)) {
        return HIT_STOP;
    }
    if (rect_in(&g_layout.btn_loop, x, y) && g_loaded && g_info.has_loop) {
        return HIT_LOOP;
    }
    if (rect_in(&g_layout.btn_open, x, y)
            || rect_in(&g_layout.pl_open, x, y)) {
        return HIT_OPEN;
    }
    if (rect_in(&g_layout.pl_list, x, y) && g_track_count > 0) {
        int row = (y - g_layout.pl_list.top) / g_layout.row_height;
        index = g_scroll + row;
        if (index >= 0 && index < g_track_count) {
            kind = HIT_TRACK;
        }
    }
    if (track_index != NULL) {
        *track_index = index;
    }
    return kind;
}

static void draw_play_icon(HDC dc, const RECT *r, COLORREF color)
{
    POINT p[3];
    int cx = (r->left + r->right) / 2;
    int cy = (r->top + r->bottom) / 2;
    int w = rect_w(r);
    int h = rect_h(r);
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));

    p[0].x = cx - w / 7;
    p[0].y = cy - h / 4;
    p[1].x = cx + w / 5;
    p[1].y = cy;
    p[2].x = cx - w / 7;
    p[2].y = cy + h / 4;
    Polygon(dc, p, 3);

    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
}

static void draw_pause_icon(HDC dc, const RECT *r, COLORREF color)
{
    int cx = (r->left + r->right) / 2;
    int cy = (r->top + r->bottom) / 2;
    int w = rect_w(r);
    int h = rect_h(r);
    int bar_w = w / 8;
    int bar_h = h / 2;
    RECT a;
    RECT b;

    set_rect(&a, cx - w / 5 - bar_w / 2, cy - bar_h / 2,
             cx - w / 5 + bar_w / 2, cy + bar_h / 2);
    set_rect(&b, cx + w / 5 - bar_w / 2, cy - bar_h / 2,
             cx + w / 5 + bar_w / 2, cy + bar_h / 2);
    fill_round(dc, &a, S(2), color);
    fill_round(dc, &b, S(2), color);
}

static void draw_stop_icon(HDC dc, const RECT *r, COLORREF color)
{
    int cx = (r->left + r->right) / 2;
    int cy = (r->top + r->bottom) / 2;
    int half = rect_w(r) / 8;
    RECT box;

    set_rect(&box, cx - half, cy - half, cx + half, cy + half);
    fill_round(dc, &box, S(1), color);
}

static void draw_loop_icon(HDC dc, int cx, int cy, COLORREF color)
{
    HPEN pen = CreatePen(PS_SOLID, S(2), color);
    HGDIOBJ old = SelectObject(dc, pen);

    Arc(dc, cx - S(8), cy - S(7), cx + S(8), cy + S(7),
        cx + S(8), cy, cx - S(1), cy - S(7));
    Arc(dc, cx - S(8), cy - S(7), cx + S(8), cy + S(7),
        cx - S(8), cy, cx + S(1), cy + S(7));
    MoveToEx(dc, cx + S(5), cy - S(8), NULL);
    LineTo(dc, cx + S(9), cy - S(4));
    LineTo(dc, cx + S(5), cy - S(1));
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void draw_speaker_icon(HDC dc, int cx, int cy, COLORREF color)
{
    POINT p[6];
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    HPEN pen = CreatePen(PS_SOLID, S(1), color);
    HGDIOBJ old_pen2;

    p[0].x = cx - S(8);
    p[0].y = cy - S(3);
    p[1].x = cx - S(4);
    p[1].y = cy - S(3);
    p[2].x = cx + S(1);
    p[2].y = cy - S(7);
    p[3].x = cx + S(1);
    p[3].y = cy + S(7);
    p[4].x = cx - S(4);
    p[4].y = cy + S(3);
    p[5].x = cx - S(8);
    p[5].y = cy + S(3);
    Polygon(dc, p, 6);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);

    old_pen2 = SelectObject(dc, pen);
    Arc(dc, cx - S(1), cy - S(8), cx + S(10), cy + S(8),
        cx + S(6), cy - S(4), cx + S(6), cy + S(4));
    Arc(dc, cx + S(2), cy - S(11), cx + S(15), cy + S(11),
        cx + S(11), cy - S(7), cx + S(11), cy + S(7));
    SelectObject(dc, old_pen2);
    DeleteObject(pen);
}

static void draw_header(HDC dc)
{
    RECT logo;
    RECT title;
    RECT subtitle;
    RECT status;
    wchar_t status_text[128];
    int dot = S(4);
    int cx;

    logo = g_layout.logo;
    fill_round(dc, &logo, S(12), COL_ACCENT);
    set_rect(&logo, logo.left, logo.top, logo.right, logo.bottom);
    draw_text(dc, L"YM", logo, g_fonts[FONT_LOGO], COL_ON_ACCENT,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    set_rect(&title, g_layout.logo.right + S(14), g_layout.header.top + S(2),
             g_layout.header.left + S(220), g_layout.header.top + S(30));
    draw_text(dc, L"YM3812", title, g_fonts[FONT_TITLE], COL_TEXT,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    set_rect(&subtitle, g_layout.logo.right + S(15),
             g_layout.header.top + S(30),
             g_layout.header.left + S(320), g_layout.header.top + S(48));
    draw_text(dc, L"VGM-плеер · OPL2", subtitle, g_fonts[FONT_SMALL],
              COL_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (g_audio_ok) {
        copy_wide(status_text, 128u, L"Аудио готово");
    } else {
        copy_wide(status_text, 128u, L"Нет аудио");
    }
    set_rect(&status, g_layout.header.right - S(150),
             g_layout.header.top + S(12),
             g_layout.header.right, g_layout.header.top + S(34));
    cx = status.left;
    {
        HBRUSH brush = CreateSolidBrush(g_audio_ok ? COL_GREEN : COL_RED);
        HGDIOBJ old = SelectObject(dc, brush);
        HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        int cy = (status.top + status.bottom) / 2;
        Ellipse(dc, cx, cy - dot, cx + dot * 2, cy + dot);
        SelectObject(dc, old);
        SelectObject(dc, old_pen);
        DeleteObject(brush);
    }
    status.left += dot * 2 + S(8);
    draw_text(dc, status_text, status, g_fonts[FONT_SMALL],
              g_audio_ok ? COL_MUTED : COL_RED,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    draw_line(dc, g_layout.header.left, g_layout.header.bottom,
              g_layout.header.right, g_layout.header.bottom,
              COL_BORDER, 1);
}

static void draw_equalizer(HDC dc, int x, int cy, int active)
{
    static const int heights[3] = { 6, 12, 8 };
    int i;

    for (i = 0; i < 3; i++) {
        int h = S(heights[i]);
        int jitter = 0;
        if (active) {
            jitter = (int)((GetTickCount64() / 90u + (unsigned)i * 3u) % 7u);
            h = S(4 + (heights[i] + jitter) % 14);
        }
        fill_round(dc, &(RECT){ x + i * S(5), cy - h / 2,
                                x + i * S(5) + S(3), cy + h / 2 },
                   S(1), active ? COL_ACCENT : COL_DIM);
    }
}

static void draw_playlist(HDC dc)
{
    RECT panel = g_layout.pl_panel;
    RECT header = g_layout.pl_header;
    RECT open = g_layout.pl_open;
    RECT list = g_layout.pl_list;
    RECT footer = g_layout.pl_footer;
    wchar_t count_text[64];
    int playing = g_player != NULL && vgm_is_playing(g_player);
    int i;
    int content_h;
    int view_h;
    int max_scroll;

    fill_round(dc, &panel, S(14), COL_PANEL);
    frame_round(dc, &panel, S(14), COL_BORDER);

    set_rect(&header, header.left + S(18), header.top + S(9),
             header.right - S(104), header.top + S(26));
    draw_text(dc, L"ПЛЕЙЛИСТ", header, g_fonts[FONT_TINY], COL_MUTED,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (g_track_count == 1) {
        copy_wide(count_text, 64u, L"1 файл");
    } else {
        int mod100 = g_track_count % 100;
        int mod10 = g_track_count % 10;
        if (mod100 < 11 || mod100 > 14) {
            if (mod10 == 1) {
                swprintf(count_text, 64u, L"%d файл", g_track_count);
            } else if (mod10 >= 2 && mod10 <= 4) {
                swprintf(count_text, 64u, L"%d файла", g_track_count);
            } else {
                swprintf(count_text, 64u, L"%d файлов", g_track_count);
            }
        } else {
            swprintf(count_text, 64u, L"%d файлов", g_track_count);
        }
    }
    set_rect(&header, panel.left + S(18), header.top + S(27),
             panel.right - S(104), header.top + S(45));
    draw_text(dc, count_text, header, g_fonts[FONT_TINY], COL_DIM,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    fill_round(dc, &open, S(8), g_hover == HIT_OPEN ? COL_PANEL3 : COL_PANEL2);
    frame_round(dc, &open, S(8), COL_BORDER);
    draw_text(dc, L"Открыть", open, g_fonts[FONT_TINY],
              g_hover == HIT_OPEN ? COL_TEXT : COL_MUTED,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    draw_line(dc, panel.left, g_layout.pl_header.bottom,
              panel.right, g_layout.pl_header.bottom, COL_BORDER, 1);
    draw_line(dc, panel.left, g_layout.pl_footer.top,
              panel.right, g_layout.pl_footer.top, COL_BORDER, 1);

    if (g_track_count == 0) {
        RECT empty;
        int middle = (list.top + list.bottom) / 2;
        set_rect(&empty, list.left + S(20), middle - S(40),
                 list.right - S(20), middle - S(12));
        draw_text(dc, L"Пока пусто", empty, g_fonts[FONT_BODY], COL_MUTED,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        set_rect(&empty, list.left + S(24), middle - S(8),
                 list.right - S(24), middle + S(44));
        draw_text(dc, L"Перетащите сюда .vgm или .vgz\n"
                      L"либо нажмите «Открыть»",
                  empty, g_fonts[FONT_SMALL], COL_DIM,
                  DT_CENTER | DT_WORDBREAK);
    }

    content_h = g_track_count * g_layout.row_height;
    view_h = rect_h(&list);
    max_scroll = content_h > view_h
               ? (content_h - view_h + g_layout.row_height - 1)
                 / g_layout.row_height
               : 0;
    if (g_scroll > max_scroll) {
        g_scroll = max_scroll;
    }
    if (g_scroll < 0) {
        g_scroll = 0;
    }

    if (g_track_count > 0) {
        HRGN clip = CreateRectRgn(list.left, list.top,
                                  list.right, list.bottom);
        HRGN old_clip = CreateRectRgn(0, 0, 0, 0);
        int had_clip = GetClipRgn(dc, old_clip);
        int first = g_scroll;
        int last = g_scroll + g_layout.visible_rows + 1;

        SelectClipRgn(dc, clip);
        if (last > g_track_count) {
            last = g_track_count;
        }
        for (i = first; i < last; i++) {
            RECT row;
            RECT inner;
            wchar_t duration[32];
            wchar_t fallback[256];
            const wchar_t *title;
            COLORREF title_color;
            int y = list.top + (i - g_scroll) * g_layout.row_height;

            set_rect(&row, list.left + S(4), y + S(2),
                     list.right - S(4), y + g_layout.row_height - S(2));
            if (i == g_selected) {
                fill_round(dc, &row, S(8), COL_PANEL2);
                frame_round(dc, &row, S(8), COL_BORDER);
            } else if (i == g_current) {
                fill_round(dc, &row, S(8), COL_PANEL2);
            } else if (i == g_hover_track && g_hover == HIT_TRACK) {
                fill_round(dc, &row, S(8), RGB(25, 30, 38));
            }

            if (i == g_current) {
                RECT strip;
                set_rect(&strip, row.left, row.top + S(10),
                         row.left + S(3), row.bottom - S(10));
                fill_round(dc, &strip, S(1), COL_ACCENT);
            }

            copy_wide(fallback, 256u, g_tracks[i].title);
            if (fallback[0] == L'\0') {
                copy_wide(fallback, 256u, g_tracks[i].file);
                strip_extension(fallback);
            }
            title = fallback;
            title_color = (i == g_current) ? COL_TEXT
                        : (i == g_selected) ? COL_TEXT : COL_MUTED;

            if (i == g_current) {
                draw_equalizer(dc, list.left + S(16), row.top + S(18),
                               playing);
            } else {
                RECT idx;
                wchar_t num[16];
                set_rect(&idx, list.left + S(14), row.top + S(6),
                         list.left + S(38), row.top + S(30));
                swprintf(num, 16u, L"%d", i + 1);
                draw_text(dc, num, idx, g_fonts[FONT_TINY], COL_DIM,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            set_rect(&inner, list.left + S(42), row.top + S(7),
                     row.right - S(12), row.top + S(28));
            draw_text(dc, title, inner, g_fonts[FONT_SMALL], title_color,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE
                      | DT_END_ELLIPSIS);

            set_rect(&inner, list.left + S(42), row.top + S(27),
                     row.right - S(52), row.top + S(45));
            draw_text(dc, g_tracks[i].file, inner, g_fonts[FONT_TINY],
                      i == g_current ? COL_ACCENT_LO : COL_DIM,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE
                      | DT_END_ELLIPSIS);

            set_rect(&inner, row.right - S(58), row.top + S(7),
                     row.right - S(10), row.top + S(28));
            if (g_tracks[i].duration > 0.0) {
                format_time(g_tracks[i].duration, duration, 32u);
            } else {
                copy_wide(duration, 32u, L"--:--");
            }
            draw_text(dc, duration, inner, g_fonts[FONT_TINY], COL_DIM,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }

        SelectClipRgn(dc, had_clip == 1 ? old_clip : NULL);
        DeleteObject(old_clip);
        DeleteObject(clip);

        if (max_scroll > 0) {
            int track_x = panel.right - S(7);
            int track_top = list.top + S(2);
            int track_h = view_h - S(4);
            int thumb_h = track_h * g_layout.visible_rows
                        / (g_track_count > 0 ? g_track_count : 1);
            int thumb_y;
            if (thumb_h < S(28)) {
                thumb_h = S(28);
            }
            thumb_y = track_top + (track_h - thumb_h) * g_scroll
                    / (max_scroll > 0 ? max_scroll : 1);
            draw_line(dc, track_x, track_top, track_x, track_top + track_h,
                      COL_PANEL2, S(4));
            draw_line(dc, track_x, thumb_y, track_x, thumb_y + thumb_h,
                      COL_BORDER_HI, S(4));
        }
    }

    set_rect(&footer, footer.left + S(18), footer.top,
             footer.right - S(18), footer.bottom);
    draw_text(dc, L"Перетащите .vgm / .vgz", footer, g_fonts[FONT_TINY],
              COL_DIM, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void append_wide(wchar_t *dst, size_t cap, const wchar_t *src,
                        const wchar_t *separator)
{
    size_t len;
    size_t sep_len;

    if (dst == NULL || cap == 0u || src == NULL || src[0] == L'\0') {
        return;
    }
    len = wcslen(dst);
    if (len >= cap - 1u) {
        return;
    }
    if (len > 0u && separator != NULL) {
        sep_len = wcslen(separator);
        if (sep_len > cap - 1u - len) {
            sep_len = cap - 1u - len;
        }
        wmemcpy(dst + len, separator, sep_len);
        len += sep_len;
        dst[len] = L'\0';
    }
    copy_wide(dst + len, cap - len, src);
}

static int draw_badge(HDC dc, int x, int y, int max_right,
                      const wchar_t *text, COLORREF fg, COLORREF bg)
{
    int width;
    int height = S(23);
    RECT badge;

    if (text == NULL || text[0] == L'\0') {
        return x;
    }
    width = text_width(dc, text, g_fonts[FONT_TINY]) + S(20);
    if (x + width > max_right) {
        return x;
    }
    set_rect(&badge, x, y, x + width, y + height);
    fill_round(dc, &badge, S(7), bg);
    draw_text(dc, text, badge, g_fonts[FONT_TINY], fg,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    return x + width + S(7);
}

static void draw_info(HDC dc)
{
    RECT panel = g_layout.info_panel;
    RECT r;
    int left = panel.left + S(22);
    int right = panel.right - S(22);
    int top = panel.top + S(14);

    fill_round(dc, &panel, S(14), COL_PANEL);
    frame_round(dc, &panel, S(14), COL_BORDER);

    if (!g_loaded) {
        RECT hint;
        RECT water;
        set_rect(&r, left, panel.top + S(30), right - S(100),
                 panel.top + S(64));
        draw_text(dc, L"Файл не выбран", r, g_fonts[FONT_TITLE], COL_TEXT,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        set_rect(&hint, left, panel.top + S(68), right - S(80),
                 panel.top + S(112));
        draw_text(dc, L"Откройте VGM/VGZ-файл или перетащите его в окно.\n"
                      L"Поддерживаются один и два чипа YM3812.",
                  hint, g_fonts[FONT_SMALL], COL_MUTED,
                  DT_LEFT | DT_TOP | DT_WORDBREAK);
        set_rect(&water, right - S(170), panel.top + S(30),
                 right, panel.top + S(112));
        draw_text(dc, L"OPL2", water, g_fonts[FONT_LOGO], COL_PANEL3,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    {
        RECT title_rect;
        int title_right = right - S(132);
        set_rect(&title_rect, left, top, title_right, top + S(38));
        draw_text(dc, g_disp_title[0] ? g_disp_title : L"Без названия",
                  title_rect, g_fonts[FONT_TITLE], COL_TEXT,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        {
            wchar_t chip_label[64];
            int chip_x = right;
            int chip_w;
            if (g_info.chip_count > 1) {
                swprintf(chip_label, 64u, L"%d × YM3812", g_info.chip_count);
            } else {
                copy_wide(chip_label, 64u, L"YM3812");
            }
            chip_w = text_width(dc, chip_label, g_fonts[FONT_TINY]) + S(20);
            chip_x -= chip_w;
            draw_badge(dc, chip_x, top + S(4), right, chip_label,
                       COL_ACCENT, RGB(22, 45, 64));
        }
    }

    set_rect(&r, left, top + S(40), right - S(170), top + S(64));
    {
        const wchar_t *line = g_disp_game[0] ? g_disp_game
                            : (g_current >= 0 ? g_tracks[g_current].file
                                              : L"");
        draw_text(dc, line, r, g_fonts[FONT_BODY], COL_MUTED,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    {
        wchar_t meta[700];
        meta[0] = L'\0';
        append_wide(meta, 700u, g_disp_system, L"");
        append_wide(meta, 700u, g_disp_author, L" · ");
        append_wide(meta, 700u, g_disp_date, L" · ");
        if (meta[0] == L'\0') {
            copy_wide(meta, 700u, L"Неизвестный автор");
        }
        set_rect(&r, left, top + S(66), right, top + S(87));
        draw_text(dc, meta, r, g_fonts[FONT_SMALL], COL_DIM,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    {
        int x = left;
        int y = panel.top + S(101);
        int limit = right;
        wchar_t buf[128];
        wchar_t tbuf[64];
        unsigned mhz_whole = g_info.clock / 1000000u;
        unsigned mhz_frac = (g_info.clock % 1000000u) / 1000u;

        swprintf(buf, 128u, L"%u × YM3812", g_info.chip_count);
        x = draw_badge(dc, x, y, limit, buf, COL_TEXT, COL_PANEL3);
        swprintf(buf, 128u, L"%u,%03u МГц", mhz_whole, mhz_frac);
        x = draw_badge(dc, x, y, limit, buf, COL_MUTED, COL_PANEL2);
        format_time(g_info.duration, tbuf, 64u);
        swprintf(buf, 128u, L"%ls", tbuf);
        x = draw_badge(dc, x, y, limit, buf, COL_MUTED, COL_PANEL2);
        if (g_info.has_loop) {
            if (g_info.loop_start > 0.01) {
                format_time(g_info.loop_start, tbuf, 64u);
                swprintf(buf, 128u, L"цикл с %ls", tbuf);
            } else {
                copy_wide(buf, 128u, L"зациклен");
            }
            x = draw_badge(dc, x, y, limit, buf, COL_AMBER,
                           RGB(55, 43, 24));
        }
        if (g_disp_warning[0] != L'\0') {
            (void)x;
            draw_badge(dc, x, y, limit, g_disp_warning, COL_RED,
                       RGB(56, 30, 32));
        }
    }
}

static void draw_scope(HDC dc)
{
    RECT panel = g_layout.scope_panel;
    RECT graph;
    RECT label;
    RECT right_label;
    static POINT points[2048];
    static float samples[2048];
    int count;
    int i;
    int center;
    int amplitude;
    int playing = g_player != NULL && vgm_is_playing(g_player);
    int ended = g_player != NULL && g_loaded && vgm_is_ended(g_player);
    double position = g_loaded && g_player != NULL ? vgm_position(g_player) : 0.0;
    const wchar_t *status;
    COLORREF status_color;

    if (playing) {
        status = L"ВОСПРОИЗВЕДЕНИЕ";
        status_color = COL_GREEN;
    } else if (ended) {
        status = L"ЗАВЕРШЕНО";
        status_color = COL_AMBER;
    } else if (position > 0.001) {
        status = L"ПАУЗА";
        status_color = COL_AMBER;
    } else {
        status = L"ОСТАНОВЛЕНО";
        status_color = COL_DIM;
    }

    fill_round(dc, &panel, S(14), COL_PANEL);
    frame_round(dc, &panel, S(14), COL_BORDER);

    set_rect(&label, panel.left + S(20), panel.top + S(12),
             panel.left + S(230), panel.top + S(34));
    draw_text(dc, L"ОСЦИЛЛОГРАММА", label, g_fonts[FONT_TINY], COL_MUTED,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    set_rect(&right_label, panel.right - S(280), panel.top + S(12),
             panel.right - S(20), panel.top + S(34));
    if (g_loaded) {
        draw_text(dc, status, right_label, g_fonts[FONT_TINY],
                  status_color, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    } else {
        draw_text(dc, L"49716 Гц · 16 бит", right_label,
                  g_fonts[FONT_TINY], COL_DIM,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    set_rect(&graph, panel.left + S(18), panel.top + S(44),
             panel.right - S(18), panel.bottom - S(16));
    if (graph.bottom - graph.top < S(20)) {
        return;
    }
    fill_round(dc, &graph, S(8), COL_BG);

    center = (graph.top + graph.bottom) / 2;
    for (i = 1; i < 8; i++) {
        int x = graph.left + (graph.right - graph.left) * i / 8;
        draw_line(dc, x, graph.top + S(4), x, graph.bottom - S(4),
                  RGB(24, 29, 37), 1);
    }
    for (i = 1; i < 4; i++) {
        int y = graph.top + (graph.bottom - graph.top) * i / 4;
        draw_line(dc, graph.left + S(4), y, graph.right - S(4), y,
                  RGB(24, 29, 37), 1);
    }
    draw_line(dc, graph.left + S(4), center, graph.right - S(4), center,
              RGB(37, 45, 57), 1);

    if (!g_loaded) {
        RECT empty;
        int text_w;
        const wchar_t *hint = L"Загрузите VGM-файл";
        text_w = text_width(dc, hint, g_fonts[FONT_SMALL]) + S(30);
        set_rect(&empty, (graph.left + graph.right - text_w) / 2,
                 center - S(15),
                 (graph.left + graph.right + text_w) / 2,
                 center + S(15));
        fill_round(dc, &empty, S(7), COL_PANEL);
        frame_round(dc, &empty, S(7), COL_BORDER);
        draw_text(dc, hint, empty, g_fonts[FONT_SMALL], COL_DIM,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    count = graph.right - graph.left - S(12);
    if (count > 2048) {
        count = 2048;
    }
    if (count < 16) {
        return;
    }
    audio_copy_scope(samples, (size_t)count);
    amplitude = (graph.bottom - graph.top) * 44 / 100;
    for (i = 0; i < count; i++) {
        float v = samples[i] * 1.6f;
        int y;
        if (v > 1.0f) {
            v = 1.0f;
        } else if (v < -1.0f) {
            v = -1.0f;
        }
        y = center - (int)(v * (float)amplitude);
        points[i].x = graph.left + S(6) + i;
        points[i].y = y;
    }

    {
        HPEN glow = CreatePen(PS_SOLID, S(3), RGB(24, 67, 96));
        HPEN bright = CreatePen(PS_SOLID, 1, COL_ACCENT);
        HGDIOBJ old;
        old = SelectObject(dc, glow);
        Polyline(dc, points, count);
        old = SelectObject(dc, bright);
        Polyline(dc, points, count);
        SelectObject(dc, old);
        DeleteObject(glow);
        DeleteObject(bright);
    }
}

static void draw_transport(HDC dc)
{
    RECT panel = g_layout.transport_panel;
    RECT r;
    RECT seek = g_layout.seek;
    RECT button;
    double duration = g_loaded && g_player != NULL ? vgm_duration(g_player) : 0.0;
    double position = 0.0;
    double fraction = 0.0;
    wchar_t time_text[64];
    wchar_t total_text[64];
    int playing = g_player != NULL && vgm_is_playing(g_player);
    int loop_available = g_loaded && g_info.has_loop;
    int loop = loop_available && g_player != NULL && vgm_get_loop(g_player);
    int volume_percent = (int)(g_volume * 100.0f + 0.5f);
    int inner = S(20);
    int left = panel.left + inner;
    int right = panel.right - inner;

    fill_round(dc, &panel, S(14), COL_PANEL);
    frame_round(dc, &panel, S(14), COL_BORDER);

    if (g_loaded && g_player != NULL) {
        position = g_seek_dragging ? g_seek_preview : vgm_position(g_player);
    }
    if (duration < 0.0) {
        duration = 0.0;
    }
    if (position < 0.0) {
        position = 0.0;
    }
    if (position > duration) {
        position = duration;
    }
    if (duration > 0.0) {
        fraction = position / duration;
    }

    format_time(position, time_text, 64u);
    format_time(duration, total_text, 64u);

    set_rect(&r, left, panel.top + S(12), left + S(160), panel.top + S(30));
    draw_text(dc, time_text, r, g_fonts[FONT_TIME], COL_TEXT,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    set_rect(&r, right - S(160), panel.top + S(12), right,
             panel.top + S(30));
    draw_text(dc, total_text, r, g_fonts[FONT_TIME], COL_MUTED,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    fill_round(dc, &seek, S(3), COL_PANEL3);
    if (fraction > 0.0) {
        RECT progress = seek;
        progress.right = seek.left
                       + (int)((double)rect_w(&seek) * fraction + 0.5);
        if (progress.right > progress.left) {
            fill_round(dc, &progress, S(3), COL_ACCENT);
        }
    }
    if (g_info.has_loop && g_loaded && duration > 0.0
            && g_info.loop_start > 0.0 && g_info.loop_start < duration) {
        int x = seek.left
              + (int)((double)rect_w(&seek) * g_info.loop_start / duration);
        draw_line(dc, x, seek.top - S(4), x, seek.bottom + S(4),
                  COL_AMBER, S(1));
    }
    {
        int thumb_x = seek.left
                    + (int)((double)rect_w(&seek) * fraction + 0.5);
        int thumb_y = (seek.top + seek.bottom) / 2;
        RECT thumb;
        int radius = S(7);
        set_rect(&thumb, thumb_x - radius, thumb_y - radius,
                 thumb_x + radius, thumb_y + radius);
        fill_round(dc, &thumb, radius * 2, COL_TEXT);
    }

    button = g_layout.btn_play;
    {
        COLORREF bg = g_loaded ? COL_ACCENT : COL_PANEL3;
        COLORREF fg = g_loaded ? COL_ON_ACCENT : COL_DIM;
        if (g_hover == HIT_PLAY && g_loaded) {
            bg = COL_ACCENT_HI;
        }
        fill_round(dc, &button, rect_w(&button), bg);
        if (playing) {
            draw_pause_icon(dc, &button, fg);
        } else {
            draw_play_icon(dc, &button, fg);
        }
    }

    button = g_layout.btn_stop;
    fill_round(dc, &button, S(10),
               g_hover == HIT_STOP ? COL_PANEL3 : COL_PANEL2);
    frame_round(dc, &button, S(10),
                g_hover == HIT_STOP ? COL_BORDER_HI : COL_BORDER);
    draw_stop_icon(dc, &button, g_loaded ? COL_TEXT : COL_DIM);

    button = g_layout.btn_loop;
    fill_round(dc, &button, S(10),
               loop ? RGB(20, 45, 64)
                    : (loop_available && g_hover == HIT_LOOP
                       ? COL_PANEL3 : COL_PANEL2));
    frame_round(dc, &button, S(10),
                loop ? COL_ACCENT_LO
                     : (loop_available ? COL_BORDER : COL_PANEL2));
    draw_loop_icon(dc, button.left + S(19),
                   (button.top + button.bottom) / 2,
                   loop ? COL_ACCENT
                        : (loop_available ? COL_MUTED : COL_DIM));
    set_rect(&r, button.left + S(34), button.top,
             button.right - S(10), button.bottom);
    draw_text(dc, L"Цикл", r, g_fonts[FONT_SMALL],
              loop ? COL_ACCENT
                   : (loop_available ? COL_MUTED : COL_DIM),
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    button = g_layout.btn_open;
    fill_round(dc, &button, S(10),
               g_hover == HIT_OPEN ? COL_PANEL3 : COL_PANEL2);
    frame_round(dc, &button, S(10),
                g_hover == HIT_OPEN ? COL_BORDER_HI : COL_BORDER);
    {
        int cx = button.left + S(17);
        int cy = (button.top + button.bottom) / 2;
        draw_line(dc, cx - S(5), cy, cx + S(5), cy, COL_TEXT, S(1));
        draw_line(dc, cx, cy - S(5), cx, cy + S(5), COL_TEXT, S(1));
    }
    set_rect(&r, button.left + S(30), button.top,
             button.right - S(8), button.bottom);
    draw_text(dc, L"Открыть", r, g_fonts[FONT_SMALL], COL_TEXT,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    {
        RECT volume = g_layout.volume;
        RECT label;
        int speaker_cx = volume.left - S(26);
        int speaker_cy = (volume.top + volume.bottom) / 2;
        int vw = rect_w(&volume);
        int fill_w = (int)((float)vw * g_volume + 0.5f);
        RECT vfill = volume;
        wchar_t volume_text[64];

        draw_speaker_icon(dc, speaker_cx, speaker_cy, COL_MUTED);
        set_rect(&label, volume.left, panel.top + S(60), volume.right,
                 panel.top + S(80));
        swprintf(volume_text, 64u, L"Громкость · %d%%", volume_percent);
        draw_text(dc, volume_text, label, g_fonts[FONT_TINY], COL_MUTED,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        fill_round(dc, &volume, S(3), COL_PANEL3);
        if (fill_w > 0) {
            vfill.right = vfill.left + fill_w;
            if (vfill.right > vfill.left) {
                fill_round(dc, &vfill, S(3), COL_ACCENT_LO);
            }
        }
        {
            RECT thumb;
            int thumb_x = volume.left + fill_w;
            int thumb_y = (volume.top + volume.bottom) / 2;
            int radius = S(7);
            set_rect(&thumb, thumb_x - radius, thumb_y - radius,
                     thumb_x + radius, thumb_y + radius);
            fill_round(dc, &thumb, radius * 2, COL_TEXT);
        }
    }

    set_rect(&r, left, panel.bottom - S(27), right, panel.bottom - S(9));
    draw_text(dc, L"Пробел — пуск/пауза   ·   Ctrl+O — открыть   ·   "
                  L"← → — перемотка   ·   L — цикл   ·   Del — убрать",
              r, g_fonts[FONT_TINY], COL_DIM,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static int ensure_backbuffer(HDC window_dc, int width, int height)
{
    HBITMAP bitmap;

    if (width <= 0 || height <= 0) {
        return 0;
    }
    if (g_back_dc == NULL) {
        g_back_dc = CreateCompatibleDC(window_dc);
        if (g_back_dc == NULL) {
            return 0;
        }
    }
    if (g_back_bmp != NULL && width == g_back_w && height == g_back_h) {
        return 1;
    }
    bitmap = CreateCompatibleBitmap(window_dc, width, height);
    if (bitmap == NULL) {
        return 0;
    }
    SelectObject(g_back_dc, bitmap);
    if (g_back_bmp != NULL) {
        DeleteObject(g_back_bmp);
    }
    g_back_bmp = bitmap;
    g_back_w = width;
    g_back_h = height;
    return 1;
}

static void destroy_backbuffer(void)
{
    if (g_back_dc != NULL) {
        HBITMAP release = CreateCompatibleBitmap(g_back_dc, 1, 1);
        if (release != NULL) {
            SelectObject(g_back_dc, release);
        }
        DeleteDC(g_back_dc);
        g_back_dc = NULL;
        if (release != NULL) {
            DeleteObject(release);
        }
    }
    if (g_back_bmp != NULL) {
        DeleteObject(g_back_bmp);
        g_back_bmp = NULL;
    }
    g_back_w = 0;
    g_back_h = 0;
}

static void draw_scene(HDC dc, int width, int height)
{
    RECT full;

    set_rect(&full, 0, 0, width, height);
    fill_rect(dc, &full, COL_BG);
    draw_header(dc);
    draw_playlist(dc);
    draw_info(dc);
    draw_scope(dc);
    draw_transport(dc);
}

static void paint_window(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC window_dc = BeginPaint(hwnd, &ps);
    RECT client;
    HDC dc = window_dc;
    int width;
    int height;
    int using_back = 0;

    GetClientRect(hwnd, &client);
    width = client.right;
    height = client.bottom;
    if (width <= 0 || height <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }

    layout_update();
    if (ensure_backbuffer(window_dc, width, height)) {
        dc = g_back_dc;
        using_back = 1;
    }

    draw_scene(dc, width, height);

    if (using_back) {
        BitBlt(window_dc, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    }
    EndPaint(hwnd, &ps);
}

static int is_vgm_name(const wchar_t *name)
{
    size_t len = wcslen(name);

    if (len >= 4u && _wcsicmp(name + len - 4u, L".vgm") == 0) {
        return 1;
    }
    if (len >= 4u && _wcsicmp(name + len - 4u, L".vgz") == 0) {
        return 1;
    }
    return 0;
}

static int track_exists(const char *path)
{
    int i;
    for (i = 0; i < g_track_count; i++) {
        if (_stricmp(g_tracks[i].path, path) == 0) {
            return i;
        }
    }
    return -1;
}

static int status_from_index(int index)
{
    int max_scroll;

    if (index < 0 || index >= g_track_count) {
        return -1;
    }
    max_scroll = g_track_count - g_layout.visible_rows;
    if (max_scroll < 0) {
        max_scroll = 0;
    }
    if (index < g_scroll) {
        g_scroll = index;
    } else if (index >= g_scroll + g_layout.visible_rows) {
        g_scroll = index - g_layout.visible_rows + 1;
    }
    g_scroll = clamp_int(g_scroll, 0, max_scroll);
    return index;
}

static int add_track_path(const wchar_t *path)
{
    char *utf8;
    int index;
    size_t len;

    if (path == NULL || path[0] == L'\0') {
        return -1;
    }
    if (GetFileAttributesW(path) & FILE_ATTRIBUTE_DIRECTORY) {
        return -1;
    }
    if (!is_vgm_name(path)) {
        return -1;
    }
    utf8 = util_wide_to_utf8(path);
    if (utf8 == NULL) {
        return -1;
    }
    len = strlen(utf8);
    if (len == 0u || len >= sizeof(g_tracks[0].path)) {
        free(utf8);
        return -1;
    }
    index = track_exists(utf8);
    if (index >= 0) {
        free(utf8);
        return index;
    }
    if (g_track_count >= MAX_TRACKS) {
        free(utf8);
        return -1;
    }

    index = g_track_count;
    memset(&g_tracks[index], 0, sizeof(g_tracks[index]));
    memcpy(g_tracks[index].path, utf8, len + 1u);
    free(utf8);
    file_basename(g_tracks[index].path, g_tracks[index].file,
                  sizeof(g_tracks[index].file) / sizeof(wchar_t));
    copy_wide(g_tracks[index].title,
              sizeof(g_tracks[index].title) / sizeof(wchar_t),
              g_tracks[index].file);
    strip_extension(g_tracks[index].title);
    g_track_count++;
    status_from_index(index);
    if (g_selected < 0) {
        g_selected = index;
    }
    return index;
}

static void update_window_title(void)
{
    wchar_t title[512];

    if (g_loaded && g_disp_title[0] != L'\0') {
        swprintf(title, 512u, L"%ls — YM3812", g_disp_title);
        SetWindowTextW(g_hwnd, title);
    } else {
        SetWindowTextW(g_hwnd, APP_TITLE);
    }
}

static int load_track(int index, int autoplay)
{
    char error[512];
    HCURSOR old_cursor;
    int ok;

    if (index < 0 || index >= g_track_count || g_player == NULL) {
        return 0;
    }
    old_cursor = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    ok = vgm_load(g_player, g_tracks[index].path, error, sizeof(error));
    SetCursor(old_cursor);
    if (!ok) {
        utf8_to_wide_buf(error, g_status,
                         sizeof(g_status) / sizeof(g_status[0]));
        MessageBoxW(g_hwnd, g_status[0] ? g_status : L"Неизвестная ошибка.",
                    L"Не удалось открыть файл",
                    MB_OK | MB_ICONERROR);
        InvalidateRect(g_hwnd, NULL, FALSE);
        return 0;
    }

    g_loaded = 1;
    g_current = index;
    g_selected = index;
    vgm_get_metadata(g_player, &g_meta);
    vgm_get_info(g_player, &g_info);
    refresh_display_strings();
    if (g_meta.title[0] != '\0') {
        copy_wide(g_tracks[index].title,
                  sizeof(g_tracks[index].title) / sizeof(wchar_t),
                  g_disp_title);
    } else {
        copy_wide(g_tracks[index].title,
                  sizeof(g_tracks[index].title) / sizeof(wchar_t),
                  g_tracks[index].file);
        strip_extension(g_tracks[index].title);
    }
    g_tracks[index].duration = g_info.duration;
    g_tracks[index].has_loop = g_info.has_loop;
    status_from_index(index);
    update_window_title();
    if (autoplay) {
        vgm_play(g_player);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
    return 1;
}

static void clear_loaded_track(void)
{
    if (g_player != NULL) {
        vgm_stop(g_player);
        vgm_unload(g_player);
    }
    g_loaded = 0;
    g_current = -1;
    memset(&g_meta, 0, sizeof(g_meta));
    memset(&g_info, 0, sizeof(g_info));
    refresh_display_strings();
    update_window_title();
}

static void open_files_dialog(void)
{
    wchar_t buffer[65536];
    OPENFILENAMEW ofn;
    int first_index = -1;
    wchar_t *p;

    memset(buffer, 0, sizeof(buffer));
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"VGM-файлы (*.vgm;*.vgz)\0*.vgm;*.vgz\0"
                      L"Все файлы (*.*)\0*.*\0\0";
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = (DWORD)(sizeof(buffer) / sizeof(buffer[0]));
    ofn.lpstrTitle = L"Открыть VGM-файл";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST
              | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (!GetOpenFileNameW(&ofn)) {
        return;
    }

    p = buffer;
    if (p[0] != L'\0' && wcslen(p) + 1u
            < sizeof(buffer) / sizeof(buffer[0])
            && p[wcslen(p) + 1u] != L'\0') {
        wchar_t directory[1024];
        wchar_t *name;

        copy_wide(directory, 1024u, p);
        name = p + wcslen(p) + 1u;
        while (*name != L'\0') {
            wchar_t full[2048];
            int index;
            size_t dir_len = wcslen(directory);
            if (dir_len > 0u && (directory[dir_len - 1u] == L'\\'
                                 || directory[dir_len - 1u] == L'/')) {
                swprintf(full, 2048u, L"%ls%ls", directory, name);
            } else {
                swprintf(full, 2048u, L"%ls\\%ls", directory, name);
            }
            index = add_track_path(full);
            if (first_index < 0 && index >= 0) {
                first_index = index;
            }
            name += wcslen(name) + 1u;
        }
    } else if (p[0] != L'\0') {
        first_index = add_track_path(p);
    }

    if (first_index >= 0) {
        load_track(first_index, 1);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void add_dropped_files(HDROP drop)
{
    UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, NULL, 0u);
    UINT i;
    int first_index = -1;

    for (i = 0u; i < count; i++) {
        UINT length = DragQueryFileW(drop, i, NULL, 0u);
        wchar_t *path;
        int index;

        if (length == 0u || length > 32000u) {
            continue;
        }
        path = (wchar_t *)malloc(((size_t)length + 1u) * sizeof(wchar_t));
        if (path == NULL) {
            continue;
        }
        if (DragQueryFileW(drop, i, path, length + 1u) != 0u) {
            index = add_track_path(path);
            if (first_index < 0 && index >= 0) {
                first_index = index;
            }
        }
        free(path);
    }
    DragFinish(drop);

    if (first_index >= 0) {
        load_track(first_index, 1);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void action_play_pause(void)
{
    if (g_player == NULL) {
        return;
    }
    if (!g_loaded) {
        int index = g_selected;
        if (index < 0 && g_track_count > 0) {
            index = 0;
        }
        if (index >= 0) {
            load_track(index, 1);
        } else {
            open_files_dialog();
        }
        return;
    }
    if (g_selected >= 0 && g_selected != g_current) {
        load_track(g_selected, 1);
        return;
    }
    vgm_toggle_play(g_player);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void action_stop(void)
{
    if (g_player != NULL && g_loaded) {
        vgm_stop(g_player);
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void action_loop(void)
{
    if (g_player != NULL && g_loaded && g_info.has_loop) {
        vgm_set_loop(g_player, !vgm_get_loop(g_player));
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static double seek_fraction_from_x(int x)
{
    int width = rect_w(&g_layout.seek);
    double fraction;

    if (width <= 0) {
        return 0.0;
    }
    fraction = (double)(x - g_layout.seek.left) / (double)width;
    if (fraction < 0.0) {
        fraction = 0.0;
    }
    if (fraction > 1.0) {
        fraction = 1.0;
    }
    return fraction;
}

static void set_seek_preview_from_x(int x)
{
    double duration;

    if (g_player == NULL || !g_loaded) {
        return;
    }
    duration = vgm_duration(g_player);
    g_seek_preview = seek_fraction_from_x(x) * duration;
    if (g_seek_preview < 0.0) {
        g_seek_preview = 0.0;
    }
    if (g_seek_preview > duration) {
        g_seek_preview = duration;
    }
}

static void set_volume_from_x(int x)
{
    int width = rect_w(&g_layout.volume);
    float volume;

    if (width <= 0) {
        return;
    }
    volume = (float)(x - g_layout.volume.left) / (float)width;
    if (volume < 0.0f) {
        volume = 0.0f;
    }
    if (volume > 1.0f) {
        volume = 1.0f;
    }
    g_volume = volume;
    audio_set_volume(g_volume);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void seek_by(double delta)
{
    double duration;
    double position;

    if (g_player == NULL || !g_loaded) {
        return;
    }
    duration = vgm_duration(g_player);
    position = vgm_position(g_player) + delta;
    if (position < 0.0) {
        position = 0.0;
    }
    if (position > duration) {
        position = duration;
    }
    vgm_seek(g_player, position);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void change_volume(float delta)
{
    g_volume += delta;
    if (g_volume < 0.0f) {
        g_volume = 0.0f;
    }
    if (g_volume > 1.0f) {
        g_volume = 1.0f;
    }
    audio_set_volume(g_volume);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void remove_selected_track(void)
{
    int index = g_selected;
    int max_scroll;

    if (index < 0 || index >= g_track_count) {
        return;
    }
    if (index == g_current) {
        clear_loaded_track();
    }
    memmove(&g_tracks[index], &g_tracks[index + 1],
            (size_t)(g_track_count - index - 1) * sizeof(g_tracks[0]));
    g_track_count--;
    if (g_current > index) {
        g_current--;
    }
    if (g_selected > index) {
        g_selected--;
    } else if (g_selected == index) {
        g_selected = g_track_count > 0
                   ? clamp_int(index, 0, g_track_count - 1) : -1;
    }
    max_scroll = g_track_count > g_layout.visible_rows
               ? g_track_count - g_layout.visible_rows : 0;
    g_scroll = clamp_int(g_scroll, 0, max_scroll);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void scroll_playlist(int rows)
{
    int max_scroll = g_track_count - g_layout.visible_rows;

    if (max_scroll < 0) {
        max_scroll = 0;
    }
    g_scroll = clamp_int(g_scroll + rows, 0, max_scroll);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static int g_tracking_mouse;

static void update_hover(int x, int y)
{
    int track = -1;
    int hit = hit_test(x, y, &track);

    if (hit != g_hover || track != g_hover_track) {
        g_hover = hit;
        g_hover_track = track;
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
    if (!g_tracking_mouse) {
        TRACKMOUSEEVENT tme;
        memset(&tme, 0, sizeof(tme));
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = g_hwnd;
        if (TrackMouseEvent(&tme)) {
            g_tracking_mouse = 1;
        }
    }
}

static void handle_key(WPARAM key, LPARAM flags)
{
    (void)flags;
    switch (key) {
    case VK_SPACE:
        action_play_pause();
        break;
    case VK_LEFT:
        seek_by(-5.0);
        break;
    case VK_RIGHT:
        seek_by(5.0);
        break;
    case VK_UP:
        change_volume(0.05f);
        break;
    case VK_DOWN:
        change_volume(-0.05f);
        break;
    case VK_HOME:
        if (g_loaded) {
            vgm_seek(g_player, 0.0);
        }
        break;
    case VK_END:
        if (g_loaded) {
            vgm_seek(g_player, vgm_duration(g_player));
        }
        break;
    case VK_DELETE:
        remove_selected_track();
        break;
    case 'O':
        open_files_dialog();
        break;
    case 'L':
        action_loop();
        break;
    case 'S':
        action_stop();
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message,
                                    WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_CREATE:
        g_hwnd = hwnd;
        g_dpi = (int)query_dpi(hwnd);
        create_fonts();
        layout_update();
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, TIMER_FRAME, FRAME_MS, NULL);
        return 0;

    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) {
            layout_update();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_GETMINMAXINFO:
        {
            MINMAXINFO *info = (MINMAXINFO *)lparam;
            info->ptMinTrackSize.x = S(980);
            info->ptMinTrackSize.y = S(620);
        }
        return 0;

    case WM_DPICHANGED:
        {
            RECT *suggested = (RECT *)lparam;
            g_dpi = (int)HIWORD(wparam);
            create_fonts();
            layout_update();
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        paint_window(hwnd);
        return 0;

    case WM_PRINTCLIENT:
        {
            RECT client;
            GetClientRect(hwnd, &client);
            if (client.right > 0 && client.bottom > 0) {
                layout_update();
                draw_scene((HDC)wparam, client.right, client.bottom);
            }
        }
        return 0;

    case WM_TIMER:
        if (wparam == TIMER_FRAME && !IsIconic(hwnd)) {
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_MOUSEMOVE:
        {
            int x = (int)(short)LOWORD(lparam);
            int y = (int)(short)HIWORD(lparam);
            if (g_seek_dragging) {
                set_seek_preview_from_x(x);
                InvalidateRect(hwnd, NULL, FALSE);
            } else if (g_volume_dragging) {
                set_volume_from_x(x);
            } else {
                update_hover(x, y);
            }
        }
        return 0;

    case WM_MOUSELEAVE:
        g_tracking_mouse = 0;
        if (g_hover != HIT_NONE || g_hover_track != -1) {
            g_hover = HIT_NONE;
            g_hover_track = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            POINT pt;
            int track;
            int hit;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            hit = hit_test(pt.x, pt.y, &track);
            if (g_seek_dragging) {
                SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
            } else if (hit != HIT_NONE) {
                SetCursor(LoadCursorW(NULL, IDC_HAND));
            } else {
                SetCursor(LoadCursorW(NULL, IDC_ARROW));
            }
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
        {
            int x = (int)(short)LOWORD(lparam);
            int y = (int)(short)HIWORD(lparam);
            int track = -1;
            int hit;

            SetFocus(hwnd);
            hit = hit_test(x, y, &track);
            if (hit == HIT_SEEK) {
                g_seek_dragging = 1;
                SetCapture(hwnd);
                set_seek_preview_from_x(x);
                InvalidateRect(hwnd, NULL, FALSE);
            } else if (hit == HIT_VOLUME) {
                g_volume_dragging = 1;
                SetCapture(hwnd);
                set_volume_from_x(x);
            } else if (hit == HIT_TRACK) {
                if (track >= 0 && track < g_track_count) {
                    g_selected = track;
                    if (track != g_current) {
                        load_track(track, 1);
                    } else {
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                }
            } else if (hit == HIT_OPEN) {
                open_files_dialog();
            } else if (hit == HIT_PLAY) {
                action_play_pause();
            } else if (hit == HIT_STOP) {
                action_stop();
            } else if (hit == HIT_LOOP) {
                action_loop();
            }
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_seek_dragging) {
            g_seek_dragging = 0;
            ReleaseCapture();
            if (g_player != NULL && g_loaded) {
                vgm_seek(g_player, g_seek_preview);
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        if (g_volume_dragging) {
            g_volume_dragging = 0;
            ReleaseCapture();
        }
        return 0;

    case WM_CAPTURECHANGED:
        g_seek_dragging = 0;
        g_volume_dragging = 0;
        return 0;

    case WM_MOUSEWHEEL:
        {
            POINT pt;
            RECT client;
            int notches;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            GetClientRect(hwnd, &client);
            if (rect_in(&g_layout.pl_panel, pt.x, pt.y)) {
                notches = GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
                if (notches == 0) {
                    notches = GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? 1 : -1;
                }
                scroll_playlist(-notches * 3);
            }
        }
        return 0;

    case WM_KEYDOWN:
        handle_key(wparam, lparam);
        return 0;

    case WM_DROPFILES:
        add_dropped_files((HDROP)wparam);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_FRAME);
        destroy_backbuffer();
        audio_shutdown();
        if (g_player != NULL) {
            vgm_player_destroy(g_player);
            g_player = NULL;
        }
        {
            int i;
            for (i = 0; i < FONT_COUNT; i++) {
                if (g_fonts[i] != NULL) {
                    DeleteObject(g_fonts[i]);
                    g_fonts[i] = NULL;
                }
            }
        }
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line,
                   int show_command)
{
    WNDCLASSEXW wc;
    MSG msg;
    RECT work;
    RECT window_rect;
    int width = 1120;
    int height = 760;
    char audio_error[512];
    LPWSTR *argv;
    int argc = 0;
    int i;
    int first_file = -1;

    (void)previous;
    (void)command_line;

    {
        INITCOMMONCONTROLSEX controls;
        controls.dwSize = sizeof(controls);
        controls.dwICC = ICC_STANDARD_CLASSES;
        InitCommonControlsEx(&controls);
    }

    SetProcessDPIAware();
    g_dpi = (int)query_dpi(NULL);
    width = MulDiv(width, g_dpi, 96);
    height = MulDiv(height, g_dpi, 96);

    g_player = vgm_player_create();
    if (g_player == NULL) {
        MessageBoxW(NULL, L"Не удалось создать VGM-плеер (нехватка памяти).",
                    L"YM3812", MB_OK | MB_ICONERROR);
        return 1;
    }
    memset(&g_meta, 0, sizeof(g_meta));
    memset(&g_info, 0, sizeof(g_info));

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(APP_ICON_ID),
                                 IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    if (wc.hIcon == NULL) {
        wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    }
    wc.hIconSm = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(APP_ICON_ID),
                                   IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON),
                                   LR_DEFAULTCOLOR);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = APP_CLASS_NAME;

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"Не удалось зарегистрировать окно приложения.",
                    L"YM3812", MB_OK | MB_ICONERROR);
        vgm_player_destroy(g_player);
        g_player = NULL;
        return 1;
    }

    g_hwnd = CreateWindowExW(0, APP_CLASS_NAME, APP_TITLE,
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             width, height, NULL, NULL, instance, NULL);
    if (g_hwnd == NULL) {
        MessageBoxW(NULL, L"Не удалось создать окно приложения.",
                    L"YM3812", MB_OK | MB_ICONERROR);
        vgm_player_destroy(g_player);
        g_player = NULL;
        return 1;
    }

    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        GetWindowRect(g_hwnd, &window_rect);
        width = window_rect.right - window_rect.left;
        height = window_rect.bottom - window_rect.top;
        SetWindowPos(g_hwnd, NULL,
                     work.left + (work.right - work.left - width) / 2,
                     work.top + (work.bottom - work.top - height) / 2,
                     width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    g_audio_ok = audio_start(g_player, audio_error, sizeof(audio_error));
    if (!g_audio_ok) {
        utf8_to_wide_buf(audio_error, g_audio_error,
                         sizeof(g_audio_error) / sizeof(g_audio_error[0]));
    } else {
        audio_set_volume(g_volume);
    }

    ShowWindow(g_hwnd, show_command == 0 ? SW_SHOWNORMAL : show_command);
    UpdateWindow(g_hwnd);

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv != NULL) {
        for (i = 1; i < argc; i++) {
            int index = add_track_path(argv[i]);
            if (first_file < 0 && index >= 0) {
                first_file = index;
            }
        }
        LocalFree(argv);
    }
    if (first_file >= 0) {
        load_track(first_file, 1);
    }

    if (!g_audio_ok) {
        MessageBoxW(g_hwnd,
                    g_audio_error[0] ? g_audio_error
                                     : L"Не удалось запустить аудиоустройство.",
                    L"Аудио недоступно", MB_OK | MB_ICONWARNING);
    }

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

/* ---- End of part 6 --------------------------------------------------- */
