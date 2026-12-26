/* tools/hxemu.c -- hxemu's window: a board running, drawn with hxui, its
 * sound through hxmix.
 *
 *   hxemu [options] [FIRMWARE.hex|.elf]       (the board options hxemu-run takes)
 *     --selftest        run without waiting for anyone, check, and exit
 *     --time T          (with --selftest or --screenshot) how much simulated time
 *     --screenshot FILE save the window as a PNG after --time, and exit
 *     --max             start at full speed instead of real time
 *     --realtime        with --selftest: run in real time, with sound
 *     -q                no warnings from the emulator
 *
 * What it shows: the chip with every pin lit by its level, a card for each
 * part on the board (LEDs glow with their PWM brightness, buttons press under
 * the pointer, a BME280's temperature goes up and down, an analog input has a
 * slider, a buzzer shows its pitch and plays through the speakers), USART0's
 * console (click it and type), and the CPU's and every I/O register's value,
 * changes lit.
 *
 * Time: in real time, simulated time follows the wall clock; with sound on,
 * the sound card's clock leads (the buzzer's stream is kept about 80 ms
 * ahead), so what you hear is never cut up, only late by that much. At full
 * speed the emulation runs as fast as it can and the sound is off. If the host
 * can't keep up, simulated time simply goes slower and the status says so;
 * it never skips. */
#define _POSIX_C_SOURCE 200809L
#include "board/hxe_args.h"
#include "core/hxe_log.h"
#include "hxemu_font.h"
#include "hxui.h"
#include "hxu_audio.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- the look ---- */

#define C_BG       HXU_RGB(22, 25, 31)
#define C_PANEL    HXU_RGB(30, 34, 42)
#define C_CARD     HXU_RGB(40, 45, 56)
#define C_EDGE     HXU_RGB(58, 64, 78)
#define C_TEXT     HXU_RGB(222, 226, 235)
#define C_DIM      HXU_RGB(138, 146, 162)
#define C_FAINT    HXU_RGB(92, 100, 116)
#define C_HIGH     HXU_RGB(255, 112, 72)      /* a pin at 1 */
#define C_LOW      HXU_RGB(56, 92, 150)       /* a pin at 0 */
#define C_ACCENT   HXU_RGB(96, 170, 255)
#define C_PCB      HXU_RGB(18, 62, 48)
#define C_CHIP     HXU_RGB(24, 24, 28)

static const hxu_color part_colors[] = {
    HXU_RGB(255, 196, 64), HXU_RGB(120, 220, 140), HXU_RGB(200, 140, 255), HXU_RGB(255, 140, 180),
    HXU_RGB(100, 210, 230), HXU_RGB(240, 230, 120), HXU_RGB(255, 160, 100), HXU_RGB(160, 190, 255),
};

#define CON_LINES 400
#define CON_COLS  160
#define MAX_PARTS 24

typedef struct { struct app *a; const char *label; int action; bool hover, down; } button;
enum { ACT_RUN, ACT_RESET, ACT_SPEED, ACT_MINUS, ACT_PLUS };

typedef struct part {
    struct app    *app;
    hxe_board_dev *d;
    hxu_surface   *s, *minus, *plus;
    hxu_color      color;
    double         bright;          /* LED: this frame's brightness */
    bool           held;            /* button: under the pointer */
    int            lane;            /* buzzer: its hxmix stream, or -1 */
    hxe_audio_sink wav_sink;        /* buzzer: a WAV it was already writing */
} part;

typedef struct app {
    hxu           *ui;
    hxe_board     *b;
    hxu_font      *font;
    void          *font_bytes;
    hxu_unit       adv;             /* a character's advance at size 13 dp */
    bool           running, max_speed, selftest, realtime, sound_paused;
    double         wall_prev;
    double         sim_rate;        /* simulated seconds a wall second, lately */
    bool           behind;
    double         stat_wall;
    hxe_time       stat_sim;
    uint64_t       stat_instr;
    double         mips;
    char           con[CON_LINES][CON_COLS + 1];
    int            con_last, con_count, con_scroll;
    bool           con_dirty;
    hxu_surface   *toolbar, *board, *console, *regs, *btn_run, *btn_reset, *btn_speed;
    part           parts[MAX_PARTS];
    int            nparts;
    uint8_t        last_io[0x100];
    uint8_t        lit_io[0x100];   /* how lit a changed value is, fading */
    hxmix         *mix;
    uint32_t       rate;
    hxu_evt        ev_click;
    button         buttons[3 + 2 * MAX_PARTS];
    int            nbuttons;
    int            frames;
} app;

static double wall(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* ---- text: a system monospace font, else the 5x7 dots ---- */

static const char *font_paths[] = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf", "/usr/share/fonts/truetype/ubuntu/UbuntuMono-R.ttf",
    "C:/Windows/Fonts/consola.ttf", "C:/Windows/Fonts/cour.ttf", "/System/Library/Fonts/Menlo.ttc",
};

static void load_font(app *a) {
    const char *env = getenv("HXEMU_FONT");
    for (int i = -1; i < (int)(sizeof font_paths / sizeof font_paths[0]); i++) {
        const char *p = i < 0 ? env : font_paths[i];
        if (!p) continue;
        FILE *f = fopen(p, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        void *buf = n > 0 ? malloc((size_t)n) : NULL;
        if (buf && fread(buf, 1, (size_t)n, f) == (size_t)n) a->font = hxu_font_new(a->ui, buf, (size_t)n, 0);
        fclose(f);
        if (a->font) { a->font_bytes = buf; break; }
        free(buf);
    }
    if (a->font) a->adv = hxu_text_measure(a->font, HXU_DP(13), "M", 1).width;
    else a->adv = HXU_DP(13) * 6 / 8;
}

static hxu_unit text(app *a, hxu_canvas *c, hxu_unit size, hxu_unit x, hxu_unit base, const char *s, hxu_color color) {
    if (a->font) return hxu_draw_text(c, a->font, size, x, base, s, -1, color);
    hxu_unit p = size / 8, x0 = x;
    if (p < 1) p = 1;
    for (; *s; s++, x += 6 * p) {
        unsigned ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        const unsigned char *g = hxemu_font5x7[ch - 32];
        for (int col = 0; col < 5; col++)
            for (int row = 0; row < 7; row++)
                if (g[col] & (1 << row)) hxu_fill(c, (hxu_rect){ x + col * p, base - (7 - row) * p, p, p }, 0, color);
    }
    return x - x0;
}

static hxu_unit text_width(app *a, hxu_unit size, const char *s) {
    if (a->font) return hxu_text_measure(a->font, size, s, -1).width;
    hxu_unit p = size / 8;
    return (hxu_unit)strlen(s) * 6 * (p < 1 ? 1 : p);
}

static hxu_unit textf(app *a, hxu_canvas *c, hxu_unit size, hxu_unit x, hxu_unit base, hxu_color col, const char *fmt, ...)
    HXE_PRINTF(7, 8);
static hxu_unit textf(app *a, hxu_canvas *c, hxu_unit size, hxu_unit x, hxu_unit base, hxu_color col, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return text(a, c, size, x, base, buf, col);
}

/* ---- buttons in the toolbar and on cards ---- */


static void draw_button(hxu_surface *s, hxu_canvas *c) {
    button *bt = hxu_user(s);
    hxu_rect r = hxu_bounds(s);
    hxu_color bg = bt->down ? C_ACCENT : bt->hover ? C_EDGE : C_CARD;
    hxu_fill(c, r, HXU_DP(6), bg);
    const char *label = bt->label;
    if (bt->action == ACT_RUN) label = bt->a->running ? "Pause" : "Run";
    if (bt->action == ACT_SPEED) label = bt->a->max_speed ? "Full speed" : "Real time";
    hxu_unit w = text_width(bt->a, HXU_DP(13), label);
    text(bt->a, c, HXU_DP(13), (r.w - w) / 2, r.h / 2 + HXU_DP(5), label, bt->down ? C_BG : C_TEXT);
}

static int on_button(hxu_surface *s, hxu_event *e) {
    button *bt = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    switch (e->type) {
    case HXU_EV_ENTER: bt->hover = true; hxu_set_cursor(hxu_surface_ui(s), HXU_CURSOR_HAND); break;
    case HXU_EV_LEAVE: bt->hover = false; hxu_set_cursor(hxu_surface_ui(s), HXU_CURSOR_ARROW); break;
    case HXU_EV_POINTER_DOWN: bt->down = true; break;
    case HXU_EV_POINTER_UP:
        if (bt->down && bt->hover) hxu_emit(s, bt->a->ev_click, &bt->action, sizeof bt->action);
        bt->down = false;
        break;
    default: return 0;
    }
    hxu_invalidate(s);
    return 1;
}

static hxu_surface *add_button(app *a, hxu_surface *parent, const char *label, int action, hxu_anchor an,
                               hxu_unit l, hxu_unit t, hxu_unit r, hxu_unit b, void *user) {
    if (a->nbuttons == (int)(sizeof a->buttons / sizeof a->buttons[0])) return NULL;
    button *bt = &a->buttons[a->nbuttons++];
    *bt = (button){ .a = a, .label = label, .action = action };
    hxu_surface *s = hxu_surface_new(parent, &(hxu_surface_desc){ .name = label, .anchor = an, .l = l, .t = t, .r = r, .b = b,
                                                                  .draw = draw_button, .on = on_button, .user = bt });
    (void)user;
    return s;
}

/* ---- the console: USART0 ---- */

static void con_byte(void *ctx, uint8_t byte, hxe_time t) {
    (void)t;
    app *a = ctx;
    if (!a->con_count) a->con_count = 1;
    char *line = a->con[a->con_last];
    if (byte == '\n') {
        a->con_last = (a->con_last + 1) % CON_LINES;
        a->con[a->con_last][0] = 0;
        if (a->con_count < CON_LINES) a->con_count++;
    } else if (byte == '\r') {
        /* the next \n ends the line; a lone \r doesn't clear it */
    } else {
        size_t n = strlen(line);
        if (n == CON_COLS) { con_byte(ctx, '\n', t); line = a->con[a->con_last]; n = 0; }
        line[n] = byte >= 32 && byte < 127 ? (char)byte : '.';
        line[n + 1] = 0;
    }
    a->con_dirty = true;
}

static void draw_console(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect r = hxu_bounds(s);
    bool focus = hxu_focused(a->ui) == s;
    hxu_fill(c, r, HXU_DP(8), C_PANEL);
    hxu_stroke(c, r, HXU_DP(8), HXU_DP(1), focus ? C_ACCENT : C_EDGE);
    text(a, c, HXU_DP(12), HXU_DP(12), HXU_DP(20), focus ? "USART0  (typing goes to the chip)" : "USART0  (click to type)", C_DIM);
    hxu_unit lh = HXU_DP(17), top = HXU_DP(30), bottom = r.h - HXU_DP(8);
    int rows = (int)((bottom - top) / lh);
    if (rows < 1) return;
    int shown = a->con_count < rows ? a->con_count : rows;
    if (a->con_scroll > a->con_count - shown) a->con_scroll = a->con_count - shown;
    if (a->con_scroll < 0) a->con_scroll = 0;
    for (int i = 0; i < shown; i++) {
        int back = a->con_scroll + (shown - 1 - i);
        int idx = ((a->con_last - back) % CON_LINES + CON_LINES) % CON_LINES;
        text(a, c, HXU_DP(13), HXU_DP(12), top + lh * (i + 1) - HXU_DP(4), a->con[idx], C_TEXT);
    }
}

static int on_console(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->type == HXU_EV_TEXT) {
        hxu_text *t = e->data;
        hxe_term_send(&a->b->console, (const uint8_t *)t->utf8, (unsigned)strlen(t->utf8));
        return 1;
    }
    if (e->type == HXU_EV_KEY_DOWN) {
        hxu_key *k = e->data;
        uint8_t ch = k->key == HXU_KEY_ENTER ? '\n' : k->key == HXU_KEY_BACKSPACE ? 8 : k->key == HXU_KEY_TAB ? 9 : 0;
        if (ch) { hxe_term_send(&a->b->console, &ch, 1); return 1; }
    }
    if (e->type == HXU_EV_WHEEL) {
        hxu_pointer *p = e->data;
        a->con_scroll -= p->wheel_y / 40;
        hxu_invalidate(s);
        return 1;
    }
    if (e->type == HXU_EV_FOCUS || e->type == HXU_EV_BLUR) { hxu_invalidate(s); return 0; }
    return 0;
}

/* ---- registers ---- */

static void draw_regs(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect r = hxu_bounds(s);
    hxe_m328p *m = a->b->chip;
    hxe_avr *cpu = &m->cpu;
    hxu_fill(c, r, HXU_DP(8), C_PANEL);
    hxu_unit x = HXU_DP(12), y = HXU_DP(22);
    static const char *states[] = { "running", "asleep", "stopped" };
    textf(a, c, HXU_DP(13), x, y, C_TEXT, "PC %05X   SP %04X   %s", (unsigned)cpu->pc * 2, cpu->sp, states[cpu->state]);
    hxu_unit sx = x + text_width(a, HXU_DP(13), "PC 00000   SP 0000   stopped  ") + HXU_DP(16);
    const char *flags = "ITHSVNZC";
    for (int i = 0; i < 8; i++) {
        char f[2] = { flags[i], 0 };
        text(a, c, HXU_DP(13), sx + a->adv * i, y, f, (cpu->sreg & (0x80 >> i)) ? C_HIGH : C_FAINT);
    }
    y += HXU_DP(18);
    textf(a, c, HXU_DP(12), x, y, C_DIM, "%llu cycles, %llu instructions", (unsigned long long)cpu->cycles,
          (unsigned long long)cpu->instructions);
    y += HXU_DP(10);
    /* every named I/O register, in columns */
    hxu_unit colw = HXU_DP(118), lh = HXU_DP(15);
    int cols = (int)((r.w - 2 * x) / colw);
    if (cols < 1) cols = 1;
    int n = 0;
    hxe_access acc = { .kind = HXE_ACC_DEBUG, .debug = true };
    for (unsigned addr = 0x20; addr < 0x100; addr++) {
        const hxe_io_slot *slot = hxe_space_slot(&m->data, addr);
        if (!slot || !slot->name || !slot->rd) continue;
        uint8_t v = hxe_read8(&m->data, addr, &acc);
        if (v != a->last_io[addr]) { a->lit_io[addr] = 255; a->last_io[addr] = v; }
        hxu_unit cx = x + colw * (n % cols), cy = y + lh * (n / cols + 1);
        if (cy > r.h - HXU_DP(6)) break;
        text(a, c, HXU_DP(12), cx, cy, slot->name, C_DIM);
        uint8_t lit = a->lit_io[addr];
        hxu_color vc = HXU_RGB(222 + (255 - 222) * lit / 255, 226 - (226 - 150) * lit / 255, 235 - (235 - 90) * lit / 255);
        textf(a, c, HXU_DP(12), cx + HXU_DP(64), cy, lit ? vc : C_TEXT, "%02X", v);
        n++;
    }
}

/* ---- the board: the chip and its parts ---- */

/* the DIP-28 package, pin 1 top left, counter-clockwise */
static const char *dip28[28] = {
    "PC6", "PD0", "PD1", "PD2", "PD3", "PD4", "VCC", "GND", "PB6", "PB7", "PD5", "PD6", "PD7", "PB0",
    "PB1", "PB2", "PB3", "PB4", "PB5", "AVCC", "AREF", "GND", "PC0", "PC1", "PC2", "PC3", "PC4", "PC5",
};
static const char *uno_name(const char *pin) {
    static const char *map[][2] = { { "PD0", "D0" }, { "PD1", "D1" }, { "PD2", "D2" }, { "PD3", "D3" }, { "PD4", "D4" },
        { "PD5", "D5" }, { "PD6", "D6" }, { "PD7", "D7" }, { "PB0", "D8" }, { "PB1", "D9" }, { "PB2", "D10" },
        { "PB3", "D11" }, { "PB4", "D12" }, { "PB5", "D13" }, { "PC0", "A0" }, { "PC1", "A1" }, { "PC2", "A2" },
        { "PC3", "A3" }, { "PC4", "A4" }, { "PC5", "A5" }, { "PC6", "RESET" }, { "PB6", "XTAL1" }, { "PB7", "XTAL2" } };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (!strcmp(map[i][0], pin)) return map[i][1];
    return "";
}

#define PIN_PITCH HXU_DP(25)
#define CHIP_X    HXU_DP(118)
#define CHIP_W    HXU_DP(110)
#define CHIP_Y    HXU_DP(56)
#define CARD_X    HXU_DP(372)
#define CARD_W    HXU_DP(236)
#define CARD_H    HXU_DP(66)

static part *part_on(app *a, const hxe_net *n) {
    for (int i = 0; i < a->nparts; i++) if (a->parts[i].d->net == n && n) return &a->parts[i];
    return NULL;
}

static void draw_board(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect r = hxu_bounds(s);
    hxu_fill(c, r, HXU_DP(8), C_PCB);
    textf(a, c, HXU_DP(13), HXU_DP(14), HXU_DP(24), HXU_RGBA(255, 255, 255, 170), "%s  ATmega328P  %.0f MHz",
          a->b->chip_name, 1e15 / (double)a->b->chip->cpu.period / 1e6);
    hxu_rect body = { CHIP_X, CHIP_Y, CHIP_W, PIN_PITCH * 14 + HXU_DP(10) };
    hxu_shadow(c, body, HXU_DP(4), HXU_DP(10), HXU_RGBA(0, 0, 0, 140));
    hxu_fill(c, body, HXU_DP(4), C_CHIP);
    hxu_fill_ellipse(c, (hxu_rect){ CHIP_X + CHIP_W / 2 - HXU_DP(9), CHIP_Y - HXU_DP(9), HXU_DP(18), HXU_DP(18) }, C_PCB);
    hxu_canvas_turn(c, CHIP_X + CHIP_W / 2, CHIP_Y + body.h / 2, -1.5707963f, 1.0f);
    hxu_unit tw = text_width(a, HXU_DP(15), "ATMEGA328P");
    text(a, c, HXU_DP(15), CHIP_X + CHIP_W / 2 - tw / 2, CHIP_Y + body.h / 2 + HXU_DP(5), "ATMEGA328P", HXU_RGB(170, 170, 178));
    hxu_canvas_unturn(c);
    for (int i = 0; i < 28; i++) {
        bool left = i < 14;
        int row = left ? i : 27 - i;
        hxu_unit y = CHIP_Y + HXU_DP(5) + PIN_PITCH * row + PIN_PITCH / 2;
        hxu_unit lx = left ? CHIP_X - HXU_DP(16) : CHIP_X + CHIP_W;
        hxe_net *n = hxe_m328p_pin(a->b->chip, dip28[i]);
        hxu_color pc = HXU_RGB(150, 150, 156);
        if (!strcmp(dip28[i], "VCC") || !strcmp(dip28[i], "AVCC")) pc = HXU_RGB(200, 80, 70);
        else if (!strcmp(dip28[i], "GND")) pc = HXU_RGB(70, 70, 80);
        hxu_rect leg = { lx, y - HXU_DP(5), HXU_DP(16), HXU_DP(10) };
        hxu_fill(c, leg, HXU_DP(2), pc);
        if (n) {
            hxe_level lv = hxe_net_level(n);
            hxu_rect dot = { lx + HXU_DP(3), y - HXU_DP(4), HXU_DP(10), HXU_DP(8) };
            if (lv == HXE_LVL_1) hxu_fill(c, dot, HXU_DP(2), C_HIGH);
            else if (lv == HXE_LVL_0) hxu_fill(c, dot, HXU_DP(2), C_LOW);
            else if (lv == HXE_LVL_X) hxu_fill(c, dot, HXU_DP(2), HXU_RGB(255, 0, 255));
            else hxu_fill(c, dot, HXU_DP(2), HXU_RGB(36, 40, 48));
            part *p = part_on(a, n);
            if (p) hxu_stroke(c, leg, HXU_DP(2), HXU_DP(2), p->color);
        }
        char label[24];
        const char *uno = n ? uno_name(dip28[i]) : "";
        snprintf(label, sizeof label, left ? "%s %s" : "%s %s", left ? uno : dip28[i], left ? dip28[i] : uno);
        hxu_color lc = n ? HXU_RGBA(255, 255, 255, 210) : HXU_RGBA(255, 255, 255, 110);
        if (left) {
            hxu_unit w = text_width(a, HXU_DP(12), label);
            text(a, c, HXU_DP(12), lx - HXU_DP(6) - w, y + HXU_DP(4), label, lc);
        } else {
            text(a, c, HXU_DP(12), lx + HXU_DP(22), y + HXU_DP(4), label, lc);
        }
    }
    if (!a->nparts)
        text(a, c, HXU_DP(12), CARD_X, CHIP_Y + HXU_DP(14), "no parts on this board (see boards/*.cfg)", C_DIM);
}

static const char *pin_label(app *a, const hxe_net *n) {
    static char buf[24];
    if (!n || !n->name) return "";
    const char *u = uno_name(n->name);
    snprintf(buf, sizeof buf, "%s%s%s", u, *u ? " " : "", n->name);
    (void)a;
    return buf;
}

static void draw_part(hxu_surface *s, hxu_canvas *c) {
    part *p = hxu_user(s);
    app *a = p->app;
    hxe_board_dev *d = p->d;
    hxu_rect r = hxu_bounds(s);
    hxe_time now = hxe_sched_now(&a->b->sched);
    hxu_fill(c, r, HXU_DP(8), C_CARD);
    hxu_fill(c, (hxu_rect){ 0, 0, HXU_DP(5), r.h }, HXU_DP(2), p->color);
    hxu_unit x = HXU_DP(62), y1 = HXU_DP(24), y2 = HXU_DP(44);
    static const char *types[] = { "BME280", "LED", "button", "buzzer", "analog", "pull-up", "pull-down", "probe" };
    textf(a, c, HXU_DP(13), x, y1, C_TEXT, "%s", d->name);
    textf(a, c, HXU_DP(12), x + text_width(a, HXU_DP(13), d->name) + HXU_DP(8), y1, C_DIM, "%s", types[d->type]);
    hxu_rect icon = { HXU_DP(16), HXU_DP(14), HXU_DP(38), HXU_DP(38) };
    switch (d->type) {
    case HXE_DEV_LED: {
        double b = p->bright;
        hxu_color on = HXU_RGBA(255, 60, 40, (int)(60 + 195 * b));
        if (b > 0.02) hxu_shadow(c, icon, HXU_DP(19), HXU_DP(14), HXU_RGBA(255, 70, 40, (int)(200 * b)));
        hxu_fill_ellipse(c, icon, HXU_RGB(70, 22, 20));
        hxu_fill_ellipse(c, icon, on);
        static const char *st[] = { "off", "dim", "on" };
        textf(a, c, HXU_DP(12), x, y2, C_DIM, "%s   %3.0f%%   %s", pin_label(a, d->net), b * 100, st[d->led.state]);
        break;
    }
    case HXE_DEV_BUTTON: {
        hxu_fill_ellipse(c, icon, HXU_RGB(20, 20, 24));
        hxu_rect cap = { icon.x + HXU_DP(6), icon.y + HXU_DP(6), HXU_DP(26), HXU_DP(26) };
        hxu_fill_ellipse(c, cap, d->btn.pressed ? HXU_RGB(150, 44, 36) : HXU_RGB(230, 80, 64));
        textf(a, c, HXU_DP(12), x, y2, C_DIM, "%s   %s", pin_label(a, d->net), d->btn.pressed ? "pressed" : "up (press it)");
        break;
    }
    case HXE_DEV_BUZZER: {
        double f = hxe_buzzer_freq(&d->bz, now);
        hxu_fill_ellipse(c, icon, HXU_RGB(16, 16, 18));
        hxu_stroke_ellipse(c, icon, HXU_DP(2), f > 0 ? p->color : C_FAINT);
        hxu_fill_ellipse(c, (hxu_rect){ icon.x + HXU_DP(15), icon.y + HXU_DP(15), HXU_DP(8), HXU_DP(8) }, C_FAINT);
        if (f > 0) textf(a, c, HXU_DP(12), x, y2, C_DIM, "%s   %.1f Hz%s", pin_label(a, d->net), f, p->lane >= 0 ? "" : "  (no sound)");
        else textf(a, c, HXU_DP(12), x, y2, C_DIM, "%s   silent", pin_label(a, d->net));
        break;
    }
    case HXE_DEV_BME280: {
        hxu_fill(c, icon, HXU_DP(4), HXU_RGB(120, 40, 140));
        hxu_fill(c, (hxu_rect){ icon.x + HXU_DP(13), icon.y + HXU_DP(13), HXU_DP(12), HXU_DP(12) }, HXU_DP(2), HXU_RGB(200, 200, 205));
        textf(a, c, HXU_DP(12), x, y2, C_DIM, "%.1f C  %.0f Pa  %.0f%%",
              hxe_param_at(&d->p[0], now), hxe_param_at(&d->p[1], now), hxe_param_at(&d->p[2], now));
        break;
    }
    case HXE_DEV_ANALOG: {
        double v = hxe_param_at(&d->p[0], now), vmax = a->b->chip->adc.avcc;
        hxu_rect track = { x, HXU_DP(50), r.w - x - HXU_DP(16), HXU_DP(4) };
        hxu_fill(c, track, HXU_DP(2), C_EDGE);
        hxu_unit kx = track.x + (hxu_unit)(track.w * fmin(fmax(v / vmax, 0), 1));
        hxu_fill(c, (hxu_rect){ track.x, track.y, kx - track.x, track.h }, HXU_DP(2), p->color);
        hxu_fill_ellipse(c, (hxu_rect){ kx - HXU_DP(7), track.y - HXU_DP(5), HXU_DP(14), HXU_DP(14) }, C_TEXT);
        char vs[16];
        snprintf(vs, sizeof vs, "%.2f V", v);
        text(a, c, HXU_DP(13), r.w - HXU_DP(12) - text_width(a, HXU_DP(13), vs), y1, vs, C_TEXT);
        hxu_fill(c, icon, HXU_DP(19), HXU_RGB(50, 54, 64));
        hxu_line(c, icon.x + HXU_DP(19), icon.y + HXU_DP(19),
                 icon.x + HXU_DP(19) + (hxu_unit)(HXU_DP(14) * cos(3.93 - 4.71 * v / vmax)),
                 icon.y + HXU_DP(19) - (hxu_unit)(HXU_DP(14) * sin(3.93 - 4.71 * v / vmax)), HXU_DP(3), 1, C_TEXT);
        textf(a, c, HXU_DP(11), HXU_DP(16), r.h - HXU_DP(6), C_FAINT, "A%d", d->channel);
        break;
    }
    case HXE_DEV_PULLUP: case HXE_DEV_PULLDOWN: case HXE_DEV_PROBE: {
        hxu_fill(c, (hxu_rect){ icon.x + HXU_DP(4), icon.y + HXU_DP(14), HXU_DP(30), HXU_DP(10) }, HXU_DP(3), HXU_RGB(196, 170, 120));
        hxe_level lv = d->net ? hxe_net_level(d->net) : HXE_LVL_Z;
        textf(a, c, HXU_DP(12), x, y2, C_DIM, "%s   at %s", pin_label(a, d->net), hxe_level_name(lv));
        break;
    }
    }
}

static void set_analog(part *p, hxu_unit px) {
    hxu_rect r = hxu_bounds(p->s);
    hxu_unit x0 = HXU_DP(62), w = r.w - x0 - HXU_DP(16);
    double f = (double)(px - x0) / (double)w;
    f = f < 0 ? 0 : f > 1 ? 1 : f;
    hxe_param_set(&p->d->p[0], f * p->app->b->chip->adc.avcc);
    hxu_invalidate(p->s);
}

static int on_part(hxu_surface *s, hxu_event *e) {
    part *p = hxu_user(s);
    if (e->type == p->app->ev_click && e->phase == HXU_PHASE_BUBBLE) {     /* the BME280's - and + */
        int act = *(int *)e->data;
        hxe_param *t = &p->d->p[0];
        hxe_param_set(t, hxe_param_at(t, hxe_sched_now(&p->app->b->sched)) + (act == ACT_PLUS ? 1.0 : -1.0));
        hxu_invalidate(s);
        return 1;
    }
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *pt = e->data;
    if (p->d->type == HXE_DEV_BUTTON) {
        if (e->type == HXU_EV_POINTER_DOWN) { p->held = true; hxe_button_set(&p->d->btn, true); hxu_invalidate(s); return 1; }
        if (e->type == HXU_EV_POINTER_UP) { p->held = false; hxe_button_set(&p->d->btn, false); hxu_invalidate(s); return 1; }
        if (e->type == HXU_EV_ENTER) { hxu_set_cursor(hxu_surface_ui(s), HXU_CURSOR_HAND); return 1; }
        if (e->type == HXU_EV_LEAVE) { hxu_set_cursor(hxu_surface_ui(s), HXU_CURSOR_ARROW); return 1; }
    }
    if (p->d->type == HXE_DEV_ANALOG) {
        if (e->type == HXU_EV_POINTER_DOWN) { p->held = true; set_analog(p, pt->x); return 1; }
        if (e->type == HXU_EV_POINTER_MOVE && p->held) { set_analog(p, pt->x); return 1; }
        if (e->type == HXU_EV_POINTER_UP) { p->held = false; return 1; }
    }
    return 0;
}

/* ---- sound: each buzzer into an hxmix stream ---- */

static void to_mixer(void *ctx, const float *smp, int n, int channels, uint32_t rate, hxe_time t0) {
    part *p = ctx;
    if (p->wav_sink.frames) p->wav_sink.frames(p->wav_sink.ctx, smp, n, channels, rate, t0);
    app *a = p->app;
    if (p->lane < 0 || !a->mix || a->max_speed || !a->running) return;
    int16_t buf[HXE_BUZZER_BLOCK_MAX];
    for (int i = 0; i < n && i < HXE_BUZZER_BLOCK_MAX; i++) {
        float v = smp[i * channels];
        v = v > 1 ? 1 : v < -1 ? -1 : v;
        buf[i] = (int16_t)(v * 32000.0f);
    }
    hxm_stream_write(a->mix, p->lane, buf, (uint32_t)n);     /* a full ring drops the rest (pacing keeps it from filling) */
}

static void start_sound(app *a) {
    if (hxu_audio_init(a->ui, NULL) != 0) return;
    a->mix = hxu_audio_mixer(a->ui);
    if (!a->mix) return;
    a->rate = hxm_rate(a->mix);
    for (int i = 0; i < a->nparts; i++) {
        part *p = &a->parts[i];
        if (p->d->type != HXE_DEV_BUZZER) continue;
        p->lane = hxm_stream_open(a->mix, &(hxm_stream_desc){ .format = HXM_S16, .channels = 1, .rate = a->rate });
        if (p->lane < 0) continue;
        static const int16_t silence[512];                /* start the lead filled, so it doesn't underrun at once */
        for (uint32_t left = a->rate * 8 / 100; left; ) {
            uint32_t n = left < 512 ? left : 512;
            hxm_stream_write(a->mix, p->lane, silence, n);
            left -= n;
        }
        hxm_stream_play(a->mix, p->lane, HXM_UNITY, 0, 0, 0);
        hxe_buzzer *bz = &p->d->bz;
        p->wav_sink = bz->sink;
        if (bz->rate && bz->rate != a->rate) { p->lane = -1; continue; }   /* a WAV at another rate: keep it, no sound */
        if (!bz->rate) hxe_buzzer_stream(bz, (hxe_audio_sink){ to_mixer, p }, a->rate, 256);
        else bz->sink = (hxe_audio_sink){ to_mixer, p };
    }
}

/* how full the buzzers' streams are, in seconds (the most behind one) */
static double sound_ahead(app *a) {
    double best = -1;
    for (int i = 0; i < a->nparts; i++) {
        part *p = &a->parts[i];
        if (p->lane < 0) continue;
        uint32_t written = hxm_stream_next_frame(a->mix, p->lane), played = hxm_stream_position(a->mix, p->lane);
        double s = (double)(written - played) / a->rate;
        if (best < 0 || s < best) best = s;
    }
    return best;
}

/* ---- running ---- */

static bool board_done(app *a) {
    return a->b->stopped || a->b->chip->cpu.state == HXE_AVR_STOPPED || a->b->sched.now >= a->b->limit;
}

static void pause_sound(app *a, bool paused) {
    if (!a->mix || paused == a->sound_paused) return;
    a->sound_paused = paused;
    for (int i = 0; i < a->nparts; i++)
        if (a->parts[i].lane >= 0) hxm_stream_pause(a->mix, a->parts[i].lane, paused);
}

static void emulate(app *a, double dt_wall) {
    double t0 = wall();
    pause_sound(a, !a->running || a->max_speed || board_done(a));
    if (!a->running || board_done(a)) return;
    hxe_board *b = a->b;
    double budget = 0.012;                                /* wall seconds of emulation a frame */
    hxe_time want;
    if (a->max_speed) {
        want = HXE_NEVER;
    } else {
        double k = 1.0, ahead = sound_ahead(a);
        if (ahead >= 0) k = fmin(fmax(1.0 + (0.08 - ahead) * 4.0, 0.5), 1.5);   /* lead with the sound card's clock */
        want = b->sched.now + (hxe_time)(dt_wall * k * 1e15);
    }
    a->behind = false;
    while (b->sched.now < want && !board_done(a)) {
        hxe_time step = b->sched.now + HXE_MS(1);
        hxe_board_run(b, step < want ? step : want);
        if (wall() - t0 > budget) { a->behind = !a->max_speed && b->sched.now < want; break; }
    }
}

static void update_stats(app *a) {
    double now = wall();
    if (now - a->stat_wall < 0.5) return;
    hxe_avr *cpu = &a->b->chip->cpu;
    double dw = now - a->stat_wall;
    a->sim_rate = hxe_seconds(a->b->sched.now - a->stat_sim) / dw;
    a->mips = (double)(cpu->instructions - a->stat_instr) / dw / 1e6;
    a->stat_wall = now;
    a->stat_sim = a->b->sched.now;
    a->stat_instr = cpu->instructions;
}

static void draw_toolbar(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect r = hxu_bounds(s);
    hxu_fill(c, r, 0, C_PANEL);
    hxe_board *b = a->b;
    const char *state = b->stopped ? "stimulus stop" : b->chip->cpu.stop == HXE_AVR_STOP_BREAK ? "main returned (BREAK)" :
                        b->sched.now >= b->limit ? "time's up" : !a->running ? "paused" : a->behind ? "behind real time" :
                        a->max_speed ? "full speed" : "real time";
    textf(a, c, HXU_DP(13), HXU_DP(330), HXU_DP(25), C_TEXT, "%.6f s", hxe_seconds(b->sched.now));
    textf(a, c, HXU_DP(12), HXU_DP(450), HXU_DP(25), C_DIM, "%s   x%.2f   %.1f MIPS%s", state, a->sim_rate, a->mips,
          a->mix ? "" : "   no sound");
}

static void act(app *a, int action) {
    switch (action) {
    case ACT_RUN:
        a->running = !a->running;
        break;
    case ACT_RESET:
        hxe_m328p_reset(a->b->chip, HXE_M328P_EXTRF);
        if (a->b->chip->cpu.stop == HXE_AVR_STOP_BREAK) a->b->chip->cpu.stop = HXE_AVR_STOP_NONE;
        a->running = true;
        break;
    case ACT_SPEED:
        a->max_speed = !a->max_speed;
        break;
    }
    a->wall_prev = wall();
    hxu_invalidate(a->toolbar);
    hxu_invalidate(a->btn_run);
    hxu_invalidate(a->btn_speed);
}

static int on_root(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->type == a->ev_click) { act(a, *(int *)e->data); return 1; }      /* bubbled up from a toolbar button */
    if (e->type == HXU_EV_KEY_DOWN) {
        hxu_key *k = e->data;
        if (k->key == HXU_KEY_F1 + 4) { act(a, ACT_RUN); return 1; }      /* F5 */
        if (k->key == HXU_KEY_F1 + 5) { act(a, ACT_RESET); return 1; }    /* F6 */
        if (k->key == HXU_KEY_F1 + 6) { act(a, ACT_SPEED); return 1; }    /* F7 */
    }
    if (e->type == HXU_EV_FRAME) {
        double now = wall(), dt = now - a->wall_prev;
        a->wall_prev = now;
        if (dt > 0.1) dt = 0.1;                                          /* a stall (a drag, a debugger): don't race to catch up */
        emulate(a, dt);
        update_stats(a);
        for (int i = 0; i < a->nparts; i++) {
            part *p = &a->parts[i];
            if (p->d->type == HXE_DEV_LED && a->b->sched.now > p->d->led.from)   /* no time passed: keep the last average */
                p->bright = hxe_led_take(&p->d->led, a->b->sched.now);
            hxu_invalidate(p->s);
        }
        for (int i = 0; i < 0x100; i++) a->lit_io[i] = a->lit_io[i] > 12 ? (uint8_t)(a->lit_io[i] - 12) : 0;
        hxu_invalidate(a->board);
        hxu_invalidate(a->regs);
        hxu_invalidate(a->toolbar);
        if (a->con_dirty) { hxu_invalidate(a->console); a->con_dirty = false; }
        a->frames++;
        return 0;
    }
    return 0;
}

/* ---- a PNG of the window (stored deflate: no compressor needed) ---- */

static uint32_t crc_table[256];
static uint32_t crc(uint32_t c, const uint8_t *p, size_t n) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            crc_table[i] = v;
        }
    c = ~c;
    while (n--) c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static int chunk(FILE *f, const char *type, const uint8_t *data, uint32_t n) {
    uint8_t h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    uint32_t c = crc(crc(0, h + 4, 4), data, n);
    uint8_t t[4];
    be32(t, c);
    return fwrite(h, 1, 8, f) == 8 && (n == 0 || fwrite(data, 1, n, f) == n) && fwrite(t, 1, 4, f) == 4 ? 0 : -1;
}

static int write_png(const char *path, int w, int h, const uint32_t *argb) {
    size_t raw = (size_t)h * ((size_t)w * 3 + 1);
    size_t blocks = (raw + 65534) / 65535;
    uint8_t *z = malloc(2 + raw + blocks * 5 + 4), *rows = malloc(raw);
    if (!z || !rows) { free(z); free(rows); return -1; }
    for (int y = 0; y < h; y++) {
        uint8_t *o = rows + (size_t)y * ((size_t)w * 3 + 1);
        *o++ = 0;
        for (int x = 0; x < w; x++) {
            uint32_t v = argb[(size_t)y * (size_t)w + (size_t)x];
            *o++ = (uint8_t)(v >> 16); *o++ = (uint8_t)(v >> 8); *o++ = (uint8_t)v;
        }
    }
    size_t n = 0;
    z[n++] = 0x78; z[n++] = 0x01;
    uint32_t s1 = 1, s2 = 0;
    for (size_t off = 0; off < raw; off += 65535) {
        size_t len = raw - off < 65535 ? raw - off : 65535;
        z[n++] = off + len == raw ? 1 : 0;
        z[n++] = (uint8_t)len; z[n++] = (uint8_t)(len >> 8);
        z[n++] = (uint8_t)~len; z[n++] = (uint8_t)(~len >> 8);
        memcpy(z + n, rows + off, len);
        for (size_t i = 0; i < len; i++) { s1 = (s1 + rows[off + i]) % 65521; s2 = (s2 + s1) % 65521; }
        n += len;
    }
    be32(z + n, (s2 << 16) | s1);
    n += 4;
    FILE *f = fopen(path, "wb");
    int rc = -1;
    if (f) {
        uint8_t ihdr[13];
        be32(ihdr, (uint32_t)w); be32(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
        rc = fwrite("\x89PNG\r\n\x1a\n", 1, 8, f) == 8 && !chunk(f, "IHDR", ihdr, 13) && !chunk(f, "IDAT", z, (uint32_t)n) &&
             !chunk(f, "IEND", NULL, 0) ? 0 : -1;
        if (fclose(f)) rc = -1;
    }
    free(z);
    free(rows);
    return rc;
}

/* ---- building the window ---- */

static void build_ui(app *a) {
    hxu_surface *root = hxu_root(a->ui);
    hxu_set_user(root, a);
    hxu_set_handler(root, on_root);
    hxu_set_flags(root, HXU_FRAME, 0);
    a->ev_click = hxu_event_id(a->ui, "hxemu.click");

    a->toolbar = hxu_surface_new(root, &(hxu_surface_desc){ .name = "toolbar", .anchor = HXU_STRETCH_H(0),
                                                            .b = HXU_DP(40), .draw = draw_toolbar, .user = a });
    a->btn_run = add_button(a, a->toolbar, "run", ACT_RUN, HXU_PIN(0, 0), HXU_DP(10), HXU_DP(6), HXU_DP(100), HXU_DP(34), NULL);
    a->btn_reset = add_button(a, a->toolbar, "Reset", ACT_RESET, HXU_PIN(0, 0), HXU_DP(108), HXU_DP(6), HXU_DP(198), HXU_DP(34), NULL);
    a->btn_speed = add_button(a, a->toolbar, "speed", ACT_SPEED, HXU_PIN(0, 0), HXU_DP(206), HXU_DP(6), HXU_DP(318), HXU_DP(34), NULL);

    a->board = hxu_surface_new(root, &(hxu_surface_desc){ .name = "board", .anchor = { 0, 0, 0, 65536 },
                                                          .l = HXU_DP(10), .t = HXU_DP(50), .r = HXU_DP(630), .b = HXU_DP(-10),
                                                          .flags = HXU_CLIP, .draw = draw_board, .user = a });
    for (int i = 0; i < a->b->ndevs && i < MAX_PARTS; i++) {
        part *p = &a->parts[a->nparts];
        *p = (part){ .app = a, .d = a->b->devs[i], .lane = -1,
                     .color = part_colors[a->nparts % (sizeof part_colors / sizeof part_colors[0])] };
        hxu_unit y = CHIP_Y - HXU_DP(14) + (CARD_H + HXU_DP(10)) * a->nparts;
        p->s = hxu_surface_new(a->board, &(hxu_surface_desc){ .name = p->d->name, .anchor = HXU_PIN(0, 0),
                                                              .l = CARD_X, .t = y, .r = CARD_X + CARD_W, .b = y + CARD_H,
                                                              .draw = draw_part, .on = on_part, .user = p });
        if (p->d->type == HXE_DEV_BME280) {
            p->minus = add_button(a, p->s, "-", ACT_MINUS, HXU_PIN(1, 0), HXU_DP(-62), HXU_DP(8), HXU_DP(-36), HXU_DP(30), NULL);
            p->plus = add_button(a, p->s, "+", ACT_PLUS, HXU_PIN(1, 0), HXU_DP(-32), HXU_DP(8), HXU_DP(-6), HXU_DP(30), NULL);
        }
        a->nparts++;
    }
    a->console = hxu_surface_new(root, &(hxu_surface_desc){ .name = "console", .anchor = { 0, 0, 65536, 65536 },
                                                            .l = HXU_DP(640), .t = HXU_DP(50), .r = HXU_DP(-10), .b = HXU_DP(-350),
                                                            .flags = HXU_FOCUSABLE | HXU_CLIP, .draw = draw_console,
                                                            .on = on_console, .user = a });
    a->regs = hxu_surface_new(root, &(hxu_surface_desc){ .name = "registers", .anchor = { 0, 65536, 65536, 65536 },
                                                         .l = HXU_DP(640), .t = HXU_DP(-340), .r = HXU_DP(-10), .b = HXU_DP(-10),
                                                         .flags = HXU_CLIP, .draw = draw_regs, .user = a });
}

static void usage(void) {
    fputs("usage: hxemu [options] [FIRMWARE.hex|.elf]\n" HXE_ARGS_USAGE
          "  --max             start at full speed, not real time\n"
          "  --selftest        run --time (1s) without a person, check, exit\n"
          "  --realtime        with --selftest: in real time, with sound, not at full speed\n"
          "  --screenshot FILE after --time (1s), save the window as a PNG and exit\n"
          "  -q, --quiet       no warnings from the emulator\n", stderr);
    exit(2);
}

int main(int argc, char **argv) {
    static app a;
    static hxe_args args;
    const char *shot = NULL;
    hxe_time until = HXE_S(1);
    hxe_args_init(&args);
    for (int i = 1; i < argc; i++) {
        int r = hxe_args_take(&args, argc, argv, &i);
        if (r < 0) { fprintf(stderr, "hxemu: %s\n", args.err); return 2; }
        if (r > 0) continue;
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(o, "--selftest")) a.selftest = true;
        else if (!strcmp(o, "--max")) a.max_speed = true;
        else if (!strcmp(o, "--realtime")) a.realtime = true;
        else if (!strcmp(o, "--time") && v) { if (hxe_parse_time(v, &until)) usage(); i++; }
        else if (!strcmp(o, "--screenshot") && v) { shot = v; a.selftest = true; i++; }
        else if (!strcmp(o, "-q") || !strcmp(o, "--quiet")) hxe_log_threshold(HXE_ERROR);
        else usage();
    }
    char err[512];
    a.b = hxe_args_board(&args, err, sizeof err);
    if (!a.b) { fprintf(stderr, "hxemu: %s\n", err); return 2; }
    a.b->console.out = con_byte;
    a.b->console.out_ctx = &a;

    char title[96];
    snprintf(title, sizeof title, "hxemu  %s", args.board ? args.board : "ATmega328P");
    a.ui = hxu_open(&(hxu_desc){ .title = title, .width = HXU_DP(1180), .height = HXU_DP(760), .background = C_BG });
    if (!a.ui) {
        fprintf(stderr, "hxemu: no display to open a window on (hxemu-run runs a board without one)\n");
        hxe_board_free(a.b);
        return 1;
    }
    load_font(&a);
    build_ui(&a);
    a.running = true;
    if (a.selftest && !a.realtime) a.max_speed = true;
    start_sound(&a);
    a.wall_prev = a.stat_wall = wall();

    int rc = 0;
    if (a.selftest) {
        if (until < a.b->limit) a.b->limit = until;
        int guard = 0;
        while (!board_done(&a) && guard++ < 100000 && hxu_step(a.ui, 0)) {}
        hxu_step(a.ui, 0);                                           /* draw what it ended on */
        int lines = 0;
        for (int i = 0; i < CON_LINES; i++) if (a.con[i][0]) lines++;
        fprintf(stderr, "hxemu: %d frames, %.6f s simulated, %d parts, %d console lines, font: %s\n", a.frames,
                hxe_seconds(a.b->sched.now), a.nparts, lines, a.font ? "TrueType" : "built-in 5x7");
        if (a.frames < 1 || a.b->sched.now == 0) { fprintf(stderr, "hxemu: selftest: nothing ran\n"); rc = 1; }
        for (int i = 0; i < a.nparts; i++) {
            part *p = &a.parts[i];
            if (p->lane < 0 || !a.mix) continue;
            fprintf(stderr, "hxemu: %s: %u frames streamed at %u Hz, %u underruns, %.3f s ahead at the end\n", p->d->name,
                    hxm_stream_next_frame(a.mix, p->lane), a.rate, hxm_stream_underruns(a.mix, p->lane), sound_ahead(&a));
        }
        if (shot) {
            int w = 0, h = 0;
            hxu_size_px(a.ui, &w, &h);
            uint32_t *px = w > 0 && h > 0 ? malloc((size_t)w * (size_t)h * 4) : NULL;
            if (!px || hxu_screenshot(a.ui, px) || write_png(shot, w, h, px)) {
                fprintf(stderr, "hxemu: no screenshot (this platform can't read the frame back, or %s can't be written)\n", shot);
                rc = 1;
            }
            free(px);
        }
    } else {
        rc = hxu_run(a.ui);
    }
    for (int i = 0; i < a.nparts; i++)
        if (a.parts[i].lane >= 0 && a.mix) { hxm_stream_stop(a.mix, a.parts[i].lane); hxm_stream_close(a.mix, a.parts[i].lane); }
    if (hxe_board_close(a.b, err, sizeof err)) { fprintf(stderr, "hxemu: %s\n", err); rc = 1; }
    if (a.font) hxu_font_free(a.font);
    hxu_close(a.ui);
    free(a.font_bytes);
    hxe_board_free(a.b);
    return rc;
}
