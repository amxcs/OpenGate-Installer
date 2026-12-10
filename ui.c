#include "ui.h"

#include <dmaKit.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <gsKit.h>
#include <kernel.h>
#include <libpad.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tamtypes.h>

#include "mc_ops.h"
#include "og_assets.h"
#include "pad.h"

#define FB_W 640
#define FB_H 448

/* GS CT32 pixel word on LE MIPS: R at byte 0, G at byte 1, B at byte 2, A at byte 3 */
#define C_RGBA(r, g, b) \
    (0xff000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
#define C_HEX(rgb) C_RGBA(((rgb) >> 16) & 0xffu, ((rgb) >> 8) & 0xffu, (rgb) & 0xffu)

#define COL_OUTER    C_HEX(0xe5e9f0)
#define COL_SHELL    C_HEX(0xf5f7fa)
#define COL_WHITE    C_HEX(0xffffff)
#define COL_FOOTER   C_HEX(0xf8fafc)
#define COL_LINE     C_HEX(0xd6dde8)
#define COL_SHADOW   C_HEX(0xd0d7e3)
#define COL_ACCENT   C_HEX(0x2563eb)
#define COL_SEL_BG   C_HEX(0xedf4ff)
#define COL_TEXT     C_HEX(0x111827)
#define COL_MUTED    C_HEX(0x5c687a)
#define COL_BADGE_BG C_HEX(0xe8edf5)
#define COL_BLUE_BG  C_HEX(0xdbeafe)
#define COL_BLUE_FG  C_HEX(0x1d4ed8)
#define COL_OK_BG    C_HEX(0xecf8f0)
#define COL_OK_BD    C_HEX(0x9bd3ae)
#define COL_OK_FG    C_HEX(0x15803d)
#define COL_WARN_BG  C_HEX(0xfef3c7)
#define COL_WARN_BD  C_HEX(0xf59e0b)
#define COL_WARN_FG  C_HEX(0xb45309)
#define COL_CRIT_BG  C_HEX(0xfdecec)
#define COL_CRIT_BD  C_HEX(0xfca5a5)
#define COL_CRIT_FG  C_HEX(0xdc2626)
#define COL_PURP_BG  C_HEX(0xf3e8ff)
#define COL_PURP_FG  C_HEX(0x7c3aed)

typedef enum {
    SCR_MENU = 0,
    SCR_CONFIRM,
    SCR_PROGRESS,
    SCR_RESULT,
    SCR_VERIFY
} screen_t;

typedef enum {
    ACT_FORMAT = 0,
    ACT_INSTALL = 1,
    ACT_VERIFY = 2
} action_t;

static GSGLOBAL *g_gs = NULL;
static GSTEXTURE g_tex;
static u32 *g_fb = NULL;

static FT_Library g_ft = NULL;
static FT_Face g_face_disp = NULL;
static FT_Face g_face_med = NULL;
static FT_Face g_face_semi = NULL;
static FT_Face g_face_mono = NULL;

static int g_slot = 0; /* 0 = MC0, 1 = MC1 */
static og_card_mode_t g_mode = OG_MODE_STANDARD;
static int g_sel = 0;  /* 0..2 */
static screen_t g_screen = SCR_MENU;
static action_t g_pending_act = ACT_FORMAT;

static og_card_info_t g_card;
static og_verify_report_t g_verify;

static int g_res_ok = 0;
static char g_res_title[64];
static char g_res_line1[128];
static char g_res_line2[128];

static int g_prog_pct = 0;
static char g_prog_title[64];
static char g_prog_step[96];

/* ---------- Pixel Drawing Helpers ---------- */

static inline uint32_t blend_px(uint32_t dst, uint32_t src, uint8_t a)
{
    if (a == 0) return dst;
    if (a == 255) return src;
    uint32_t sr = src & 0xffu, sg = (src >> 8) & 0xffu, sb = (src >> 16) & 0xffu;
    uint32_t dr = dst & 0xffu, dg = (dst >> 8) & 0xffu, db = (dst >> 16) & 0xffu;
    uint32_t ia = 255u - a;
    uint32_t rr = (sr * a + dr * ia + 127u) / 255u;
    uint32_t gg = (sg * a + dg * ia + 127u) / 255u;
    uint32_t bb = (sb * a + db * ia + 127u) / 255u;
    return C_RGBA(rr, gg, bb);
}

static inline void put_px(int x, int y, uint32_t col, uint8_t a)
{
    if (x < 0 || y < 0 || x >= FB_W || y >= FB_H) return;
    g_fb[y * FB_W + x] = blend_px(g_fb[y * FB_W + x], col, a);
}

static void fill_rect(int x, int y, int w, int h, uint32_t col)
{
    int x0 = (x < 0) ? 0 : x;
    int y0 = (y < 0) ? 0 : y;
    int x1 = (x + w > FB_W) ? FB_W : (x + w);
    int y1 = (y + h > FB_H) ? FB_H : (y + h);
    for (int py = y0; py < y1; py++) {
        u32 *row = g_fb + py * FB_W;
        for (int px = x0; px < x1; px++)
            row[px] = col;
    }
}

static void fill_rect_alpha(int x, int y, int w, int h, uint32_t col, uint8_t a)
{
    int x0 = (x < 0) ? 0 : x;
    int y0 = (y < 0) ? 0 : y;
    int x1 = (x + w > FB_W) ? FB_W : (x + w);
    int y1 = (y + h > FB_H) ? FB_H : (y + h);
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++)
            put_px(px, py, col, a);
    }
}

static int rrect_cov(int px, int py, int x, int y, int w, int h, int r)
{
    if (r <= 0) return 255;
    int cx, cy;
    if (px < x + r) cx = x + r;
    else if (px >= x + w - r) cx = x + w - r - 1;
    else return 255;

    if (py < y + r) cy = y + r;
    else if (py >= y + h - r) cy = y + h - r - 1;
    else return 255;

    int dx = px - cx;
    int dy = py - cy;
    int d2 = dx * dx + dy * dy;
    int r_out = r * r;
    int r_in = (r > 1) ? (r - 1) * (r - 1) : 0;
    if (d2 <= r_in) return 255;
    if (d2 > r_out) return 0;
    return 140;
}

static void fill_round_rect(int x, int y, int w, int h, int r, uint32_t col)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int py = y; py < y + h; py++) {
        for (int px = x; px < x + w; px++) {
            int a = rrect_cov(px, py, x, y, w, h, r);
            if (a > 0) put_px(px, py, col, (uint8_t)a);
        }
    }
}

static void stroke_round_rect(int x, int y, int w, int h, int r, int thick, uint32_t col)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int ix = x + thick, iy = y + thick;
    int iw = w - thick * 2, ih = h - thick * 2;
    int ir = (r > thick) ? (r - thick) : 0;

    for (int py = y; py < y + h; py++) {
        for (int px = x; px < x + w; px++) {
            int outer = rrect_cov(px, py, x, y, w, h, r);
            if (outer == 0) continue;
            int inner = 0;
            if (iw > 0 && ih > 0 && px >= ix && px < ix + iw && py >= iy && py < iy + ih)
                inner = rrect_cov(px, py, ix, iy, iw, ih, ir);
            int cov = outer - inner;
            if (cov > 0) put_px(px, py, col, (uint8_t)cov);
        }
    }
}

static void draw_circle(int cx, int cy, int r, uint32_t col)
{
    int r2 = r * r;
    int rin = (r > 1) ? (r - 1) * (r - 1) : 0;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= rin) put_px(cx + dx, cy + dy, col, 255);
            else if (d2 <= r2) put_px(cx + dx, cy + dy, col, 140);
        }
    }
}

static void draw_line_thick(int x0, int y0, int x1, int y1, int thick, uint32_t col)
{
    int steps = abs(x1 - x0);
    if (abs(y1 - y0) > steps) steps = abs(y1 - y0);
    if (steps == 0) steps = 1;
    int rad = (thick > 1) ? (thick / 2) : 0;
    for (int i = 0; i <= steps; i++) {
        int px = x0 + ((x1 - x0) * i) / steps;
        int py = y0 + ((y1 - y0) * i) / steps;
        for (int dy = -rad; dy <= rad; dy++)
            for (int dx = -rad; dx <= rad; dx++)
                put_px(px + dx, py + dy, col, 255);
    }
}

/* ---------- Font & Text Rendering ---------- */

static uint32_t utf8_next(const char **p)
{
    const uint8_t *s = (const uint8_t *)(*p);
    uint8_t c = s[0];
    if (c < 0x80u) {
        (*p)++;
        return c;
    }
    if ((c & 0xe0u) == 0xc0u && (s[1] & 0xc0u) == 0x80u) {
        (*p) += 2;
        return ((uint32_t)(c & 0x1fu) << 6) | (uint32_t)(s[1] & 0x3fu);
    }
    if ((c & 0xf0u) == 0xe0u && (s[1] & 0xc0u) == 0x80u && (s[2] & 0xc0u) == 0x80u) {
        (*p) += 3;
        return ((uint32_t)(c & 0x0fu) << 12) | ((uint32_t)(s[1] & 0x3fu) << 6) |
               (uint32_t)(s[2] & 0x3fu);
    }
    (*p)++;
    return '?';
}

static void draw_text(FT_Face face, int px_size, int x, int baseline_y, uint32_t col, const char *txt)
{
    if (!face || !txt) return;
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px_size);
    int pen_x = x;
    const char *p = txt;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == 0) break;
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) continue;
        FT_GlyphSlot g = face->glyph;
        FT_Bitmap *bm = &g->bitmap;
        int gx = pen_x + g->bitmap_left;
        int gy = baseline_y - g->bitmap_top;
        for (unsigned row = 0; row < bm->rows; row++) {
            const uint8_t *src = bm->buffer + row * (unsigned)bm->pitch;
            for (unsigned col_i = 0; col_i < bm->width; col_i++) {
                uint8_t a = src[col_i];
                if (a) put_px(gx + (int)col_i, gy + (int)row, col, a);
            }
        }
        pen_x += (int)(g->advance.x >> 6);
    }
}

static int measure_text(FT_Face face, int px_size, const char *txt)
{
    if (!face || !txt) return 0;
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px_size);
    int w = 0;
    const char *p = txt;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == 0) break;
        if (FT_Load_Char(face, cp, FT_LOAD_DEFAULT) != 0) continue;
        w += (int)(face->glyph->advance.x >> 6);
    }
    return w;
}

static void draw_text_centered(FT_Face face, int px_size, int cx, int baseline_y,
                               uint32_t col, const char *txt)
{
    int w = measure_text(face, px_size, txt);
    draw_text(face, px_size, cx - w / 2, baseline_y, col, txt);
}

static void draw_pill(int x, int y, int h, uint32_t bg, uint32_t fg, const char *txt)
{
    int tw = measure_text(g_face_semi, 10, txt);
    int w = tw + 14;
    fill_round_rect(x, y, w, h, h / 2, bg);
    draw_text(g_face_semi, 10, x + 7, y + h - 5, fg, txt);
}

static void draw_btn_icon(int x, int y, char type)
{
    uint32_t bg = COL_BLUE_BG, fg = COL_ACCENT;
    if (type == 'T') { bg = COL_OK_BG; fg = COL_OK_FG; }
    else if (type == 'S') { bg = COL_PURP_BG; fg = COL_PURP_FG; }
    else if (type == 'O') { bg = COL_CRIT_BG; fg = COL_CRIT_FG; }

    fill_round_rect(x, y, 18, 18, 5, bg);
    stroke_round_rect(x, y, 18, 18, 5, 1, COL_LINE);
    int cx = x + 9, cy = y + 9;
    if (type == 'X') {
        draw_line_thick(cx - 3, cy - 3, cx + 3, cy + 3, 2, fg);
        draw_line_thick(cx + 3, cy - 3, cx - 3, cy + 3, 2, fg);
    } else if (type == 'T') {
        draw_line_thick(cx, cy - 4, cx - 4, cy + 3, 1, fg);
        draw_line_thick(cx, cy - 4, cx + 4, cy + 3, 1, fg);
        draw_line_thick(cx - 4, cy + 3, cx + 4, cy + 3, 1, fg);
    } else if (type == 'S') {
        stroke_round_rect(cx - 4, cy - 4, 8, 8, 1, 1, fg);
    } else {
        /* Circle outline */
        for (int dy = -4; dy <= 4; dy++) {
            for (int dx = -4; dx <= 4; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 >= 8 && d2 <= 18) put_px(cx + dx, cy + dy, fg, 255);
            }
        }
    }
}

static void draw_header_logo(int x, int y)
{
    for (unsigned py = 0; py < OG_LOGO_H; py++) {
        for (unsigned px = 0; px < OG_LOGO_W; px++) {
            const unsigned char *p = og_logo_rgba + (py * OG_LOGO_W + px) * 4u;
            uint8_t a = p[3];
            if (a)
                put_px(x + (int)px, y + (int)py, C_RGBA(p[0], p[1], p[2]), a);
        }
    }
}

/* ---------- Common Shell & Screens ---------- */

static void draw_shell_frame(void)
{
    fill_rect(0, 0, FB_W, FB_H, COL_OUTER);

    /* Shell drop shadow & main light-gray shell */
    fill_round_rect(18, 14, 604, 424, 14, COL_SHADOW);
    fill_round_rect(18, 12, 604, 422, 14, COL_SHELL);
    stroke_round_rect(18, 12, 604, 422, 14, 1, COL_LINE);

    /* White header band */
    fill_round_rect(19, 13, 602, 64, 13, COL_WHITE);
    fill_rect(19, 64, 602, 13, COL_WHITE);
    fill_rect(19, 77, 602, 1, COL_LINE);

    draw_header_logo(34, 27);
    draw_text(g_face_disp, 19, 80, 42, COL_TEXT, "OPENGATE INSTALLER");
    draw_text(g_face_med, 10, 80, 58, COL_MUTED,
              "Memory Card Setup Utility \xc2\xb7 Standard 8 MB / 3rd-Party & Large");

    /* Top-right status pill */
    uint32_t pill_bg = COL_OK_BG, pill_bd = COL_OK_BD, pill_fg = COL_OK_FG;
    char l1[48], l2[48];
    const char *slot_lbl = (g_slot == 0) ? "MC0 (Slot 1)" : "MC1 (Slot 2)";
    const char *mode_lbl = (g_mode == OG_MODE_STANDARD) ? "Standard" : "3rd-Party";

    if (!g_card.present) {
        if (g_card.status == -90 || g_card.status == -11) {
            pill_bg = COL_WARN_BG; pill_bd = COL_WARN_BD; pill_fg = COL_WARN_FG;
            snprintf(l1, sizeof(l1), "%s \xc2\xb7 No MagicGate", slot_lbl);
            snprintf(l2, sizeof(l2), "Press Square for 3rd-Party mode");
        } else {
            pill_bg = COL_CRIT_BG; pill_bd = COL_CRIT_BD; pill_fg = COL_CRIT_FG;
            snprintf(l1, sizeof(l1), "%s \xc2\xb7 No Card", slot_lbl);
            snprintf(l2, sizeof(l2), "Insert card \xc2\xb7 Mode: %s", mode_lbl);
        }
    } else {
        const char *brand = g_card.auth_ok ? "Sony" : "3rd-Party";
        if (!g_card.auth_ok || g_card.size_mb > 8u) {
            pill_bg = COL_WARN_BG; pill_bd = COL_WARN_BD; pill_fg = COL_WARN_FG;
        }
        snprintf(l1, sizeof(l1), "%s \xc2\xb7 %s %lu MB",
                 slot_lbl, brand, (unsigned long)g_card.size_mb);
        snprintf(l2, sizeof(l2), "%lu pages \xc2\xb7 Mode: %s",
                 (unsigned long)g_card.total_pages, mode_lbl);
    }

    fill_round_rect(386, 25, 222, 40, 8, pill_bg);
    stroke_round_rect(386, 25, 222, 40, 8, 1, pill_bd);
    draw_circle(400, 38, 4, pill_fg);
    draw_text(g_face_semi, 11, 412, 42, COL_TEXT, l1);
    draw_text(g_face_med, 10, 412, 56, pill_fg, l2);

    /* Footer bar */
    fill_round_rect(19, 393, 602, 40, 13, COL_FOOTER);
    fill_rect(19, 393, 602, 12, COL_FOOTER);
    fill_rect(19, 392, 602, 1, COL_LINE);
}

static void draw_footer_menu(void)
{
    int fy = 404;
    draw_btn_icon(34, fy, 'X');
    draw_text(g_face_semi, 11, 58, fy + 13, COL_TEXT, "Select");

    draw_btn_icon(124, fy, 'T');
    draw_text(g_face_semi, 11, 148, fy + 13, COL_TEXT, "Switch Slot (MC0 / MC1)");

    draw_btn_icon(304, fy, 'S');
    draw_text(g_face_semi, 11, 328, fy + 13, COL_TEXT,
              (g_mode == OG_MODE_STANDARD) ? "Mode: Standard" : "Mode: 3rd-Party & Large");

    draw_btn_icon(492, fy, 'O');
    draw_text(g_face_semi, 11, 516, fy + 13, COL_TEXT, "Exit to OSDSYS");
}

static void draw_menu_screen(void)
{
    draw_shell_frame();
    draw_text(g_face_semi, 10, 38, 97, COL_MUTED, "SELECT AN ACTION");

    static const char *titles[3] = {
        "1. Clean Factory PS2 Format",
        "2. Install OpenGate",
        "3. Verify Card & Installation"
    };
    static const char *badges[3] = {
        "Recommended",
        "BOOT.ELF (wLE 4.80)",
        "Optional"
    };
    static const char *descs[3] = {
        "Restores the card to a clean factory PS2 state before installing OpenGate.",
        "Installs minimal bootloader only + wLE R3Z 4.80.",
        "Checks geometry, ECC support, and verifies OpenGate installation integrity."
    };

    for (int i = 0; i < 3; i++) {
        int cy = 107 + i * 92;
        int selected = (g_sel == i);

        fill_round_rect(38, cy + 2, 564, 82, 10, COL_SHADOW);
        fill_round_rect(38, cy, 564, 82, 10, selected ? COL_SEL_BG : COL_WHITE);
        stroke_round_rect(38, cy, 564, 82, 10, selected ? 2 : 1,
                          selected ? COL_ACCENT : COL_LINE);

        if (selected)
            fill_round_rect(44, cy + 10, 4, 62, 2, COL_ACCENT);

        /* Number circle */
        draw_circle(68, cy + 41, 13, selected ? COL_ACCENT : COL_BADGE_BG);
        char num[2] = { (char)('1' + i), '\0' };
        draw_text_centered(g_face_semi, 12, 68, cy + 45,
                           selected ? COL_WHITE : COL_MUTED, num);

        /* Title & Badge */
        draw_text(g_face_semi, 15, 96, cy + 34, COL_TEXT, titles[i]);
        int tw = measure_text(g_face_semi, 15, titles[i]);
        uint32_t bbg = (i == 2) ? COL_OK_BG : COL_BLUE_BG;
        uint32_t bfg = (i == 2) ? COL_OK_FG : COL_BLUE_FG;
        draw_pill(96 + tw + 12, cy + 18, 19, bbg, bfg, badges[i]);

        /* Description */
        draw_text(g_face_med, 11, 96, cy + 58, COL_MUTED, descs[i]);

        /* Chevron on selected card */
        if (selected)
            draw_text(g_face_semi, 16, 578, cy + 46, COL_ACCENT, ">");
    }

    draw_footer_menu();
}

static void draw_confirm_modal(void)
{
    draw_menu_screen();
    fill_rect_alpha(18, 12, 604, 422, COL_TEXT, 110);

    fill_round_rect(86, 118, 468, 214, 12, COL_SHADOW);
    fill_round_rect(86, 116, 468, 214, 12, COL_WHITE);
    stroke_round_rect(86, 116, 468, 214, 12, 1, COL_LINE);

    const char *slot_lbl = (g_slot == 0) ? "MC0 (Slot 1)" : "MC1 (Slot 2)";
    char line1[96], line2[96];

    if (g_pending_act == ACT_FORMAT) {
        draw_text(g_face_disp, 16, 112, 148, COL_TEXT, "CONFIRM CLEAN FACTORY FORMAT");
        snprintf(line1, sizeof(line1),
                 "Target: %s \xc2\xb7 %lu MB (%lu pages, %s)",
                 slot_lbl, (unsigned long)g_card.size_mb,
                 (unsigned long)g_card.total_pages,
                 g_card.auth_ok ? "Sony" : "3rd-Party");
        snprintf(line2, sizeof(line2),
                 "WARNING: All existing saves on %s will be erased!", slot_lbl);
        draw_text(g_face_med, 11, 112, 178, COL_TEXT, line1);
        draw_text(g_face_semi, 11, 112, 204, COL_CRIT_FG, line2);
        draw_text(g_face_med, 11, 112, 232, COL_MUTED,
                  "Writes a clean PS2 superblock, FAT, and root directory.");
    } else {
        draw_text(g_face_disp, 16, 112, 148, COL_TEXT, "CONFIRM OPENGATE INSTALLATION");
        snprintf(line1, sizeof(line1),
                 "Target: %s \xc2\xb7 %lu MB (%lu pages, %s)",
                 slot_lbl, (unsigned long)g_card.size_mb,
                 (unsigned long)g_card.total_pages,
                 g_card.auth_ok ? "Sony" : "3rd-Party");
        snprintf(line2, sizeof(line2),
                 "WARNING: All existing data on %s will be replaced!", slot_lbl);
        draw_text(g_face_med, 11, 112, 178, COL_TEXT, line1);
        draw_text(g_face_semi, 11, 112, 204, COL_CRIT_FG, line2);
        draw_text(g_face_med, 11, 112, 232, COL_MUTED,
                  "Installs OPENGATE + BOOT/BOOT.ELF (wLE R3Z 4.80) only.");
    }

    draw_btn_icon(112, 286, 'X');
    draw_text(g_face_semi, 12, 136, 299, COL_ACCENT, "Confirm & Proceed");
    draw_btn_icon(336, 286, 'O');
    draw_text(g_face_semi, 12, 360, 299, COL_TEXT, "Cancel");
}

static void draw_progress_screen(void)
{
    draw_shell_frame();

    fill_round_rect(64, 124, 512, 204, 12, COL_SHADOW);
    fill_round_rect(64, 122, 512, 204, 12, COL_WHITE);
    stroke_round_rect(64, 122, 512, 204, 12, 1, COL_LINE);

    draw_text(g_face_disp, 17, 94, 162, COL_TEXT, g_prog_title);
    draw_text(g_face_med, 11, 94, 192, COL_MUTED, g_prog_step);

    int bar_x = 94, bar_y = 218, bar_w = 452, bar_h = 20;
    fill_round_rect(bar_x, bar_y, bar_w, bar_h, 10, COL_BADGE_BG);
    int fill_w = (g_prog_pct * bar_w) / 100;
    if (fill_w > 0) {
        if (fill_w < 20) fill_w = 20;
        if (fill_w > bar_w) fill_w = bar_w;
        fill_round_rect(bar_x, bar_y, fill_w, bar_h, 10, COL_ACCENT);
    }

    char pct_buf[16];
    snprintf(pct_buf, sizeof(pct_buf), "%d%%", g_prog_pct);
    draw_text_centered(g_face_mono, 13, 320, 266, COL_TEXT, pct_buf);
    draw_text_centered(g_face_med, 10, 320, 296, COL_CRIT_FG,
                       "Do NOT remove the Memory Card or power off the console.");
}

static void draw_result_screen(void)
{
    draw_shell_frame();

    fill_round_rect(64, 114, 512, 232, 12, COL_SHADOW);
    fill_round_rect(64, 112, 512, 232, 12, COL_WHITE);
    stroke_round_rect(64, 112, 512, 232, 12, 1, COL_LINE);

    uint32_t c_bg = g_res_ok ? COL_OK_BG : COL_CRIT_BG;
    uint32_t c_fg = g_res_ok ? COL_OK_FG : COL_CRIT_FG;
    draw_circle(320, 158, 22, c_bg);
    if (g_res_ok) {
        draw_line_thick(311, 159, 317, 166, 3, c_fg);
        draw_line_thick(317, 166, 330, 150, 3, c_fg);
    } else {
        draw_line_thick(312, 150, 328, 166, 3, c_fg);
        draw_line_thick(328, 150, 312, 166, 3, c_fg);
    }

    draw_text_centered(g_face_disp, 17, 320, 206, COL_TEXT, g_res_title);
    draw_text_centered(g_face_med, 11, 320, 240, COL_MUTED, g_res_line1);
    draw_text_centered(g_face_med, 11, 320, 266, c_fg, g_res_line2);

    draw_btn_icon(246, 404, 'O');
    draw_text(g_face_semi, 11, 270, 417, COL_TEXT, "Return to Main Menu");
}

static void draw_verify_row(int y, const char *label, const char *detail,
                            const char *badge, uint32_t bbg, uint32_t bfg)
{
    draw_text(g_face_semi, 11, 54, y, COL_TEXT, label);
    draw_text(g_face_med, 10, 206, y, COL_MUTED, detail);
    int bw = measure_text(g_face_semi, 10, badge) + 14;
    draw_pill(584 - bw, y - 13, 18, bbg, bfg, badge);
    fill_rect(54, y + 6, 530, 1, COL_BADGE_BG);
}

static void draw_verify_screen(void)
{
    draw_shell_frame();

    fill_round_rect(38, 90, 564, 290, 10, COL_SHADOW);
    fill_round_rect(38, 88, 564, 290, 10, COL_WHITE);
    stroke_round_rect(38, 88, 564, 290, 10, 1, COL_LINE);

    draw_text(g_face_disp, 15, 54, 114, COL_TEXT, "CARD & INSTALLATION VERIFICATION");
    draw_text(g_face_med, 10, 54, 130,
              g_verify.overall_ok ? COL_OK_FG : COL_WARN_FG, g_verify.summary);

    char b1[64], b2[64], b3[64], b4[64], b5[64], b6[64], b7[112];
    snprintf(b1, sizeof(b1), "%lu MB \xc2\xb7 %lu pages \xc2\xb7 %lu pg/blk",
             (unsigned long)g_verify.info.size_mb,
             (unsigned long)g_verify.info.total_pages,
             (unsigned long)g_verify.info.block_size);
    draw_verify_row(156, "Geometry", b1,
                    g_verify.info.present ? "OK" : "FAIL",
                    g_verify.info.present ? COL_OK_BG : COL_CRIT_BG,
                    g_verify.info.present ? COL_OK_FG : COL_CRIT_FG);

    snprintf(b2, sizeof(b2), "%s \xc2\xb7 Flags 0x%02lX",
             g_verify.info.auth_ok ? "MagicGate Auth OK" : "No MagicGate Auth (3rd-Party)",
             (unsigned long)g_verify.info.flags);
    draw_verify_row(186, "Card Auth", b2,
                    g_verify.info.auth_ok ? "SONY" : "NO AUTH",
                    g_verify.info.auth_ok ? COL_OK_BG : COL_WARN_BG,
                    g_verify.info.auth_ok ? COL_OK_FG : COL_WARN_FG);

    snprintf(b3, sizeof(b3), "%s \xc2\xb7 %s \xc2\xb7 %d bad blk",
             g_verify.info.fs_valid ? g_verify.info.fs_version : "Unformatted",
             g_verify.sb_ecc_ok ? "ECC OK" : "ECC N/A",
             g_verify.info.bad_blocks);
    draw_verify_row(216, "PS2 Filesystem", b3,
                    (g_verify.info.fs_valid && g_verify.sb_ecc_ok) ? "OK" : "WARN",
                    (g_verify.info.fs_valid && g_verify.sb_ecc_ok) ? COL_OK_BG : COL_WARN_BG,
                    (g_verify.info.fs_valid && g_verify.sb_ecc_ok) ? COL_OK_FG : COL_WARN_FG);

    if (g_verify.boot_elf_found)
        snprintf(b4, sizeof(b4), "%lu bytes \xc2\xb7 %s",
                 (unsigned long)g_verify.boot_elf_size,
                 g_verify.boot_elf_crc_ok ? "wLaunchELF 4.80" : "Custom BOOT.ELF");
    else
        snprintf(b4, sizeof(b4), "Not found on card");
    draw_verify_row(246, "BOOT/BOOT.ELF", b4,
                    g_verify.boot_elf_crc_ok ? "4.80 OK" : (g_verify.boot_elf_found ? "CUSTOM" : "MISSING"),
                    g_verify.boot_elf_found ? (g_verify.boot_elf_crc_ok ? COL_OK_BG : COL_BLUE_BG) : COL_WARN_BG,
                    g_verify.boot_elf_found ? (g_verify.boot_elf_crc_ok ? COL_OK_FG : COL_BLUE_FG) : COL_WARN_FG);

    snprintf(b5, sizeof(b5), "Root records 10310..10311 %s",
             g_verify.iop_ok ? "verified" : "not present");
    draw_verify_row(276, "OPENGATE", b5,
                    g_verify.iop_ok ? "OK" : "MISSING",
                    g_verify.iop_ok ? COL_OK_BG : COL_WARN_BG,
                    g_verify.iop_ok ? COL_OK_FG : COL_WARN_FG);

    snprintf(b6, sizeof(b6), "Page 254 %s \xc2\xb7 Loader 15000..15290 %s",
             g_verify.desc_ok ? "OK" : "N/A",
             g_verify.loader_ok ? "OK" : "N/A");
    draw_verify_row(306, "Bootloader Core", b6,
                    (g_verify.desc_ok && g_verify.loader_ok) ? "OK" : "MISSING",
                    (g_verify.desc_ok && g_verify.loader_ok) ? COL_OK_BG : COL_WARN_BG,
                    (g_verify.desc_ok && g_verify.loader_ok) ? COL_OK_FG : COL_WARN_FG);

    if (g_verify.trigger_delta_ok) {
        snprintf(b7, sizeof(b7), "Page 201 delta 70 BA C5 active");
        draw_verify_row(336, "ECC Trigger", b7, "OK", COL_OK_BG, COL_OK_FG);
    } else {
        snprintf(b7, sizeof(b7), "No OpenGate trigger delta on page 201");
        draw_verify_row(336, "ECC Trigger", b7, "NONE", COL_BADGE_BG, COL_MUTED);
    }

    draw_btn_icon(242, 404, 'O');
    draw_text(g_face_semi, 11, 266, 417, COL_TEXT, "Return to Main Menu");
}

/* ---------- Display & Frame Presentation ---------- */

static void present_fb(int upload)
{
    if (upload) {
        FlushCache(0);
        gsKit_texture_upload(g_gs, &g_tex);
    }

    float y0 = (float)((g_gs->Height - FB_H) / 2);
    float y1 = y0 + (float)FB_H;

    gsKit_clear(g_gs, GS_SETREG_RGBAQ(0xe5, 0xe9, 0xf0, 0x80, 0x00));
    gsKit_prim_sprite_texture(
        g_gs, &g_tex,
        0.0f, y0, 0.0f, 0.0f,
        (float)FB_W, y1,
        (float)FB_W, (float)FB_H,
        1.0f,
        GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0x00)
    );
    gsKit_queue_exec(g_gs);
    gsKit_sync_flip(g_gs);
}

static void redraw_now(void)
{
    if (g_screen == SCR_MENU) draw_menu_screen();
    else if (g_screen == SCR_CONFIRM) draw_confirm_modal();
    else if (g_screen == SCR_PROGRESS) draw_progress_screen();
    else if (g_screen == SCR_RESULT) draw_result_screen();
    else if (g_screen == SCR_VERIFY) draw_verify_screen();
    present_fb(1);
}

static int g_last_prog_pct = -10;

static void progress_cb(int pct, const char *step, void *ctx)
{
    (void)ctx;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    g_prog_pct = pct;
    snprintf(g_prog_step, sizeof(g_prog_step), "%s", step ? step : "");
    if (pct == 0 || pct == 100 || pct - g_last_prog_pct >= 5 || g_last_prog_pct - pct >= 5) {
        g_last_prog_pct = pct;
        redraw_now();
    }
}

static void refresh_card_state(void)
{
    og_probe_card(g_slot, g_mode, &g_card);
}

static void run_action(action_t act)
{
    char err[128] = {0};
    const char *slot_lbl = (g_slot == 0) ? "MC0 (Slot 1)" : "MC1 (Slot 2)";

    if (act == ACT_FORMAT) {
        g_screen = SCR_PROGRESS;
        snprintf(g_prog_title, sizeof(g_prog_title), "CLEAN FACTORY PS2 FORMAT");
        progress_cb(0, "Starting factory format...", NULL);
        int r = og_format_factory(g_slot, g_mode, err, sizeof(err), progress_cb, NULL);
        refresh_card_state();
        g_screen = SCR_RESULT;
        g_res_ok = (r == 0);
        snprintf(g_res_title, sizeof(g_res_title),
                 r == 0 ? "FACTORY FORMAT COMPLETE" : "FACTORY FORMAT FAILED");
        if (r == 0) {
            snprintf(g_res_line1, sizeof(g_res_line1),
                     "%s restored to clean factory PS2 state (%lu MB).",
                     slot_lbl, (unsigned long)g_card.size_mb);
            snprintf(g_res_line2, sizeof(g_res_line2),
                     "Ready to run Step 2: Install OpenGate.");
        } else {
            snprintf(g_res_line1, sizeof(g_res_line1), "Could not format %s.", slot_lbl);
            snprintf(g_res_line2, sizeof(g_res_line2), "%s", err[0] ? err : "Write error.");
        }
    } else if (act == ACT_INSTALL) {
        g_screen = SCR_PROGRESS;
        snprintf(g_prog_title, sizeof(g_prog_title), "INSTALLING OPENGATE");
        progress_cb(0, "Preparing minimal OpenGate package...", NULL);
        int r = og_install_opengate(g_slot, g_mode, err, sizeof(err), progress_cb, NULL);
        refresh_card_state();
        g_screen = SCR_RESULT;
        g_res_ok = (r == 0);
        snprintf(g_res_title, sizeof(g_res_title),
                 r == 0 ? "OPENGATE INSTALLED" : "INSTALLATION FAILED");
        if (r == 0) {
            snprintf(g_res_line1, sizeof(g_res_line1),
                     "Installed OPENGATE + BOOT/BOOT.ELF (wLE 4.80) on %s.", slot_lbl);
            snprintf(g_res_line2, sizeof(g_res_line2),
                     "Cold-boot PS2 (BIOS 2.20 / 2.30, MC0 or MC1) to launch wLE 4.80.");
        } else {
            snprintf(g_res_line1, sizeof(g_res_line1), "OpenGate install did not complete.");
            snprintf(g_res_line2, sizeof(g_res_line2), "%s", err[0] ? err : "Install error.");
        }
    } else {
        g_screen = SCR_PROGRESS;
        snprintf(g_prog_title, sizeof(g_prog_title), "VERIFYING MEMORY CARD");
        progress_cb(0, "Inspecting card...", NULL);
        int r = og_verify_card(g_slot, g_mode, &g_verify, progress_cb, NULL);
        refresh_card_state();
        if (r < 0) {
            g_screen = SCR_RESULT;
            g_res_ok = 0;
            snprintf(g_res_title, sizeof(g_res_title), "VERIFICATION FAILED");
            snprintf(g_res_line1, sizeof(g_res_line1), "Unable to read %s.", slot_lbl);
            snprintf(g_res_line2, sizeof(g_res_line2), "%s", g_verify.summary);
        } else {
            g_screen = SCR_VERIFY;
        }
    }
    redraw_now();
}

int ui_init(void)
{
    g_fb = (u32 *)memalign(64, (size_t)FB_W * FB_H * sizeof(u32));
    if (!g_fb) return -1;
    memset(g_fb, 0, (size_t)FB_W * FB_H * sizeof(uint32_t));

    if (FT_Init_FreeType(&g_ft) != 0) return -2;
    if (FT_New_Memory_Face(g_ft, og_font_display, (FT_Long)og_font_display_len, 0, &g_face_disp) != 0) return -3;
    if (FT_New_Memory_Face(g_ft, og_font_sans_med, (FT_Long)og_font_sans_med_len, 0, &g_face_med) != 0) return -4;
    if (FT_New_Memory_Face(g_ft, og_font_sans_semi, (FT_Long)og_font_sans_semi_len, 0, &g_face_semi) != 0) return -5;
    if (FT_New_Memory_Face(g_ft, og_font_mono, (FT_Long)og_font_mono_len, 0, &g_face_mono) != 0) return -6;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    g_gs = gsKit_init_global();
    g_gs->Mode = GS_MODE_NTSC;
    g_gs->Interlace = GS_INTERLACED;
    g_gs->Field = GS_FIELD;
    g_gs->Width = 640;
    g_gs->Height = 448;
    g_gs->PSM = GS_PSM_CT24;
    g_gs->PSMZ = GS_PSMZ_16S;
    g_gs->ZBuffering = GS_SETTING_OFF;
    g_gs->DoubleBuffering = GS_SETTING_OFF;
    g_gs->PrimAlphaEnable = GS_SETTING_OFF;
    gsKit_init_screen(g_gs);
    gsKit_mode_switch(g_gs, GS_ONESHOT);

    memset(&g_tex, 0, sizeof(g_tex));
    g_tex.Width = FB_W;
    g_tex.Height = FB_H;
    g_tex.PSM = GS_PSM_CT32;
    g_tex.Filter = GS_FILTER_NEAREST;
    g_tex.Mem = g_fb;
    g_tex.Vram = gsKit_vram_alloc(g_gs, gsKit_texture_size(FB_W, FB_H, GS_PSM_CT32),
                                  GSKIT_ALLOC_USERBUFFER);

    refresh_card_state();
    redraw_now();
    return 0;
}

void ui_run(void)
{
    int poll_ticks = 0;

    while (1) {
        int btn = ReadCombinedPadStatus();

        if (g_screen == SCR_MENU) {
            if (btn & PAD_UP) {
                g_sel = (g_sel + 2) % 3;
                redraw_now();
            } else if (btn & PAD_DOWN) {
                g_sel = (g_sel + 1) % 3;
                redraw_now();
            } else if (btn & PAD_TRIANGLE) {
                g_slot = 1 - g_slot;
                refresh_card_state();
                redraw_now();
            } else if (btn & PAD_SQUARE) {
                g_mode = (g_mode == OG_MODE_STANDARD) ? OG_MODE_3RD_PARTY : OG_MODE_STANDARD;
                refresh_card_state();
                redraw_now();
            } else if (btn & PAD_START) {
                refresh_card_state();
                redraw_now();
            } else if (btn & PAD_CIRCLE) {
                break;
            } else if (btn & PAD_CROSS) {
                if (!g_card.present)
                    refresh_card_state();
                if (!g_card.present) {
                    g_screen = SCR_RESULT;
                    g_res_ok = 0;
                    snprintf(g_res_title, sizeof(g_res_title), "NO COMPATIBLE CARD DETECTED");
                    if (g_card.status == -90 || g_card.status == -11) {
                        snprintf(g_res_line1, sizeof(g_res_line1),
                                 "MagicGate auth failed on %s.",
                                 g_slot == 0 ? "MC0 (Slot 1)" : "MC1 (Slot 2)");
                        snprintf(g_res_line2, sizeof(g_res_line2),
                                 "Switch to 3rd-Party & Large mode with Square and retry.");
                    } else {
                        snprintf(g_res_line1, sizeof(g_res_line1),
                                 "Insert a PS2 Memory Card into %s.",
                                 g_slot == 0 ? "MC0 (Slot 1)" : "MC1 (Slot 2)");
                        snprintf(g_res_line2, sizeof(g_res_line2),
                                 "Probe code: %d", g_card.status);
                    }
                    redraw_now();
                } else if (g_sel == ACT_VERIFY) {
                    run_action(ACT_VERIFY);
                } else if (g_sel == ACT_INSTALL &&
                           ((g_card.block_size != 16u && g_card.block_size != 32u) ||
                            (g_card.total_pages != 16384u && g_card.total_pages != 32768u &&
                             g_card.total_pages != 65536u && g_card.total_pages != 131072u &&
                             g_card.total_pages != 262144u))) {
                    g_screen = SCR_RESULT;
                    g_res_ok = 0;
                    snprintf(g_res_title, sizeof(g_res_title), "UNSUPPORTED OPENGATE GEOMETRY");
                    snprintf(g_res_line1, sizeof(g_res_line1),
                             "Card is %lu MB (%lu pages, %lu pg/blk).",
                             (unsigned long)g_card.size_mb,
                             (unsigned long)g_card.total_pages,
                             (unsigned long)g_card.block_size);
                    snprintf(g_res_line2, sizeof(g_res_line2),
                             "Supported OpenGate sizes: 8 / 16 / 32 / 64 / 128 MB (16 or 32 pg/blk).");
                    redraw_now();
                } else {
                    g_pending_act = (action_t)g_sel;
                    g_screen = SCR_CONFIRM;
                    redraw_now();
                }
            } else if (!g_card.present) {
                /* Quietly auto-poll an empty slot every ~45 frames */
                if (++poll_ticks >= 45) {
                    poll_ticks = 0;
                    refresh_card_state();
                    if (g_card.present) redraw_now();
                }
            } else {
                poll_ticks = 0;
            }
        } else if (g_screen == SCR_CONFIRM) {
            if (btn & PAD_CROSS) {
                run_action(g_pending_act);
            } else if (btn & PAD_CIRCLE) {
                g_screen = SCR_MENU;
                redraw_now();
            }
        } else if (g_screen == SCR_RESULT) {
            if (btn & (PAD_CIRCLE | PAD_CROSS)) {
                g_screen = SCR_MENU;
                refresh_card_state();
                redraw_now();
            }
        } else if (g_screen == SCR_VERIFY) {
            if (btn & (PAD_CIRCLE | PAD_CROSS)) {
                g_screen = SCR_MENU;
                refresh_card_state();
                redraw_now();
            }
        }

        gsKit_vsync_wait();
    }
}

void ui_shutdown(void)
{
    if (g_face_disp) FT_Done_Face(g_face_disp);
    if (g_face_med) FT_Done_Face(g_face_med);
    if (g_face_semi) FT_Done_Face(g_face_semi);
    if (g_face_mono) FT_Done_Face(g_face_mono);
    if (g_ft) FT_Done_FreeType(g_ft);
    free(g_fb);
    g_fb = NULL;
}
