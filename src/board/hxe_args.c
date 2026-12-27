/* hxe_args.c */
#include "hxe_args.h"
#include "core/hxe_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int add(hxe_args *a, const char *fmt, ...) HXE_PRINTF(2, 3);
static int add(hxe_args *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(a->ini + a->n, sizeof a->ini - a->n, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof a->ini - a->n) { snprintf(a->err, sizeof a->err, "too many options"); return -1; }
    a->n += (size_t)n;
    return 0;
}

/* values go in quotes, so '#' or ';' in a path isn't a comment */
static int ok(hxe_args *a, const char *s) {
    if (strchr(s, '"') || strchr(s, '\n')) { snprintf(a->err, sizeof a->err, "%s: no quotes or newlines, please", s); return 0; }
    return 1;
}

void hxe_args_init(hxe_args *a) {
    memset(a, 0, sizeof *a);
    add(a, "[chip]\n");
}

int hxe_args_take(hxe_args *a, int argc, char **argv, int *i) {
    const char *o = argv[*i], *v = *i + 1 < argc ? argv[*i + 1] : NULL;
    static const struct { const char *opt, *key; } chip[] = {
        { "--mcu", "type" }, { "--fqbn", "fqbn" }, { "--arduino", "arduino" }, { "--clock", "clock" }, { "--avcc", "avcc" }, { "--aref", "aref" }, { "--eeprom", "eeprom" } };
    for (size_t k = 0; k < sizeof chip / sizeof chip[0]; k++) {
        if (strcmp(o, chip[k].opt)) continue;
        if (!v) { snprintf(a->err, sizeof a->err, "%s needs a value", o); return -1; }
        if (!ok(a, v) || add(a, "%s = \"%s\"\n", chip[k].key, v)) return -1;
        (*i)++;
        return 1;
    }
    bool takes = !strcmp(o, "--board") || !strcmp(o, "--stimulus") || !strcmp(o, "--trace") || !strcmp(o, "--analog") ||
                 !strcmp(o, "--bme280") || !strcmp(o, "--buzzer") || !strcmp(o, "--wav");
    if (takes && !v) { snprintf(a->err, sizeof a->err, "%s needs a value", o); return -1; }
    if (takes) (*i)++;
    if (!strcmp(o, "--board")) { a->board = v; return 1; }
    if (!strcmp(o, "--stimulus")) { a->stimulus = v; return 1; }
    if (!strcmp(o, "--buzzer")) { a->buzzer = v; return ok(a, v) ? 1 : -1; }
    if (!strcmp(o, "--wav")) { a->wav = v; return ok(a, v) ? 1 : -1; }
    if (!strcmp(o, "--trace")) {
        if (!ok(a, v) || strlen(v) > 16) return -1;
        return add(a, "[device.%s]\ntype = probe\npin = \"%s\"\n[chip]\n", v, v) ? -1 : 1;
    }
    if (!strcmp(o, "--analog")) {
        const char *eq = strchr(v, '=');
        if (!eq || eq == v || eq - v > 8 || !ok(a, v)) { snprintf(a->err, sizeof a->err, "--analog A0=2.5"); return -1; }
        return add(a, "[device.analog%d]\ntype = analog\npin = \"%.*s\"\nvolts = \"%s\"\n[chip]\n",
                   a->nanalog++, (int)(eq - v), v, eq + 1) ? -1 : 1;
    }
    if (!strcmp(o, "--bme280")) {
        double t, p, h;
        if (sscanf(v, "%lf,%lf,%lf", &t, &p, &h) != 3) { snprintf(a->err, sizeof a->err, "--bme280 T,P,H (21.5,101325,40)"); return -1; }
        return add(a, "[device.bme280]\ntype = bme280\nbus = twi\ntemperature = %.17g\npressure = %.17g\nhumidity = %.17g\n[chip]\n",
                   t, p, h) ? -1 : 1;
    }
    if (o[0] == '-' && o[1]) return 0;
    if (!ok(a, o)) return -1;
    return add(a, "firmware = \"%s\"\n", o) ? -1 : 1;
}

/* path against dir, unless it's absolute (or dir is the working directory) */
static void rel(char *out, size_t n, const char *dir, const char *path) {
    bool abs = path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
    if (abs || !strcmp(dir, ".")) snprintf(out, n, "%s", path);
    else snprintf(out, n, "%s/%s", dir, path);
}

hxe_board *hxe_args_board(hxe_args *a, char *err, size_t errlen) {
    if (a->wav && !a->buzzer) { snprintf(err, errlen, "--wav needs --buzzer PIN"); return NULL; }
    if (a->buzzer) {
        if (add(a, "[device.buzzer]\ntype = buzzer\npin = \"%s\"\n", a->buzzer) ||
            (a->wav && add(a, "wav = \"%s\"\n", a->wav))) { snprintf(err, errlen, "%s", a->err); return NULL; }
        a->buzzer = NULL;
    }
    hxe_board *b = hxe_board_new();
    if (!b) { snprintf(err, errlen, "out of memory"); return NULL; }
    const char *dir = a->dir ? a->dir : ".";
    char board[4096], stim[4096];
    if (a->board) rel(board, sizeof board, dir, a->board);
    if (a->stimulus) rel(stim, sizeof stim, dir, a->stimulus);
    if ((a->board && hxe_board_add_file(b, board, err, errlen)) ||
        hxe_board_add(b, a->ini, "the command line", dir, err, errlen) ||
        hxe_board_build(b, err, errlen) ||
        (a->stimulus && hxe_board_stimulus_file(b, stim, err, errlen))) {
        hxe_board_free(b);
        return NULL;
    }
    return b;
}
