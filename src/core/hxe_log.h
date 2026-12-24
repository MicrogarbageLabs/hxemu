/* hxe_log.h -- messages from the emulator itself (not the firmware's output):
 * what a model doesn't implement, shorts, bad firmware. Each goes to the
 * sink set with hxe_log_set (stderr by default). */
#ifndef HXE_LOG_H
#define HXE_LOG_H

typedef enum { HXE_DEBUG, HXE_INFO, HXE_WARN, HXE_ERROR } hxe_log_level;
typedef void (*hxe_log_fn)(void *ctx, hxe_log_level lvl, const char *msg);

#if defined(__GNUC__)
#define HXE_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define HXE_PRINTF(f, a)
#endif

void hxe_log(hxe_log_level lvl, const char *fmt, ...) HXE_PRINTF(2, 3);
void hxe_log_set(hxe_log_fn fn, void *ctx);          /* NULL: stderr */
void hxe_log_threshold(hxe_log_level lvl);           /* below it, dropped (default: INFO) */

#endif
