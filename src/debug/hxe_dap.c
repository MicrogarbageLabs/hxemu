/* hxe_dap.c -- the Debug Adapter Protocol requests hxide and VS Code send,
 * over an ATmega328P (the one chip so far). */
#include "hxe_dap.h"
#include "hxe_elf.h"
#include "hxe_json.h"
#include "hxe_lines.h"
#include "core/hxe_load.h"
#include "core/hxe_log.h"
#include "dev/hxe_term.h"
#include "board/hxe_args.h"
#include "mcu/hxe_m328p.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ST_IDLE, ST_STOPPED, ST_RUNNING, ST_EXITED };
enum { STEP_NONE, STEP_IN, STEP_OVER, STEP_OUT };
enum { REF_REGS = 1, REF_IO = 2, REF_GLOBALS = 3 };
#define THREAD 1
#define STEP_BUDGET 200000000ull          /* instructions a step may take before it gives up and stops */

typedef struct { char *path; int *lines; int n; } bpfile;

struct hxe_dap {
    hxe_dap_send_fn send;
    void      *ctx;
    int        seq;
    int        state;
    bool       done, stop_on_entry, launched;

    hxe_board *b;                         /* the board: the chip, its parts, its stimulus */
    hxe_m328p *m;                         /* b->chip */
    char      *cwd;
    bool       entry_pending;             /* stopOnEntry behind a bootloader: stop when the sketch starts */
    hxe_elf    elf;
    bool       have_elf;
    hxe_lines  lines;

    bpfile    *bps;
    int        nbps;

    int        step;
    uint32_t   step_line;
    int        step_file;
    int        step_depth;
    uint64_t   step_budget;

    hxe_jbuf   out;                       /* USART0 output not sent yet */
};

/* ---- messages ---- */

static void send_buf(hxe_dap *d, hxe_jbuf *b) {
    d->send(d->ctx, b->s, b->n);
    hxe_jb_free(b);
}

static void respond(hxe_dap *d, const hxe_json *req, bool ok, const char *body, const char *message) {
    hxe_jbuf b = { 0 };
    hxe_jb_addf(&b, "{\"seq\":%d,\"type\":\"response\",\"request_seq\":%d,\"success\":%s,\"command\":",
                ++d->seq, (int)hxe_json_num(req, "seq", 0), ok ? "true" : "false");
    hxe_jb_str(&b, hxe_json_str(req, "command", ""));
    if (message) { hxe_jb_add(&b, ",\"message\":"); hxe_jb_str(&b, message); }
    if (body) { hxe_jb_add(&b, ",\"body\":"); hxe_jb_add(&b, body); }
    hxe_jb_add(&b, "}");
    send_buf(d, &b);
}

static void event(hxe_dap *d, const char *name, const char *body) {
    hxe_jbuf b = { 0 };
    hxe_jb_addf(&b, "{\"seq\":%d,\"type\":\"event\",\"event\":", ++d->seq);
    hxe_jb_str(&b, name);
    if (body) { hxe_jb_add(&b, ",\"body\":"); hxe_jb_add(&b, body); }
    hxe_jb_add(&b, "}");
    send_buf(d, &b);
}

static void output(hxe_dap *d, const char *category, const char *text) {
    hxe_jbuf b = { 0 };
    hxe_jb_add(&b, "{\"category\":");
    hxe_jb_str(&b, category);
    hxe_jb_add(&b, ",\"output\":");
    hxe_jb_str(&b, text);
    hxe_jb_add(&b, "}");
    event(d, "output", b.s);
    hxe_jb_free(&b);
}

static void flush_uart(hxe_dap *d) {
    if (!d->out.n) return;
    output(d, "stdout", d->out.s);
    hxe_jb_free(&d->out);
}

static void on_uart(void *ctx, uint8_t byte, hxe_time t) {
    hxe_dap *d = ctx;
    (void)t;
    char s[2] = { (char)byte, 0 };
    if (byte) hxe_jb_add(&d->out, s);
    if (byte == '\n' || d->out.n > 1024) flush_uart(d);
}

static void on_log(void *ctx, hxe_log_level lvl, const char *msg) {
    hxe_dap *d = ctx;
    (void)lvl;
    char line[600];
    snprintf(line, sizeof line, "hxemu: %s\n", msg);
    output(d, "console", line);
}

/* ---- the machine ---- */

/* a recorded source path as the client sees it: relative ones against cwd */
static void put_path(hxe_dap *d, hxe_jbuf *b, int file) {
    const char *f = d->lines.files[file];
    if (f[0] == '/' || (f[0] && f[1] == ':') || !d->cwd) { hxe_jb_str(b, f); return; }
    char *full = malloc(strlen(d->cwd) + strlen(f) + 2);
    if (!full) return;
    sprintf(full, "%s/%s", d->cwd, f[0] == '.' && f[1] == '/' ? f + 2 : f);
    hxe_jb_str(b, full);
    free(full);
}

/* ---- breakpoints ---- */

static void apply_breakpoints(hxe_dap *d) {
    if (!d->m) return;
    hxe_avr *c = &d->m->cpu;
    if (c->bp) memset(c->bp, 0, (c->pc_mask + 1 + 7) / 8);
    for (int i = 0; i < d->nbps; i++)
        for (int k = 0; k < d->bps[i].n; k++) {
            uint32_t a[8];
            int n = hxe_lines_addrs(&d->lines, d->bps[i].path, d->bps[i].lines[k], a, 8, NULL);
            for (int j = 0; j < n; j++) hxe_avr_set_breakpoint(c, a[j] / 2, true);
        }
}

static void req_set_breakpoints(hxe_dap *d, const hxe_json *req, const hxe_json *args) {
    const char *path = hxe_json_str(hxe_json_get(args, "source"), "path", NULL);
    const hxe_json *list = hxe_json_get(args, "breakpoints");
    if (!path) { respond(d, req, false, NULL, "no source path"); return; }
    bpfile *f = NULL;
    for (int i = 0; i < d->nbps; i++) if (!strcmp(d->bps[i].path, path)) f = &d->bps[i];
    if (!f) {
        bpfile *nb = realloc(d->bps, sizeof *nb * (size_t)(d->nbps + 1));
        if (!nb) { respond(d, req, false, NULL, "out of memory"); return; }
        d->bps = nb;
        f = &d->bps[d->nbps++];
        *f = (bpfile){ .path = malloc(strlen(path) + 1) };
        if (f->path) strcpy(f->path, path);
    }
    free(f->lines);
    f->n = list && list->type == HXE_J_ARR ? list->n : 0;
    f->lines = calloc((size_t)(f->n ? f->n : 1), sizeof *f->lines);
    hxe_jbuf b = { 0 };
    hxe_jb_add(&b, "{\"breakpoints\":[");
    for (int i = 0; i < f->n; i++) {
        int line = (int)hxe_json_num(&list->kids[i], "line", 0);
        f->lines[i] = line;
        uint32_t a[8];
        int actual = line;
        int n = d->have_elf ? hxe_lines_addrs(&d->lines, path, line, a, 8, &actual) : 0;
        if (i) hxe_jb_add(&b, ",");
        if (n) hxe_jb_addf(&b, "{\"id\":%d,\"verified\":true,\"line\":%d}", i + 1, actual);
        else hxe_jb_addf(&b, "{\"id\":%d,\"verified\":false,\"line\":%d,\"message\":\"no code at or after this line\"}", i + 1, line);
        if (n) f->lines[i] = actual;
    }
    hxe_jb_add(&b, "]}");
    apply_breakpoints(d);
    respond(d, req, true, b.s, NULL);
    hxe_jb_free(&b);
}

/* ---- running and stopping ---- */

static bool step_check(void *ctx, hxe_avr *c) {
    hxe_dap *d = ctx;
    if (!d->step_budget--) return true;
    uint32_t pc = c->pc * 2;
    if (d->step == STEP_OUT) return c->depth < d->step_depth;
    if (c->depth > d->step_depth) {
        if (d->step == STEP_OVER) return false;
        /* stepping in: into calls, not into interrupt handlers */
        int top = c->depth - 1;
        if (top >= 0 && top < HXE_AVR_SHADOW_MAX && c->shadow[top].irq) return false;
        for (int i = d->step_depth; i < c->depth && i < HXE_AVR_SHADOW_MAX; i++) if (c->shadow[i].irq) return false;
    }
    if (c->depth < d->step_depth) {                    /* returned past where the step began */
        const hxe_line_range *r = hxe_lines_at(&d->lines, pc);
        return r != NULL;
    }
    const hxe_line_range *r = hxe_lines_at(&d->lines, pc);
    if (!r || pc != r->lo || !r->stmt) return false;
    return r->line != d->step_line || r->file != d->step_file || c->depth != d->step_depth;
}

static void resume(hxe_dap *d, int step) {
    hxe_avr *c = &d->m->cpu;
    d->step = step;
    c->stop_check = NULL;
    if (step != STEP_NONE) {
        const hxe_line_range *r = hxe_lines_at(&d->lines, c->pc * 2);
        d->step_line = r ? r->line : 0;
        d->step_file = r ? r->file : -1;
        d->step_depth = c->depth;
        d->step_budget = STEP_BUDGET;
        c->stop_check = step_check;
        c->stop_ctx = d;
    }
    if (c->stop == HXE_AVR_STOP_BREAK) c->pc = (c->pc + 1) & c->pc_mask;   /* continue past a BREAK */
    c->state = HXE_AVR_RUNNING;
    c->stop = HXE_AVR_STOP_BREAKPOINT;                 /* the breakpoint here, if any, lets this one go */
    d->state = ST_RUNNING;
}

static void stopped(hxe_dap *d, const char *reason, const char *desc) {
    flush_uart(d);
    d->state = ST_STOPPED;
    d->step = STEP_NONE;
    d->entry_pending = false;
    d->m->cpu.stop_check = NULL;
    hxe_jbuf b = { 0 };
    hxe_jb_add(&b, "{\"reason\":");
    hxe_jb_str(&b, reason);
    if (desc) { hxe_jb_add(&b, ",\"description\":"); hxe_jb_str(&b, desc); }
    hxe_jb_addf(&b, ",\"threadId\":%d,\"allThreadsStopped\":true}", THREAD);
    event(d, "stopped", b.s);
    hxe_jb_free(&b);
}

static void exited(hxe_dap *d, int code) {
    flush_uart(d);
    d->state = ST_EXITED;
    char body[48];
    snprintf(body, sizeof body, "{\"exitCode\":%d}", code);
    event(d, "exited", body);
    event(d, "terminated", NULL);
}

bool hxe_dap_running(const hxe_dap *d) { return d->state == ST_RUNNING && !d->done; }
bool hxe_dap_done(const hxe_dap *d) { return d->done; }

void hxe_dap_run(hxe_dap *d, hxe_time slice) {
    if (d->state != ST_RUNNING) return;
    hxe_avr *c = &d->m->cpu;
    hxe_board_run(d->b, d->b->sched.now + slice);
    flush_uart(d);
    if (d->b->stopped || d->b->sched.now >= d->b->limit) {    /* the stimulus's stop, or the board's time */
        output(d, "console", d->b->stopped ? "hxemu: the stimulus stopped the board\n" : "hxemu: the board's time is up\n");
        exited(d, 0);
        return;
    }
    if (c->state != HXE_AVR_STOPPED) return;
    if (d->entry_pending && c->stop == HXE_AVR_STOP_STEP) {      /* the sketch's first instruction */
        d->entry_pending = false;
        stopped(d, "entry", NULL);
        return;
    }
    switch (c->stop) {
    case HXE_AVR_STOP_BREAKPOINT: stopped(d, "breakpoint", NULL); break;
    case HXE_AVR_STOP_STEP:       stopped(d, "step", NULL); break;
    case HXE_AVR_STOP_BREAK: {
        const hxe_elf_sym *f = d->have_elf ? hxe_elf_func_at(&d->elf, c->pc * 2) : NULL;
        if (f && !strcmp(f->name, "__init")) exited(d, (int16_t)(c->r[24] | c->r[25] << 8));
        else stopped(d, "breakpoint", "BREAK instruction");
        break;
    }
    default: stopped(d, "pause", NULL); break;
    }
}

/* ---- requests ---- */

static void on_print(void *ctx, const char *line) {
    hxe_dap *d = ctx;
    char buf[600];
    snprintf(buf, sizeof buf, "%s\n", line);
    output(d, "console", buf);
}

/* launch: program is the firmware ELF; args are hxemu's board options
   (hxe_args.h: --board, --fqbn, --stimulus, --mcu, --clock, the parts),
   relative paths against cwd. The board's own firmware key is replaced by
   program, so a board file can describe the circuit for any build. */
static void req_launch(hxe_dap *d, const hxe_json *req, const hxe_json *args) {
    const char *program = hxe_json_str(args, "program", NULL);
    const char *cwd = hxe_json_str(args, "cwd", NULL);
    if (!program) { respond(d, req, false, NULL, "launch needs a program: the firmware ELF"); return; }
    if (d->launched) { respond(d, req, false, NULL, "already launched"); return; }
    if (cwd) { d->cwd = malloc(strlen(cwd) + 1); if (d->cwd) strcpy(d->cwd, cwd); }

    static hxe_args opts;
    hxe_args_init(&opts);
    opts.dir = cwd;
    const hxe_json *a = hxe_json_get(args, "args");
    int argc = 0;
    char *argv[66];
    for (int i = 0; a && a->type == HXE_J_ARR && i < a->n && argc < 64; i++)
        if (a->kids[i].type == HXE_J_STR) argv[argc++] = a->kids[i].str;
    for (int i = 0; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            char msg[300];
            snprintf(msg, sizeof msg, "hxemu: %s: the firmware is the launch's program; ignored\n", argv[i]);
            output(d, "console", msg);
            continue;
        }
        int r = hxe_args_take(&opts, argc, argv, &i);
        if (r < 0) { respond(d, req, false, NULL, opts.err); return; }
        if (r == 0) { char msg[300]; snprintf(msg, sizeof msg, "hxemu: argument %s isn't one hxemu-dap takes; ignored\n", argv[i]); output(d, "console", msg); }
    }
    char *fw[2] = { (char *)program, NULL };
    int fi = 0;
    if (hxe_args_take(&opts, 1, fw, &fi) < 0) { respond(d, req, false, NULL, opts.err); return; }

    char err[512] = "";
    d->b = hxe_args_board(&opts, err, sizeof err);
    if (!d->b) { respond(d, req, false, NULL, err); return; }
    d->m = d->b->chip;
    d->b->print = on_print;
    d->b->print_ctx = d;

    char *path = (char *)program;
    if (program[0] != '/' && cwd) {
        path = malloc(strlen(cwd) + strlen(program) + 2);
        if (path) sprintf(path, "%s/%s", cwd, program);
    }
    if (path && !hxe_elf_open(&d->elf, path, err, sizeof err)) {
        d->have_elf = true;
        hxe_lines_load(&d->lines, &d->elf, err, sizeof err);
        if (!d->lines.n) output(d, "console", "hxemu: the ELF has no line table (built without -g?): no source lines\n");
    } else {
        output(d, "console", "hxemu: not an ELF file, so no symbols or source lines\n");
    }
    if (path != program) free(path);
    if (d->b->ard) {
        char msg[300];
        snprintf(msg, sizeof msg, "hxemu: %s (%s)%s\n", d->b->ard->name, d->b->ard->fqbn,
                 d->b->bootloader ? ", with its bootloader" : "");
        output(d, "console", msg);
    }

    hxe_avr_shadow(&d->m->cpu, true);
    d->b->console.out = on_uart;
    d->b->console.out_ctx = d;
    d->stop_on_entry = hxe_json_bool(args, "stopOnEntry", false);
    d->launched = true;
    apply_breakpoints(d);
    respond(d, req, true, NULL, NULL);
    event(d, "initialized", NULL);
}

/* stopOnEntry behind a bootloader: run it until the sketch's reset vector */
static bool entry_check(void *ctx, hxe_avr *c) {
    hxe_dap *d = ctx;
    if (!d->step_budget--) return true;
    return c->pc == 0;
}

static void req_configuration_done(hxe_dap *d, const hxe_json *req) {
    respond(d, req, true, NULL, NULL);
    if (!d->m) return;
    hxe_avr *c = &d->m->cpu;
    if (d->stop_on_entry && c->pc == 0) { c->state = HXE_AVR_STOPPED; stopped(d, "entry", NULL); return; }
    resume(d, STEP_NONE);
    if (d->stop_on_entry) {
        /* reset starts in a bootloader: the sketch's entry is where it jumps to 0 */
        d->entry_pending = true;
        d->step_budget = STEP_BUDGET;
        c->stop_check = entry_check;
        c->stop_ctx = d;
    }
}

static void frame_name(hxe_dap *d, hxe_jbuf *b, uint32_t addr, bool irq) {
    const hxe_elf_sym *f = d->have_elf ? hxe_elf_func_at(&d->elf, addr) : NULL;
    char name[160];
    if (f) snprintf(name, sizeof name, "%s%s", f->name, irq ? " (interrupt)" : "");
    else snprintf(name, sizeof name, "0x%04X%s", (unsigned)addr, irq ? " (interrupt)" : "");
    hxe_jb_str(b, name);
}

static void req_stack_trace(hxe_dap *d, const hxe_json *req, const hxe_json *args) {
    hxe_avr *c = &d->m->cpu;
    int start = (int)hxe_json_num(args, "startFrame", 0);
    int levels = (int)hxe_json_num(args, "levels", 0);
    int depth = c->depth < HXE_AVR_SHADOW_MAX ? c->depth : HXE_AVR_SHADOW_MAX;
    int total = depth + 1;
    if (levels <= 0) levels = total;
    hxe_jbuf b = { 0 };
    hxe_jb_add(&b, "{\"stackFrames\":[");
    int out = 0;
    for (int k = start; k < total && out < levels; k++, out++) {
        /* frame k: the PC for frame 0, else the call site under the k-th shadow entry */
        uint32_t addr = k == 0 ? c->pc * 2 : c->shadow[depth - k].ret * 2 - 2;
        bool irq = depth - 1 - k >= 0 && c->shadow[depth - 1 - k].irq;
        if (out) hxe_jb_add(&b, ",");
        hxe_jb_addf(&b, "{\"id\":%d,\"name\":", k);
        frame_name(d, &b, addr, irq);
        const hxe_line_range *r = hxe_lines_at(&d->lines, addr);
        if (r) {
            hxe_jb_addf(&b, ",\"line\":%u,\"column\":1,\"source\":{\"name\":", (unsigned)r->line);
            const char *f = d->lines.files[r->file], *slash = strrchr(f, '/');
            hxe_jb_str(&b, slash ? slash + 1 : f);
            hxe_jb_add(&b, ",\"path\":");
            put_path(d, &b, r->file);
            hxe_jb_add(&b, "}");
        } else {
            hxe_jb_add(&b, ",\"line\":0,\"column\":0");
        }
        hxe_jb_addf(&b, ",\"instructionPointerReference\":\"0x%04X\"}", (unsigned)addr);
    }
    hxe_jb_addf(&b, "],\"totalFrames\":%d}", total);
    respond(d, req, true, b.s, NULL);
    hxe_jb_free(&b);
}

static void var(hxe_jbuf *b, bool *first, const char *name, const char *value, const char *type) {
    if (!*first) hxe_jb_add(b, ",");
    *first = false;
    hxe_jb_add(b, "{\"name\":");
    hxe_jb_str(b, name);
    hxe_jb_add(b, ",\"value\":");
    hxe_jb_str(b, value);
    if (type) { hxe_jb_add(b, ",\"type\":"); hxe_jb_str(b, type); }
    hxe_jb_add(b, ",\"variablesReference\":0}");
}

static uint8_t peek(hxe_dap *d, uint32_t addr) {
    hxe_access a = { .kind = HXE_ACC_DEBUG, .debug = true };
    return hxe_read8(&d->m->data, addr, &a);
}

static void sreg_text(uint8_t s, char *out, size_t n) {
    const char *letters = "CZNVSHTI";
    char f[9];
    for (int i = 7; i >= 0; i--) f[7 - i] = (s & (1 << i)) ? letters[i] : '-';
    f[8] = 0;
    snprintf(out, n, "0x%02X %s", s, f);
}

/* a global's value: little-endian integers of 1, 2 or 4 bytes; bytes otherwise */
static void global_text(hxe_dap *d, const hxe_elf_sym *y, char *out, size_t n) {
    uint32_t a = y->value - 0x800000;
    if (y->size == 1 || y->size == 2 || y->size == 4) {
        uint32_t v = 0;
        for (uint32_t i = 0; i < y->size; i++) v |= (uint32_t)peek(d, a + i) << (8 * i);
        snprintf(out, n, "%u (0x%0*X)", (unsigned)v, (int)y->size * 2, (unsigned)v);
        return;
    }
    size_t k = 0;
    for (uint32_t i = 0; i < y->size && i < 32 && k + 4 < n; i++) k += (size_t)snprintf(out + k, n - k, "%s%02X", i ? " " : "", peek(d, a + i));
    if (y->size > 32 && k + 4 < n) snprintf(out + k, n - k, " ...");
}

static void req_scopes(hxe_dap *d, const hxe_json *req) {
    char body[400];
    snprintf(body, sizeof body,
             "{\"scopes\":[{\"name\":\"Registers\",\"variablesReference\":%d,\"expensive\":false},"
             "{\"name\":\"I/O registers\",\"variablesReference\":%d,\"expensive\":false},"
             "{\"name\":\"Globals\",\"variablesReference\":%d,\"expensive\":false}]}", REF_REGS, REF_IO, REF_GLOBALS);
    respond(d, req, true, body, NULL);
}

static void req_variables(hxe_dap *d, const hxe_json *req, const hxe_json *args) {
    int ref = (int)hxe_json_num(args, "variablesReference", 0);
    hxe_avr *c = &d->m->cpu;
    hxe_jbuf b = { 0 };
    bool first = true;
    char name[64], val[160];
    hxe_jb_add(&b, "{\"variables\":[");
    if (ref == REF_REGS) {
        for (int i = 0; i < 32; i++) {
            snprintf(name, sizeof name, "R%d", i);
            snprintf(val, sizeof val, "0x%02X (%u)", c->r[i], c->r[i]);
            var(&b, &first, name, val, "uint8_t");
        }
        sreg_text(c->sreg, val, sizeof val);
        var(&b, &first, "SREG", val, NULL);
        snprintf(val, sizeof val, "0x%04X", c->sp);
        var(&b, &first, "SP", val, NULL);
        const hxe_elf_sym *f = d->have_elf ? hxe_elf_func_at(&d->elf, c->pc * 2) : NULL;
        if (f) snprintf(val, sizeof val, "0x%04X (%s+%u)", (unsigned)(c->pc * 2), f->name, (unsigned)(c->pc * 2 - f->value));
        else snprintf(val, sizeof val, "0x%04X", (unsigned)(c->pc * 2));
        var(&b, &first, "PC", val, NULL);
        snprintf(val, sizeof val, "%llu", (unsigned long long)c->cycles);
        var(&b, &first, "cycles", val, NULL);
        snprintf(val, sizeof val, "%.9f s", hxe_seconds(d->b->sched.now));
        var(&b, &first, "time", val, NULL);
    } else if (ref == REF_IO) {
        for (uint32_t a = 0x20; a < 0x100; a++) {
            const hxe_io_slot *s = hxe_space_slot(&d->m->data, a);
            if (!s || !s->name) continue;
            snprintf(val, sizeof val, "0x%02X", peek(d, a));
            var(&b, &first, s->name, val, NULL);
        }
    } else if (ref == REF_GLOBALS && d->have_elf) {
        for (int i = 0; i < d->elf.nsyms; i++) {
            const hxe_elf_sym *y = &d->elf.syms[i];
            if (y->type != 1 || y->value < 0x800000 || !y->size) continue;
            global_text(d, y, val, sizeof val);
            var(&b, &first, y->name, val, NULL);
        }
    }
    hxe_jb_add(&b, "]}");
    respond(d, req, true, b.s, NULL);
    hxe_jb_free(&b);
}

static bool eval(hxe_dap *d, const char *expr, char *out, size_t n) {
    hxe_avr *c = &d->m->cpu;
    while (isspace((unsigned char)*expr)) expr++;
    char e[128];
    snprintf(e, sizeof e, "%s", expr);
    for (size_t k = strlen(e); k && isspace((unsigned char)e[k - 1]); k--) e[k - 1] = 0;
    if ((e[0] == 'r' || e[0] == 'R') && isdigit((unsigned char)e[1])) {
        int r = atoi(e + 1);
        if (r >= 0 && r < 32) { snprintf(out, n, "0x%02X (%u)", c->r[r], c->r[r]); return true; }
    }
    if (!strcmp(e, "SREG") || !strcmp(e, "sreg")) { sreg_text(c->sreg, out, n); return true; }
    if (!strcmp(e, "SP") || !strcmp(e, "sp")) { snprintf(out, n, "0x%04X", c->sp); return true; }
    if (!strcmp(e, "PC") || !strcmp(e, "pc")) { snprintf(out, n, "0x%04X", (unsigned)(c->pc * 2)); return true; }
    if (!strcmp(e, "time")) { snprintf(out, n, "%.9f s", hxe_seconds(d->b->sched.now)); return true; }
    if (!strcmp(e, "cycles")) { snprintf(out, n, "%llu", (unsigned long long)c->cycles); return true; }
    if (e[0] == '*') {
        char *end;
        unsigned long a = strtoul(e + 1, &end, 0);
        if (*end || end == e + 1) return false;
        snprintf(out, n, "0x%02X", peek(d, (uint32_t)a));
        return true;
    }
    for (uint32_t a = 0x20; a < 0x100; a++) {
        const hxe_io_slot *s = hxe_space_slot(&d->m->data, a);
        if (s && s->name && !strcmp(s->name, e)) { snprintf(out, n, "0x%02X", peek(d, a)); return true; }
    }
    if (d->have_elf) {
        const hxe_elf_sym *y = hxe_elf_find(&d->elf, e);
        if (y && y->type == 1 && y->value >= 0x800000) { global_text(d, y, out, n); return true; }
        if (y && (y->type == 2 || y->type == 0)) { snprintf(out, n, "0x%04X (a function)", (unsigned)y->value); return true; }
    }
    return false;
}

static void req_evaluate(hxe_dap *d, const hxe_json *req, const hxe_json *args) {
    const char *expr = hxe_json_str(args, "expression", "");
    char val[200];
    if (!d->m || !eval(d, expr, val, sizeof val)) {
        respond(d, req, false, NULL, "hxemu evaluates registers (R0-R31, SREG, SP, PC), I/O registers, globals and *ADDRESS");
        return;
    }
    hxe_jbuf b = { 0 };
    hxe_jb_add(&b, "{\"result\":");
    hxe_jb_str(&b, val);
    hxe_jb_add(&b, ",\"variablesReference\":0}");
    respond(d, req, true, b.s, NULL);
    hxe_jb_free(&b);
}

void hxe_dap_handle(hxe_dap *d, const char *text, size_t len) {
    hxe_json req;
    if (hxe_json_parse(text, len, &req)) { output(d, "console", "hxemu: a message that isn't JSON; ignored\n"); return; }
    const char *cmd = hxe_json_str(&req, "command", "");
    const hxe_json *args = hxe_json_get(&req, "arguments");
    bool need_machine = strcmp(cmd, "initialize") && strcmp(cmd, "launch") && strcmp(cmd, "disconnect") &&
                        strcmp(cmd, "terminate") && strcmp(cmd, "setBreakpoints") && strcmp(cmd, "setExceptionBreakpoints");
    if (strcmp(hxe_json_str(&req, "type", ""), "request")) { hxe_json_free(&req); return; }
    if (need_machine && !d->m) { respond(d, &req, false, NULL, "not launched"); hxe_json_free(&req); return; }

    if (!strcmp(cmd, "initialize")) {
        respond(d, &req, true, "{\"supportsConfigurationDoneRequest\":true,\"supportsEvaluateForHovers\":true,"
                               "\"supportsTerminateRequest\":true,\"supportsSetVariable\":false}", NULL);
    } else if (!strcmp(cmd, "launch")) req_launch(d, &req, args);
    else if (!strcmp(cmd, "setBreakpoints")) req_set_breakpoints(d, &req, args);
    else if (!strcmp(cmd, "setExceptionBreakpoints")) respond(d, &req, true, "{\"breakpoints\":[]}", NULL);
    else if (!strcmp(cmd, "configurationDone")) req_configuration_done(d, &req);
    else if (!strcmp(cmd, "threads")) respond(d, &req, true, "{\"threads\":[{\"id\":1,\"name\":\"atmega328p\"}]}", NULL);
    else if (!strcmp(cmd, "stackTrace")) req_stack_trace(d, &req, args);
    else if (!strcmp(cmd, "scopes")) req_scopes(d, &req);
    else if (!strcmp(cmd, "variables")) req_variables(d, &req, args);
    else if (!strcmp(cmd, "evaluate")) req_evaluate(d, &req, args);
    else if (!strcmp(cmd, "continue") || !strcmp(cmd, "next") || !strcmp(cmd, "stepIn") || !strcmp(cmd, "stepOut")) {
        if (d->state != ST_STOPPED) { respond(d, &req, false, NULL, "not stopped"); }
        else {
            int step = !strcmp(cmd, "next") ? STEP_OVER : !strcmp(cmd, "stepIn") ? STEP_IN :
                       !strcmp(cmd, "stepOut") ? STEP_OUT : STEP_NONE;
            respond(d, &req, true, step == STEP_NONE ? "{\"allThreadsContinued\":true}" : NULL, NULL);
            resume(d, step);
            event(d, "continued", "{\"threadId\":1,\"allThreadsContinued\":true}");
        }
    } else if (!strcmp(cmd, "pause")) {
        respond(d, &req, true, NULL, NULL);
        if (d->state == ST_RUNNING) { d->m->cpu.state = HXE_AVR_STOPPED; d->m->cpu.stop = HXE_AVR_STOP_REQUEST; stopped(d, "pause", NULL); }
    } else if (!strcmp(cmd, "disconnect") || !strcmp(cmd, "terminate")) {
        respond(d, &req, true, NULL, NULL);
        if (!strcmp(cmd, "terminate") && d->state != ST_EXITED) event(d, "terminated", NULL);
        d->done = true;
    } else {
        char msg[120];
        snprintf(msg, sizeof msg, "hxemu doesn't do %s", cmd);
        respond(d, &req, false, NULL, msg);
    }
    hxe_json_free(&req);
}

hxe_dap *hxe_dap_new(hxe_dap_send_fn send, void *ctx) {
    hxe_dap *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->send = send;
    d->ctx = ctx;
    hxe_log_set(on_log, d);
    return d;
}

void hxe_dap_free(hxe_dap *d) {
    if (!d) return;
    hxe_log_set(NULL, NULL);
    if (d->b) {
        char err[300];
        if (hxe_board_close(d->b, err, sizeof err)) fprintf(stderr, "hxemu-dap: %s\n", err);
        hxe_board_free(d->b);
    }
    if (d->have_elf) { hxe_lines_free(&d->lines); hxe_elf_close(&d->elf); }
    for (int i = 0; i < d->nbps; i++) { free(d->bps[i].path); free(d->bps[i].lines); }
    free(d->bps);
    free(d->cwd);
    hxe_jb_free(&d->out);
    free(d);
}
