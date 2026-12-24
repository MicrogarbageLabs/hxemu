/* hxe_log.c */
#include "hxe_log.h"

#include <stdarg.h>
#include <stdio.h>

static hxe_log_fn sink;
static void *sink_ctx;
static hxe_log_level threshold = HXE_INFO;

void hxe_log_set(hxe_log_fn fn, void *ctx) { sink = fn; sink_ctx = ctx; }
void hxe_log_threshold(hxe_log_level lvl) { threshold = lvl; }

void hxe_log(hxe_log_level lvl, const char *fmt, ...) {
    if (lvl < threshold) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (sink) { sink(sink_ctx, lvl, buf); return; }
    static const char *tag[] = { "debug", "info", "warning", "error" };
    fprintf(stderr, "hxemu: %s: %s\n", tag[lvl], buf);
}
