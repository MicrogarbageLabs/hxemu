/* hxe_dap.h -- hxemu as a debug adapter: the Debug Adapter Protocol on top of
 * an emulated chip, so a DAP client (hxide's debugger, VS Code) debugs
 * firmware in hxemu the way it debugs a program through lldb-dap.
 *
 * launch   program = the firmware ELF (its DWARF gives the source lines, its
 *          symbols the names); args = hxemu's board options (hxe_args.h:
 *          --board, --fqbn, --stimulus, --mcu, --clock, the quick parts),
 *          relative paths against cwd; program replaces the board's
 *          firmware. stopOnEntry: behind a bootloader, where it jumps to
 *          the sketch. USART0's output comes back as output events, part
 *          traces as console output; the stimulus's stop or the board's
 *          time ends the session.
 * breakpoints  on source lines, through the ELF's line table (a line with no
 *          code slides to the next one that has some).
 * stepping next, stepIn, stepOut by source line. Calls and returns come from
 *          the core's shadow call stack, which also gives exact backtraces
 *          (AVR compilers emit no unwind tables). Interrupts are stepped over.
 * scopes   Registers (R0-R31, SREG, SP, PC, cycles, simulated time), I/O
 *          registers (every peripheral register by name, read with no side
 *          effects), Globals (the ELF's variables). Locals need .debug_info,
 *          which isn't read yet.
 * evaluate a register, an I/O register, a global, or *ADDRESS (a data byte).
 *
 * Firmware returning from main (the test runtime's BREAK in __init) ends the
 * session with exited (main's return value) and terminated; a BREAK anywhere
 * else stops like a breakpoint.
 *
 * The owner feeds requests with hxe_dap_handle and, while hxe_dap_running,
 * advances the chip with hxe_dap_run; messages go out through send (one JSON
 * object each, without the Content-Length header). */
#ifndef HXE_DAP_H
#define HXE_DAP_H

#include "core/hxe_time.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct hxe_dap hxe_dap;
typedef void (*hxe_dap_send_fn)(void *ctx, const char *json, size_t len);

hxe_dap *hxe_dap_new(hxe_dap_send_fn send, void *ctx);
void     hxe_dap_free(hxe_dap *d);
void     hxe_dap_handle(hxe_dap *d, const char *json, size_t len);
bool     hxe_dap_running(const hxe_dap *d);
/* run the chip for up to slice of simulated time, or until it stops */
void     hxe_dap_run(hxe_dap *d, hxe_time slice);
bool     hxe_dap_done(const hxe_dap *d);      /* disconnected */

#endif
