/* hxe_load.h -- firmware images into a chip's program memory: Intel HEX (what
 * the Arduino IDE and avr-objcopy write) and ELF (what the compiler writes,
 * with its load addresses). */
#ifndef HXE_LOAD_H
#define HXE_LOAD_H

#include <stddef.h>
#include <stdint.h>

/* Each returns the number of bytes past the highest one written (the image's
 * size), or a negative value with a message in err. Bytes outside [0, size)
 * are an error. For ELF, segments loaded at data_base and above (AVR's
 * 0x800000 data space) aren't program memory and are skipped. */
long hxe_load_ihex(const char *text, size_t len, uint8_t *mem, uint32_t size, char *err, size_t errlen);
long hxe_load_elf(const uint8_t *img, size_t len, uint8_t *mem, uint32_t size, uint32_t data_base,
                  char *err, size_t errlen);
/* by its contents: ELF if it starts with the ELF magic, else Intel HEX */
long hxe_load_image(const uint8_t *img, size_t len, uint8_t *mem, uint32_t size, uint32_t data_base,
                    char *err, size_t errlen);
long hxe_load_file(const char *path, uint8_t *mem, uint32_t size, uint32_t data_base, char *err, size_t errlen);

#endif
