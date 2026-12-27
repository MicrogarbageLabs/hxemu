/* tests/dap.c -- hxemu as a debug adapter, driven the way hxide's debugger
 * drives lldb-dap: initialize, launch, breakpoints, configurationDone, then
 * stops, stack traces, variables, evaluation and steps, on fw/tick.c and
 * fw/hello.c (their ELFs from tests/fw_debug.h, written to the test's folder).
 * hxci tests. */
#define _DEFAULT_SOURCE        /* realpath */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "dap"
#include "hxtests.h"
#include "debug/hxe_dap.h"
#include "debug/hxe_json.h"
#include "fw_debug.h"

#define SLEEP_LINE FW_SLEEP_LINE   /* sleep_cpu() in fw/m328p.h, inlined into main (fw/build.sh finds it) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the client side ---- */

static char *msgs[4096];
static int nmsgs;
static int seq;
static hxe_dap *dap;

static void on_send(void *ctx, const char *json, size_t len) {
    (void)ctx;
    if (nmsgs < 4096) { msgs[nmsgs] = malloc(len + 1); memcpy(msgs[nmsgs], json, len); msgs[nmsgs][len] = 0; nmsgs++; }
}

static void reset(void) {
    for (int i = 0; i < nmsgs; i++) free(msgs[i]);
    nmsgs = 0;
    seq = 0;
    if (dap) hxe_dap_free(dap);
    dap = hxe_dap_new(on_send, NULL);
}

/* send a request; returns the index of the first message it caused */
static int request(const char *cmd, const char *args) {
    char buf[2048];
    snprintf(buf, sizeof buf, "{\"seq\":%d,\"type\":\"request\",\"command\":\"%s\",\"arguments\":%s}", ++seq, cmd, args ? args : "{}");
    int first = nmsgs;
    hxe_dap_handle(dap, buf, strlen(buf));
    return first;
}

/* run until the adapter stops or exits, up to limit of simulated time */
static void run(hxe_time limit) {
    hxe_time spent = 0;
    while (hxe_dap_running(dap) && spent < limit) { hxe_dap_run(dap, HXE_MS(1)); spent += HXE_MS(1); }
}

/* the first message from index from on that is the response to cmd, or the event ev */
static int find(int from, const char *type, const char *name, hxe_json *out) {
    for (int i = from; i < nmsgs; i++) {
        hxe_json j;
        if (hxe_json_parse(msgs[i], strlen(msgs[i]), &j)) continue;
        const char *t = hxe_json_str(&j, "type", "");
        const char *n = !strcmp(t, "response") ? hxe_json_str(&j, "command", "") : hxe_json_str(&j, "event", "");
        if (!strcmp(t, type) && !strcmp(n, name)) { *out = j; return i; }
        hxe_json_free(&j);
    }
    memset(out, 0, sizeof *out);
    return -1;
}

static const hxe_json *body(const hxe_json *j) { return hxe_json_get(j, "body"); }

static char elf_path[512];

static void write_elf(const unsigned char *img, size_t len, const char *name) {
    snprintf(elf_path, sizeof elf_path, "%s/%s", hxtests_dir(), name);
    FILE *f = fopen(elf_path, "wb");
    HXREQUIRE(f != NULL);
    fwrite(img, 1, len, f);
    fclose(f);
}

/* initialize and launch: cwd, the args array's JSON, stopOnEntry */
static void start_with(const unsigned char *img, size_t len, const char *name, const char *cwd, const char *argv_json, bool entry) {
    reset();
    write_elf(img, len, name);
    hxe_json j;
    int at = request("initialize", "{\"clientID\":\"hxide\",\"linesStartAt1\":true}");
    HXREQUIRE(find(at, "response", "initialize", &j) >= 0);
    HXCHECK(hxe_json_bool(body(&j), "supportsConfigurationDoneRequest", false));
    hxe_json_free(&j);
    char args[1800];
    snprintf(args, sizeof args, "{\"program\":\"%s\",\"cwd\":\"%s\",\"args\":%s,\"stopOnEntry\":%s}",
             elf_path, cwd, argv_json, entry ? "true" : "false");
    at = request("launch", args);
    HXREQUIRE(find(at, "response", "launch", &j) >= 0);
    if (!hxe_json_bool(&j, "success", false)) hxtests_note("launch: %s", hxe_json_str(&j, "message", "?"));
    HXREQUIRE(hxe_json_bool(&j, "success", false));
    hxe_json_free(&j);
    HXREQUIRE(find(at, "event", "initialized", &j) >= 0);
    hxe_json_free(&j);
}

static void start(const unsigned char *img, size_t len, const char *name) {
    start_with(img, len, name, "/proj", "[\"--clock\",\"16MHz\"]", false);
}

/* every output event of category from index from on, joined */
static void outputs(int from, const char *category, char *all, size_t n) {
    all[0] = 0;
    for (int i = from; i < nmsgs; i++) {
        hxe_json j;
        if (hxe_json_parse(msgs[i], strlen(msgs[i]), &j)) continue;
        if (!strcmp(hxe_json_str(&j, "event", ""), "output") && !strcmp(hxe_json_str(body(&j), "category", ""), category))
            strncat(all, hxe_json_str(body(&j), "output", ""), n - strlen(all) - 1);
        hxe_json_free(&j);
    }
}

static int set_bps(const char *path, const char *lines_json, hxe_json *resp) {
    char args[512];
    snprintf(args, sizeof args, "{\"source\":{\"path\":\"%s\"},\"breakpoints\":%s}", path, lines_json);
    int at = request("setBreakpoints", args);
    return find(at, "response", "setBreakpoints", resp);
}

/* the top frame's function name and line */
static void top_frame(char *name, size_t n, int *line, char *path, size_t pn) {
    hxe_json j;
    int at = request("stackTrace", "{\"threadId\":1}");
    HXREQUIRE(find(at, "response", "stackTrace", &j) >= 0);
    const hxe_json *frames = hxe_json_get(body(&j), "stackFrames");
    HXREQUIRE(frames && frames->n >= 1);
    snprintf(name, n, "%s", hxe_json_str(&frames->kids[0], "name", ""));
    *line = (int)hxe_json_num(&frames->kids[0], "line", 0);
    if (path) snprintf(path, pn, "%s", hxe_json_str(hxe_json_get(&frames->kids[0], "source"), "path", ""));
    hxe_json_free(&j);
}

static void evaluate(const char *expr, char *out, size_t n) {
    char args[256];
    snprintf(args, sizeof args, "{\"expression\":\"%s\",\"context\":\"watch\"}", expr);
    hxe_json j;
    int at = request("evaluate", args);
    HXREQUIRE(find(at, "response", "evaluate", &j) >= 0);
    snprintf(out, n, "%s", hxe_json_bool(&j, "success", false) ? hxe_json_str(body(&j), "result", "") : "(error)");
    hxe_json_free(&j);
}

/* ---- tests ---- */

HXTEST(breakpoint_in_an_interrupt_and_the_backtrace) {
    start(fw_tick_elf, sizeof fw_tick_elf, "tick.elf");
    hxe_json j;
    HXREQUIRE(set_bps("/proj/fw/tick.c", "[{\"line\":10}]", &j) >= 0);
    const hxe_json *bp = &hxe_json_get(body(&j), "breakpoints")->kids[0];
    HXCHECK(hxe_json_bool(bp, "verified", false));
    HXCHECK_EQ_INT((int)hxe_json_num(bp, "line", 0), 10);
    hxe_json_free(&j);
    int at = request("configurationDone", NULL);
    run(HXE_MS(50));
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    HXCHECK_EQ_STR(hxe_json_str(body(&j), "reason", ""), "breakpoint");
    hxe_json_free(&j);

    /* the interrupt handler, over main's sleep loop, over the start-up */
    at = request("stackTrace", "{\"threadId\":1}");
    HXREQUIRE(find(at, "response", "stackTrace", &j) >= 0);
    const hxe_json *f = hxe_json_get(body(&j), "stackFrames");
    HXREQUIRE(f && f->n == 3);
    HXCHECK_EQ_STR(hxe_json_str(&f->kids[0], "name", ""), "__vector_14 (interrupt)");
    HXCHECK_EQ_INT((int)hxe_json_num(&f->kids[0], "line", 0), 10);
    HXCHECK_EQ_STR(hxe_json_str(hxe_json_get(&f->kids[0], "source"), "path", ""), "/proj/fw/tick.c");
    /* main, interrupted just after its SLEEP: that instruction is sleep_cpu() from fw/m328p.h,
       inlined into main's loop on line 23, and the line table says so (showing it as main's
       line 23 needs .debug_info's inlining records, which aren't read yet) */
    HXCHECK_EQ_STR(hxe_json_str(&f->kids[1], "name", ""), "main");
    HXCHECK_EQ_STR(hxe_json_str(hxe_json_get(&f->kids[1], "source"), "name", ""), "m328p.h");
    HXCHECK_EQ_INT((int)hxe_json_num(&f->kids[1], "line", 0), SLEEP_LINE);
    HXCHECK_EQ_STR(hxe_json_str(&f->kids[2], "name", ""), "__init");
    HXCHECK_EQ_STR(hxe_json_str(hxe_json_get(&f->kids[2], "source"), "name", ""), "crt0.S");
    hxe_json_free(&j);

    char v[200];
    evaluate("ticks", v, sizeof v);
    HXCHECK_EQ_STR(v, "0 (0x00)");                     /* the first tick, before ticks++ */
    evaluate("OCR0A", v, sizeof v);
    HXCHECK_EQ_STR(v, "0xF9");
    evaluate("nonsense", v, sizeof v);
    HXCHECK_EQ_STR(v, "(error)");

    /* continue: the next tick, 1 ms later */
    at = request("continue", "{\"threadId\":1}");
    run(HXE_MS(5));
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    hxe_json_free(&j);
    evaluate("ticks", v, sizeof v);
    HXCHECK_EQ_STR(v, "1 (0x01)");
    evaluate("time", v, sizeof v);
    double t = atof(v);
    HXCHECK(t > 0.0019 && t < 0.0021);                 /* the second tick: 2 ms after the timer started */

    /* step out of the handler: back in main's loop */
    at = request("stepOut", "{\"threadId\":1}");
    run(HXE_MS(5));
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    HXCHECK_EQ_STR(hxe_json_str(body(&j), "reason", ""), "step");
    hxe_json_free(&j);
    char name[100];
    int line;
    top_frame(name, sizeof name, &line, NULL, 0);
    HXCHECK_EQ_STR(name, "main");
    HXCHECK_EQ_INT(line, SLEEP_LINE);                          /* back after the inlined SLEEP, as above */
    request("disconnect", NULL);
    HXCHECK(hxe_dap_done(dap));
}

HXTEST(line_breakpoint_next_and_variables) {
    start(fw_tick_elf, sizeof fw_tick_elf, "tick.elf");
    hxe_json j;
    HXREQUIRE(set_bps("fw/tick.c", "[{\"line\":24}]", &j) >= 0);    /* PORTB = 1, after ten ticks */
    hxe_json_free(&j);
    int at = request("configurationDone", NULL);
    run(HXE_MS(50));
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    hxe_json_free(&j);
    char name[100], path[300], v[200];
    int line;
    top_frame(name, sizeof name, &line, path, sizeof path);
    HXCHECK_EQ_STR(name, "main");
    HXCHECK_EQ_INT(line, 24);
    evaluate("ticks", v, sizeof v);
    HXCHECK_EQ_STR(v, "10 (0x0A)");
    evaluate("PORTB", v, sizeof v);
    HXCHECK_EQ_STR(v, "0x00");                         /* not written yet */

    /* next: over line 24, to the receive loop */
    at = request("next", "{\"threadId\":1}");
    run(HXE_MS(5));
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    HXCHECK_EQ_STR(hxe_json_str(body(&j), "reason", ""), "step");
    hxe_json_free(&j);
    top_frame(name, sizeof name, &line, NULL, 0);
    HXCHECK(line > 24 && line <= 26);
    evaluate("PORTB", v, sizeof v);
    HXCHECK_EQ_STR(v, "0x01");

    /* the scopes and what's in them */
    at = request("scopes", "{\"frameId\":0}");
    HXREQUIRE(find(at, "response", "scopes", &j) >= 0);
    const hxe_json *sc = hxe_json_get(body(&j), "scopes");
    HXREQUIRE(sc && sc->n == 3);
    HXCHECK_EQ_STR(hxe_json_str(&sc->kids[0], "name", ""), "Registers");
    hxe_json_free(&j);
    at = request("variables", "{\"variablesReference\":2}");
    HXREQUIRE(find(at, "response", "variables", &j) >= 0);
    const hxe_json *vars = hxe_json_get(body(&j), "variables");
    bool saw_tccr0a = false;
    for (int i = 0; vars && i < vars->n; i++)
        if (!strcmp(hxe_json_str(&vars->kids[i], "name", ""), "TCCR0A"))
            saw_tccr0a = !strcmp(hxe_json_str(&vars->kids[i], "value", ""), "0x02");
    HXCHECK(saw_tccr0a);
    hxe_json_free(&j);
    at = request("variables", "{\"variablesReference\":3}");
    HXREQUIRE(find(at, "response", "variables", &j) >= 0);
    vars = hxe_json_get(body(&j), "variables");
    bool saw_ticks = false;
    for (int i = 0; vars && i < vars->n; i++) if (!strcmp(hxe_json_str(&vars->kids[i], "name", ""), "ticks")) saw_ticks = true;
    HXCHECK(saw_ticks);
    hxe_json_free(&j);

    /* pause while it sleeps waiting for a byte */
    at = request("continue", "{\"threadId\":1}");
    run(HXE_MS(3));
    HXCHECK(hxe_dap_running(dap));
    at = request("pause", "{\"threadId\":1}");
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    HXCHECK_EQ_STR(hxe_json_str(body(&j), "reason", ""), "pause");
    hxe_json_free(&j);
}

HXTEST(uart_output_and_exit) {
    start(fw_hello_elf, sizeof fw_hello_elf, "hello.elf");
    int at = request("configurationDone", NULL);
    run(HXE_MS(50));
    HXCHECK(!hxe_dap_running(dap));
    /* the UART's lines as output events, then exited with main's return value */
    char all[256] = "";
    for (int i = at; i < nmsgs; i++) {
        hxe_json j;
        if (hxe_json_parse(msgs[i], strlen(msgs[i]), &j)) continue;
        if (!strcmp(hxe_json_str(&j, "event", ""), "output") && !strcmp(hxe_json_str(body(&j), "category", ""), "stdout"))
            strncat(all, hxe_json_str(body(&j), "output", ""), sizeof all - strlen(all) - 1);
        hxe_json_free(&j);
    }
    HXCHECK_EQ_STR(all, "hello, hxemu\n9600\n");
    hxe_json j;
    HXREQUIRE(find(at, "event", "exited", &j) >= 0);
    HXCHECK_EQ_INT((int)hxe_json_num(body(&j), "exitCode", -1), 0);
    hxe_json_free(&j);
    HXREQUIRE(find(at, "event", "terminated", &j) >= 0);
    hxe_json_free(&j);
}

/* an Arduino board by FQBN (the stand-in core in tests/arduino): its
   bootloader runs first, and stopOnEntry stops where it hands over to the
   sketch, at address 0, not in the bootloader */
HXTEST(fqbn_launch_stops_on_entry_past_the_bootloader) {
    char core[1024], rel[1024], argv[2600];
    const char *f = __FILE__, *slash = strrchr(f, '/');
    snprintf(rel, sizeof rel, "%.*s/arduino", slash ? (int)(slash - f) : 5, slash ? f : "tests");
    if (!realpath(rel, core)) snprintf(core, sizeof core, "%s", rel);
    snprintf(argv, sizeof argv, "[\"--fqbn\",\"arduino:avr:uno\",\"--arduino\",\"%s\"]", core);
    start_with(fw_tick_elf, sizeof fw_tick_elf, "tick.elf", "/proj", argv, true);
    char con[2048];
    outputs(0, "console", con, sizeof con);
    HXCHECK(strstr(con, "(arduino:avr:uno), with its bootloader") != NULL);
    char pc[32];
    evaluate("PC", pc, sizeof pc);
    HXCHECK_EQ_STR(pc, "0x7E00");                       /* reset starts in the bootloader (BOOTRST) */
    int at = request("configurationDone", NULL);
    run(HXE_MS(50));
    hxe_json j;
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    HXCHECK_EQ_STR(hxe_json_str(body(&j), "reason", ""), "entry");
    hxe_json_free(&j);
    evaluate("PC", pc, sizeof pc);
    HXCHECK_EQ_STR(pc, "0x0000");
    /* and on to a line in the sketch */
    HXREQUIRE(set_bps("/proj/fw/tick.c", "[{\"line\":24}]", &j) >= 0);
    hxe_json_free(&j);
    at = request("continue", "{\"threadId\":1}");
    run(HXE_MS(50));
    HXREQUIRE(find(at, "event", "stopped", &j) >= 0);
    HXCHECK_EQ_STR(hxe_json_str(body(&j), "reason", ""), "breakpoint");
    hxe_json_free(&j);
    char name[64], val[64];
    int line;
    top_frame(name, sizeof name, &line, NULL, 0);
    HXCHECK_EQ_STR(name, "main");
    HXCHECK_EQ_INT(line, 24);
    evaluate("ticks", val, sizeof val);
    HXCHECK_EQ_STR(val, "10 (0x0A)");
}

/* a board file, relative to cwd: its parts and stimulus run under the
   debugger, and the launch's program replaces the board's firmware */
HXTEST(board_file_launch_with_parts_and_stimulus) {
    char p[1200];
    snprintf(p, sizeof p, "%s/board.cfg", hxtests_dir());
    FILE *fb = fopen(p, "wb");
    HXREQUIRE(fb != NULL);
    fputs("[board]\nstimulus = in.stim\n[chip.u1]\ntype = atmega328p\nclock = 16MHz\nfirmware = not-this.hex\n"
          "[device.pb0]\ntype = probe\npin = u1.PB0\n", fb);
    fclose(fb);
    snprintf(p, sizeof p, "%s/in.stim", hxtests_dir());
    fb = fopen(p, "wb");
    HXREQUIRE(fb != NULL);
    fputs("15ms u1.uart0 = \"ok.\"\n", fb);
    fclose(fb);
    start_with(fw_tick_elf, sizeof fw_tick_elf, "tick.elf", hxtests_dir(), "[\"--board\",\"board.cfg\"]", false);
    int at = request("configurationDone", NULL);
    run(HXE_MS(100));
    HXCHECK(!hxe_dap_running(dap));
    char out[256], con[2048];
    outputs(at, "stdout", out, sizeof out);
    HXCHECK_EQ_STR(out, "ok.");                          /* the stimulus typed it; the firmware echoed it */
    outputs(at, "console", con, sizeof con);
    HXCHECK(strstr(con, " pb0 1") != NULL);              /* the probe saw PB0 go high after 10 ticks */
    hxe_json j;
    HXREQUIRE(find(at, "event", "exited", &j) >= 0);
    HXCHECK_EQ_INT((int)hxe_json_num(body(&j), "exitCode", -1), 0);
    hxe_json_free(&j);
}

HXTEST(json_round_trip) {
    hxe_json j;
    const char *t = "{\"a\":[1,2.5,-3e2],\"s\":\"q\\\"\\u00e9\\n\",\"b\":true,\"n\":null,\"o\":{}}";
    HXREQUIRE(hxe_json_parse(t, strlen(t), &j) == 0);
    const hxe_json *a = hxe_json_get(&j, "a");
    HXCHECK(a && a->n == 3 && a->kids[2].num == -300);
    HXCHECK_EQ_STR(hxe_json_str(&j, "s", ""), "q\"\xc3\xa9\n");
    HXCHECK(hxe_json_bool(&j, "b", false));
    hxe_jbuf b = { 0 };
    hxe_jb_str(&b, hxe_json_str(&j, "s", ""));
    HXCHECK_EQ_STR(b.s, "\"q\\\"\xc3\xa9\\n\"");
    hxe_jb_free(&b);
    hxe_json_free(&j);
    HXCHECK(hxe_json_parse("{\"a\":}", 6, &j) != 0);
    HXCHECK(hxe_json_parse("[1,2", 4, &j) != 0);
}

HXTESTS_MAIN()
