/* tools/hxemu_dap.c -- hxemu as a debug adapter on stdin and stdout: the
 * Debug Adapter Protocol's framing (a Content-Length header, a blank line, a
 * JSON body) around src/debug/hxe_dap.c. A DAP client starts it the way it
 * starts lldb-dap; for hxide, HXIDE_LLDB_DAP=path/to/hxemu-dap, and the
 * project's program is the firmware ELF and its args = the board options
 * (--fqbn arduino:avr:uno, --board board.cfg).
 *
 * While the firmware runs, the chip advances in slices of simulated time and
 * requests (pause, breakpoints) are read between them. Messages from the
 * emulator itself go to stderr and, as console output, to the client. */
#define _POSIX_C_SOURCE 200809L
#include "debug/hxe_dap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/select.h>
#include <unistd.h>
#endif

static void send_msg(void *ctx, const char *json, size_t len) {
    (void)ctx;
    printf("Content-Length: %zu\r\n\r\n", len);
    fwrite(json, 1, len, stdout);
    fflush(stdout);
}

/* one message from stdin; NULL at the end of input */
static char *read_msg(size_t *len) {
    char line[256];
    size_t n = 0;
    int have = 0;
    for (;;) {
        if (!fgets(line, sizeof line, stdin)) return NULL;
        if (!strcmp(line, "\r\n") || !strcmp(line, "\n")) { if (have) break; continue; }
        if (!strncmp(line, "Content-Length:", 15)) { n = strtoul(line + 15, NULL, 10); have = 1; }
    }
    if (n > 64u * 1024 * 1024) return NULL;
    char *body = malloc(n + 1);
    if (!body) return NULL;
    if (fread(body, 1, n, stdin) != n) { free(body); return NULL; }
    body[n] = 0;
    *len = n;
    return body;
}

/* whether a request is waiting (stdin is buffered: check the buffer, then the descriptor) */
static int input_waiting(void) {
#ifndef _WIN32
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(0, &fds);
    struct timeval tv = { 0, 0 };
    return select(1, &fds, NULL, NULL, &tv) > 0;
#else
    return 0;   /* Windows: requests are read only while stopped, for now */
#endif
}

int main(void) {
    setvbuf(stdin, NULL, _IONBF, 0);       /* unbuffered, so select sees what's waiting */
    hxe_dap *d = hxe_dap_new(send_msg, NULL);
    if (!d) return 1;
    while (!hxe_dap_done(d)) {
        if (hxe_dap_running(d) && !input_waiting()) {
            hxe_dap_run(d, HXE_MS(5));
            continue;
        }
        size_t len;
        char *msg = read_msg(&len);
        if (!msg) break;
        hxe_dap_handle(d, msg, len);
        free(msg);
    }
    hxe_dap_free(d);
    return 0;
}
