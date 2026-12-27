/* hxe_board.c -- building a board from its INI sections, and playing a
 * stimulus file against it. */
#include "hxe_board.h"
#include "core/hxe_load.h"
#include "core/hxe_log.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small parsers ---- */

static int parse_scaled(const char *s, double *out, const char *const *units, const double *scale, int nunits) {
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || errno) return -1;
    while (*end == ' ') end++;
    if (!*end) { *out = v * scale[0]; return 0; }
    for (int i = 0; i < nunits; i++) if (!strcmp(end, units[i])) { *out = v * scale[i]; return 0; }
    return -1;
}

int hxe_parse_time(const char *s, hxe_time *out) {
    static const char *const u[] = { "s", "s", "ms", "us", "ns" };
    static const double k[] = { 1e15, 1e15, 1e12, 1e9, 1e6 };
    double v;
    if (parse_scaled(s, &v, u, k, 5) || v < 0 || v > 1.8e19) return -1;
    *out = (hxe_time)(v + 0.5);
    return 0;
}

static int parse_freq(const char *s, double *out) {
    static const char *const u[] = { "Hz", "Hz", "kHz", "MHz", "k", "M" };
    static const double k[] = { 1, 1, 1e3, 1e6, 1e3, 1e6 };
    return parse_scaled(s, out, u, k, 6);
}

int hxe_parse_hz(const char *s, uint64_t *out) {
    double v;
    if (parse_freq(s, &v) || v < 1 || v > 1e10) return -1;
    *out = (uint64_t)(v + 0.5);
    return 0;
}

static int parse_double(const char *s, double *out) {
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    while (*end == ' ') end++;
    if (end == s || *end || errno) return -1;
    *out = v;
    return 0;
}

static int parse_bool(const char *s, bool *out) {
    if (!strcmp(s, "yes") || !strcmp(s, "true") || !strcmp(s, "on") || !strcmp(s, "1")) { *out = true; return 0; }
    if (!strcmp(s, "no") || !strcmp(s, "false") || !strcmp(s, "off") || !strcmp(s, "0")) { *out = false; return 0; }
    return -1;
}

static char *join(const char *dir, const char *rel) {
    bool abs = rel[0] == '/' || rel[0] == '\\' || (isalpha((unsigned char)rel[0]) && rel[1] == ':');
    size_t n = strlen(dir) + strlen(rel) + 2;
    char *p = malloc(n);
    if (!p) return NULL;
    if (abs || !dir[0] || !strcmp(dir, ".")) snprintf(p, n, "%s", rel);
    else snprintf(p, n, "%s/%s", dir, rel);
    return p;
}

static char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap + 1);
    while (buf) {
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (n < cap) break;
        cap *= 2;
        char *nb = realloc(buf, cap + 1);
        if (!nb) { free(buf); buf = NULL; break; }
        buf = nb;
    }
    fclose(f);
    if (!buf) return NULL;
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

static char *dir_of(const char *path) {
    const char *s = strrchr(path, '/'), *bs = strrchr(path, '\\');
    if (bs && (!s || bs > s)) s = bs;
    if (!s) { char *d = malloc(2); if (d) strcpy(d, "."); return d; }
    size_t n = (size_t)(s - path);
    char *d = malloc(n + 1);
    if (!d) return NULL;
    memcpy(d, path, n);
    d[n] = 0;
    return d;
}

static int fail(char *err, size_t errlen, const char *fmt, ...) HXE_PRINTF(3, 4);
static int fail(char *err, size_t errlen, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
    return -1;
}

/* where a key (or its section, if the key is absent) came from */
#define AT(s, k) ((k) ? (k)->file : (s)->file), ((k) ? (k)->line : (s)->line)

/* ---- the board ---- */

hxe_board *hxe_board_new(void) {
    hxe_board *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    hxe_sched_init(&b->sched);
    b->limit = HXE_NEVER;
    hxe_event_init(&b->stim_ev, NULL, NULL);
    return b;
}

int hxe_board_add(hxe_board *b, const char *text, const char *file, const char *dir, char *err, size_t errlen) {
    return hxe_ini_parse(&b->ini, text, file, dir, err, errlen);
}

int hxe_board_add_file(hxe_board *b, const char *path, char *err, size_t errlen) {
    char *text = read_file(path, NULL);
    if (!text) return fail(err, errlen, "%s: %s", path, strerror(errno));
    char *dir = dir_of(path);
    int rc = dir ? hxe_board_add(b, text, path, dir, err, errlen) : fail(err, errlen, "out of memory");
    free(dir);
    free(text);
    return rc;
}

hxe_board_dev *hxe_board_dev_get(hxe_board *b, const char *name) {
    for (int i = 0; i < b->ndevs; i++) if (!strcmp(b->devs[i]->name, name)) return b->devs[i];
    return NULL;
}

static hxe_avr_port *port_of(hxe_board *b, char port) {
    return port == 'B' ? &b->chip->portb : port == 'C' ? &b->chip->portc : port == 'D' ? &b->chip->portd : NULL;
}

hxe_net *hxe_board_pin(hxe_board *b, const char *name) {
    size_t n = strlen(b->chip_name);
    if (!strncmp(name, b->chip_name, n) && name[n] == '.') name += n + 1;
    if (strchr(name, '.')) return NULL;
    if (b->ard) {
        const hxe_arduino_pin *p = hxe_arduino_pin_get(b->ard, name);
        if (p) {
            hxe_avr_port *port = port_of(b, p->port);
            return port && p->bit >= 0 && p->bit < 8 ? &port->net[p->bit] : NULL;   /* analog only: no net */
        }
        if (name[0] == 'P') return hxe_m328p_pin(b->chip, name);               /* PB5 still works */
        return NULL;
    }
    return hxe_m328p_pin(b->chip, name);
}

const char *hxe_board_pin_alias(hxe_board *b, const char *chip_pin) {
    if (!chip_pin || chip_pin[0] != 'P' || !chip_pin[1] || !chip_pin[2]) return "";
    if (b->ard) {
        const char *a = hxe_arduino_pin_name(b->ard, chip_pin[1], chip_pin[2] - '0');
        return a ? a : "";
    }
    static const char *map[][2] = { { "PD0", "D0" }, { "PD1", "D1" }, { "PD2", "D2" }, { "PD3", "D3" }, { "PD4", "D4" },
        { "PD5", "D5" }, { "PD6", "D6" }, { "PD7", "D7" }, { "PB0", "D8" }, { "PB1", "D9" }, { "PB2", "D10" },
        { "PB3", "D11" }, { "PB4", "D12" }, { "PB5", "D13" }, { "PC0", "A0" }, { "PC1", "A1" }, { "PC2", "A2" },
        { "PC3", "A3" }, { "PC4", "A4" }, { "PC5", "A5" } };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (!strcmp(map[i][0], chip_pin)) return map[i][1];
    return "";
}

static hxe_uart_frame usart_format(void *ctx) {
    hxe_avr_usart *u = ctx;
    unsigned z = ((u->ucsrc >> 1) & 3) | ((u->ucsrb & 4) ? 4 : 0);
    unsigned p = (u->ucsrc >> 4) & 3;
    return (hxe_uart_frame){ .bit_time = hxe_avr_usart_bit_time(u), .bits = (uint8_t)(z == 7 ? 9 : 5 + (z & 3)),
                             .parity = (uint8_t)(p == 3 ? 1 : p == 2 ? 2 : 0), .stop = (u->ucsrc & 8) ? 2 : 1 };
}

static void say(hxe_board *b, const char *fmt, ...) HXE_PRINTF(2, 3);
static void say(hxe_board *b, const char *fmt, ...) {
    if (!b->print) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    b->print(b->print_ctx, line);
}

static void on_probe(void *ctx, hxe_net *n, hxe_level lvl, hxe_time t) {
    (void)n;
    hxe_board_dev *d = ctx;
    say(d->board, "%.9f %s %s", hxe_seconds(t), d->name, hxe_level_name(lvl));
}

static void on_led(void *ctx, hxe_led *l, hxe_time t) {
    hxe_board_dev *d = ctx;
    static const char *names[] = { "off", "dim", "on" };
    say(d->board, "%.9f %s %s", hxe_seconds(t), d->name, names[l->state]);
}

static int need_pin(hxe_board *b, hxe_ini_section *s, hxe_board_dev *d, char *err, size_t errlen) {
    hxe_ini_key *k = hxe_ini_key_get(s, "pin");
    if (!k) return fail(err, errlen, "%s:%d: [%s] needs a pin", AT(s, k), s->name);
    d->net = hxe_board_pin(b, k->value);
    if (!d->net) return fail(err, errlen, "%s:%d: no pin %s", AT(s, k), k->value);
    return 0;
}

static int build_device(hxe_board *b, hxe_ini_section *s, char *err, size_t errlen) {
    const char *name = s->name + 7;                      /* past "device." */
    hxe_ini_key *tk = hxe_ini_key_get(s, "type");
    if (!tk) return fail(err, errlen, "%s:%d: [%s] needs a type", AT(s, tk), s->name);
    if (!*name || strlen(name) >= sizeof ((hxe_board_dev *)0)->name || strchr(name, '.'))
        return fail(err, errlen, "%s:%d: [%s]: a device's name is a word, under 32 characters", AT(s, tk), s->name);
    hxe_board_dev *d = calloc(1, sizeof *d);
    hxe_board_dev **list = d ? realloc(b->devs, sizeof *list * (size_t)(b->ndevs + 1)) : NULL;
    if (!list) { free(d); return fail(err, errlen, "out of memory"); }
    b->devs = list;
    b->devs[b->ndevs++] = d;
    snprintf(d->name, sizeof d->name, "%s", name);
    d->board = b;
    const char *type = tk->value;
    hxe_ini_key *k;
    double v;

    if (!strcmp(type, "bme280")) {
        d->type = HXE_DEV_BME280;
        unsigned addr = 0x76;
        if ((k = hxe_ini_key_get(s, "addr"))) {
            char *end;
            addr = (unsigned)strtoul(k->value, &end, 0);
            if (*end || (addr != 0x76 && addr != 0x77))
                return fail(err, errlen, "%s:%d: a BME280's address is 0x76 or 0x77", AT(s, k));
        }
        hxe_bme280_init(&d->bme, d->name, &b->sched, (uint8_t)addr);
        static const char *props[3] = { "temperature", "pressure", "humidity" };
        double defaults[3] = { 25.0, 101325.0, 40.0 };
        for (int i = 0; i < 3; i++) {
            hxe_param_set(&d->p[i], defaults[i]);
            if ((k = hxe_ini_key_get(s, props[i]))) {
                if (parse_double(k->value, &v)) return fail(err, errlen, "%s:%d: %s: a number", AT(s, k), props[i]);
                hxe_param_set(&d->p[i], v);
            }
        }
        d->bme.temp_fn = d->bme.press_fn = d->bme.hum_fn = hxe_param_fn;
        d->bme.temp_ctx = &d->p[0];
        d->bme.press_ctx = &d->p[1];
        d->bme.hum_ctx = &d->p[2];
        k = hxe_ini_key_get(s, "bus");
        const char *bus = k ? k->value : "twi";
        size_t n = strlen(b->chip_name);
        if (!strncmp(bus, b->chip_name, n) && bus[n] == '.') bus += n + 1;
        if (!strcmp(bus, "twi") || !strcmp(bus, "i2c") || !strcmp(bus, "twi0")) {
            hxe_i2c_attach(&b->chip->twi.bus, &d->bme.i2c);
        } else if (!strcmp(bus, "spi") || !strcmp(bus, "spi0")) {
            hxe_ini_key *ck = hxe_ini_key_get(s, "cs");
            if (!ck) return fail(err, errlen, "%s:%d: a BME280 on SPI needs its cs pin", AT(s, k));
            hxe_net *cs = hxe_board_pin(b, ck->value);
            if (!cs) return fail(err, errlen, "%s:%d: no pin %s", AT(s, ck), ck->value);
            hxe_bme280_spi_cs(&d->bme, cs);
            hxe_spi_attach(&b->chip->spi.bus, &d->bme.spi);
        } else {
            return fail(err, errlen, "%s:%d: no bus %s (twi or spi)", AT(s, k), k->value);
        }
    } else if (!strcmp(type, "led")) {
        d->type = HXE_DEV_LED;
        if (need_pin(b, s, d, err, errlen)) return -1;
        bool low = false;
        if ((k = hxe_ini_key_get(s, "active"))) {
            if (!strcmp(k->value, "low")) low = true;
            else if (strcmp(k->value, "high")) return fail(err, errlen, "%s:%d: active is high or low", AT(s, k));
        }
        hxe_led_init(&d->led, d->name, d->net, low);
        if ((k = hxe_ini_key_get(s, "trace")) && parse_bool(k->value, &d->trace))
            return fail(err, errlen, "%s:%d: trace is yes or no", AT(s, k));
        if (d->trace) { d->led.on_change = on_led; d->led.on_change_ctx = d; }
    } else if (!strcmp(type, "button")) {
        d->type = HXE_DEV_BUTTON;
        if (need_pin(b, s, d, err, errlen)) return -1;
        bool vcc = false;
        if ((k = hxe_ini_key_get(s, "to"))) {
            if (!strcmp(k->value, "vcc")) vcc = true;
            else if (strcmp(k->value, "gnd")) return fail(err, errlen, "%s:%d: to is gnd or vcc", AT(s, k));
        }
        hxe_time bounce = 0;
        if ((k = hxe_ini_key_get(s, "bounce")) && hxe_parse_time(k->value, &bounce))
            return fail(err, errlen, "%s:%d: bounce is a time (1ms)", AT(s, k));
        hxe_button_init(&d->btn, d->name, d->net, &b->sched, vcc, bounce);
    } else if (!strcmp(type, "buzzer")) {
        d->type = HXE_DEV_BUZZER;
        if (need_pin(b, s, d, err, errlen)) return -1;
        hxe_buzzer_init(&d->bz, d->name, d->net, &b->sched);
        if ((k = hxe_ini_key_get(s, "wav"))) {
            d->wav_path = join(s->dir, k->value);
            if (!d->wav_path) return fail(err, errlen, "out of memory");
            if (hxe_wav_open(&d->wav, d->wav_path))
                return fail(err, errlen, "%s:%d: can't write %s: %s", AT(s, k), d->wav_path, strerror(errno));
            hxe_buzzer_stream(&d->bz, hxe_wav_sink(&d->wav), 48000, 480);
        }
    } else if (!strcmp(type, "analog")) {
        d->type = HXE_DEV_ANALOG;
        hxe_ini_key *pk = hxe_ini_key_get(s, "pin");
        if (!pk) return fail(err, errlen, "%s:%d: [%s] needs a pin (A0-A5, ADC6, ADC7)", AT(s, pk), s->name);
        const char *p = pk->value;
        size_t n = strlen(b->chip_name);
        if (!strncmp(p, b->chip_name, n) && p[n] == '.') p += n + 1;
        int ch = -1;
        const hxe_arduino_pin *ap = b->ard ? hxe_arduino_pin_get(b->ard, p) : NULL;
        if (ap && ap->adc >= 0) ch = ap->adc;
        else if (p[0] == 'A' && p[1] >= '0' && p[1] <= '7' && !p[2]) ch = p[1] - '0';
        else if (!strncmp(p, "ADC", 3) && p[3] >= '0' && p[3] <= '7' && !p[4]) ch = p[3] - '0';
        else if (!strncmp(p, "PC", 2) && p[2] >= '0' && p[2] <= '5' && !p[3]) ch = p[2] - '0';
        if (ch < 0) return fail(err, errlen, "%s:%d: %s isn't an ADC input (A0-A7, ADC6, ADC7)", AT(s, pk), pk->value);
        d->channel = ch;
        if (ch < 6) d->net = &b->chip->portc.net[ch];         /* ADC0-5 are PC0-5; ADC6, 7 have no port pin */
        hxe_param_set(&d->p[0], 0.0);
        if ((k = hxe_ini_key_get(s, "volts"))) {
            if (parse_double(k->value, &v)) return fail(err, errlen, "%s:%d: volts: a number", AT(s, k));
            hxe_param_set(&d->p[0], v);
        }
        hxe_avr_adc_set_source(&b->chip->adc, ch, hxe_param_fn, &d->p[0]);
    } else if (!strcmp(type, "pullup") || !strcmp(type, "pulldown")) {
        d->type = type[4] == 'u' ? HXE_DEV_PULLUP : HXE_DEV_PULLDOWN;
        if (need_pin(b, s, d, err, errlen)) return -1;
        hxe_net_attach(d->net, &d->drv);
        hxe_net_drive(&d->drv, d->type == HXE_DEV_PULLUP ? HXE_PULL_1 : HXE_PULL_0);
    } else if (!strcmp(type, "probe")) {
        d->type = HXE_DEV_PROBE;
        if (need_pin(b, s, d, err, errlen)) return -1;
        hxe_net_listen(d->net, &d->lis, on_probe, d);
    } else {
        return fail(err, errlen, "%s:%d: no device type %s (bme280, led, button, buzzer, analog, pullup, pulldown, probe)",
                    AT(s, tk), type);
    }
    return 0;
}

static void stim_fire(void *ctx, hxe_time when);

/* the chip's key: [chip] (the command line's) over the board's [chip.NAME];
 * both are marked read, since an overridden key isn't a typo */
static hxe_ini_key *chipkey(hxe_ini_section *over, hxe_ini_section *chip, const char *key) {
    hxe_ini_key *a = hxe_ini_key_get(over, key), *b = hxe_ini_key_get(chip, key);
    return a ? a : b;
}
static hxe_ini_section *chipsec(hxe_ini_section *over, hxe_ini_section *chip, const char *key) {
    return hxe_ini_key_get(over, key) ? over : chip;
}

int hxe_board_build(hxe_board *b, char *err, size_t errlen) {
    hxe_ini *ini = &b->ini;
    hxe_ini_section *chip = NULL, *over = hxe_ini_section_get(ini, "chip");
    for (int i = 0; i < ini->nsecs; i++) {
        hxe_ini_section *s = &ini->secs[i];
        if (strncmp(s->name, "chip.", 5)) continue;
        if (chip) return fail(err, errlen, "%s:%d: a second chip ([%s]); one chip a board for now", s->file, s->line, s->name);
        chip = s;
    }
    snprintf(b->chip_name, sizeof b->chip_name, "%s", chip ? chip->name + 5 : "u1");
    /* [chip] (the command line's) overrides the board's chip, whatever its name */
#define CHIPKEY(key) chipkey(over, chip, key)
#define CHIPSEC(key) chipsec(over, chip, key)
    hxe_ini_key *k, *fk = CHIPKEY("fqbn");
    if (fk) {
        b->ard = calloc(1, sizeof *b->ard);
        if (!b->ard) return fail(err, errlen, "out of memory");
        hxe_ini_key *dk = CHIPKEY("arduino");
        char *dir = dk ? join(CHIPSEC("arduino")->dir, dk->value) : NULL;
        char aerr[400];
        int rc = hxe_arduino_load(b->ard, fk->value, dir, aerr, sizeof aerr);
        free(dir);
        if (rc) return fail(err, errlen, "%s:%d: %s", fk->file, fk->line, aerr);
        if (strcmp(b->ard->mcu, "atmega328p") && strcmp(b->ard->mcu, "atmega328"))
            return fail(err, errlen, "%s:%d: %s is an %s; the ATmega328P is the only chip modelled so far", fk->file, fk->line,
                        fk->value, b->ard->mcu[0] ? b->ard->mcu : "unknown chip");
        if (b->ard->variant_err[0]) return fail(err, errlen, "%s:%d: %s", fk->file, fk->line, b->ard->variant_err);
    } else if (CHIPKEY("arduino") || CHIPKEY("bootloader")) {
        k = CHIPKEY("arduino") ? CHIPKEY("arduino") : CHIPKEY("bootloader");
        return fail(err, errlen, "%s:%d: %s goes with fqbn", k->file, k->line, k->key);
    }
    k = CHIPKEY("type");
    if (k && strcmp(k->value, "atmega328p"))
        return fail(err, errlen, "%s:%d: no chip %s (atmega328p is the one so far)", k->file, k->line, k->value);
    uint64_t hz = b->ard && b->ard->f_cpu ? b->ard->f_cpu : 16000000;
    if ((k = CHIPKEY("clock")) && hxe_parse_hz(k->value, &hz))
        return fail(err, errlen, "%s:%d: clock is a frequency (16MHz)", k->file, k->line);
    b->chip = hxe_m328p_create(&b->sched, hz);
    if (!b->chip) return fail(err, errlen, "out of memory");
    bool want_boot = b->ard && b->ard->bootloader[0];
    if ((k = CHIPKEY("bootloader"))) {
        if (parse_bool(k->value, &want_boot)) return fail(err, errlen, "%s:%d: bootloader is yes or no", k->file, k->line);
        if (want_boot && !b->ard->bootloader[0])
            return fail(err, errlen, "%s:%d: %s has no bootloader file in its core", k->file, k->line, b->ard->fqbn);
    }
    if (b->ard) {
        if (b->ard->lfuse >= 0) b->chip->lfuse = (uint8_t)b->ard->lfuse;
        if (b->ard->hfuse >= 0) b->chip->hfuse = (uint8_t)b->ard->hfuse;
        if (b->ard->efuse >= 0) b->chip->efuse = (uint8_t)b->ard->efuse;
        if (!want_boot) b->chip->hfuse |= 0x01;          /* no bootloader: reset starts at 0, as on a chip flashed by ISP */
        hxe_m328p_reset(b->chip, HXE_M328P_PORF);
    }
    b->runner = hxe_avr_runner(&b->chip->cpu);
    hxe_term_init(&b->console, &b->sched);
    b->console.fmt = usart_format;
    b->console.fmt_ctx = &b->chip->usart0;
    hxe_uart_connect(&b->console.end, &b->chip->usart0.end);

    double v;
    if ((k = CHIPKEY("avcc"))) {
        if (parse_double(k->value, &v)) return fail(err, errlen, "%s:%d: avcc: volts", k->file, k->line);
        b->chip->adc.avcc = v;
    }
    if ((k = CHIPKEY("aref"))) {
        if (parse_double(k->value, &v)) return fail(err, errlen, "%s:%d: aref: volts", k->file, k->line);
        b->chip->adc.aref = v;
    }
    if ((k = CHIPKEY("firmware"))) {
        char *path = join(CHIPSEC("firmware")->dir, k->value);
        if (!path) return fail(err, errlen, "out of memory");
        char lerr[200];
        long n = hxe_load_file(path, b->chip->flash, sizeof b->chip->flash, 0x800000, lerr, sizeof lerr);
        free(path);
        if (n <= 0) return fail(err, errlen, "%s:%d: %s", k->file, k->line, lerr);
        long boot = (long)hxe_m328p_boot_start(b->chip) * 2;
        if (want_boot && n > boot) {
            want_boot = false;                            /* a .with_bootloader.hex: it brought its own */
        } else if (want_boot && b->ard->max_size && n > b->ard->max_size) {
            return fail(err, errlen, "%s:%d: the firmware is %ld bytes; %s leaves %ld for a sketch beside its bootloader",
                        k->file, k->line, n, b->ard->name[0] ? b->ard->name : b->ard->fqbn, b->ard->max_size);
        }
        if (want_boot) {
            n = hxe_load_file(b->ard->bootloader, b->chip->flash, sizeof b->chip->flash, 0x800000, lerr, sizeof lerr);
            if (n <= 0) return fail(err, errlen, "%s: %s", b->ard->bootloader, lerr);
            b->bootloader = true;
        }
    } else {
        return fail(err, errlen, "no firmware: the chip's firmware key, or a file on the command line");
    }
    if ((k = CHIPKEY("eeprom"))) {
        b->eeprom_path = join(CHIPSEC("eeprom")->dir, k->value);
        if (!b->eeprom_path) return fail(err, errlen, "out of memory");
        FILE *f = fopen(b->eeprom_path, "rb");
        if (f) {
            size_t n = fread(b->chip->eeprom, 1, sizeof b->chip->eeprom, f);
            fclose(f);
            if (n < sizeof b->chip->eeprom)
                hxe_log(HXE_WARN, "%s: %zu bytes; the rest of the EEPROM stays erased", b->eeprom_path, n);
        }
    }
    for (int i = 0; i < ini->nsecs; i++) {
        hxe_ini_section *s = &ini->secs[i];
        if (!strncmp(s->name, "device.", 7)) { if (build_device(b, s, err, errlen)) return -1; }
        else if (strcmp(s->name, "board") && strcmp(s->name, "chip") && strncmp(s->name, "chip.", 5))
            return fail(err, errlen, "%s:%d: no section [%s] ([board], [chip.NAME], [device.NAME])", s->file, s->line, s->name);
    }

    hxe_ini_section *bs = hxe_ini_section_get(ini, "board");
    hxe_event_init(&b->stim_ev, stim_fire, b);
    if ((k = hxe_ini_key_get(bs, "time")) && hxe_parse_time(k->value, &b->limit))
        return fail(err, errlen, "%s:%d: time is a time (2s)", k->file, k->line);
    hxe_ini_key *sk = hxe_ini_key_get(bs, "stimulus");

    /* every key must have been read: a typo shouldn't pass silently */
    for (int i = 0; i < ini->nsecs; i++)
        for (int j = 0; j < ini->secs[i].nkeys; j++) {
            hxe_ini_key *uk = &ini->secs[i].keys[j];
            if (!uk->used)
                return fail(err, errlen, "%s:%d: [%s] has no use for %s", uk->file, uk->line, ini->secs[i].name, uk->key);
        }

    if (sk) {
        char *path = join(bs->dir, sk->value);
        if (!path) return fail(err, errlen, "out of memory");
        int rc = hxe_board_stimulus_file(b, path, err, errlen);
        free(path);
        if (rc) return -1;
    }
    return 0;
#undef CHIPKEY
#undef CHIPSEC
}

/* ---- the stimulus ---- */

static void stim_schedule(hxe_board *b) {
    if (b->next_stim < b->nstim) hxe_sched_at(&b->sched, &b->stim_ev, b->stim[b->next_stim].t);
    else hxe_sched_cancel(&b->sched, &b->stim_ev);
}

static hxe_net_drv *pin_driver(hxe_board *b, hxe_net *n) {
    for (int i = 0; i < b->npins; i++) if (b->pins[i].net == n) return &b->pins[i].drv;
    if (b->npins == (int)(sizeof b->pins / sizeof b->pins[0])) return NULL;
    b->pins[b->npins].net = n;
    hxe_net_attach(n, &b->pins[b->npins].drv);
    return &b->pins[b->npins++].drv;
}

static void stim_fire(void *ctx, hxe_time when) {
    hxe_board *b = ctx;
    while (b->next_stim < b->nstim && b->stim[b->next_stim].t <= when) {
        hxe_stim *e = &b->stim[b->next_stim++];
        switch (e->kind) {
        case HXE_STIM_SET: {
            hxe_param *p = &e->dev->p[e->prop];
            hxe_param nv = e->value;
            if (nv.kind == HXE_PARAM_RAMP) { nv.v0 = hxe_param_at(p, when); nv.t0 = when; nv.t1 = when + e->ramp; }
            else if (nv.kind == HXE_PARAM_SINE) nv.t0 = when;
            *p = nv;
            break;
        }
        case HXE_STIM_PRESS:   hxe_button_set(&e->dev->btn, true); break;
        case HXE_STIM_RELEASE: hxe_button_set(&e->dev->btn, false); break;
        case HXE_STIM_PIN: {
            hxe_net_drv *d = pin_driver(b, e->net);
            if (d) hxe_net_drive(d, e->drive);
            else hxe_log(HXE_WARN, "stimulus line %d: too many pins driven", e->line);
            break;
        }
        case HXE_STIM_UART:
            if (hxe_term_send(&b->console, (const uint8_t *)e->text, (unsigned)e->len) < e->len)
                hxe_log(HXE_WARN, "stimulus line %d: the console's queue is full; some bytes dropped", e->line);
            break;
        case HXE_STIM_RESET: hxe_m328p_reset(b->chip, HXE_M328P_EXTRF); break;
        case HXE_STIM_STOP:  b->stopped = true; hxe_sched_stop(&b->sched); break;
        }
    }
    stim_schedule(b);
}

static int cmp_stim(const void *a, const void *b) {
    const hxe_stim *x = a, *y = b;
    if (x->t != y->t) return x->t < y->t ? -1 : 1;
    return x->seq < y->seq ? -1 : x->seq > y->seq;       /* same time: the order they came in */
}

/* "abc\n" with C escapes */
static char *unquote(const char *s, size_t *len) {
    size_t n = strlen(s);
    if (n < 2 || s[0] != '"' || s[n - 1] != '"') return NULL;
    char *out = malloc(n), *o = out;
    if (!out) return NULL;
    for (size_t i = 1; i + 1 < n; i++) {
        char c = s[i];
        if (c == '\\' && i + 2 < n) {
            c = s[++i];
            switch (c) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case '0': c = 0; break;
            case 'x': {
                unsigned v = 0;
                int k = 0;
                while (k < 2 && i + 2 < n && isxdigit((unsigned char)s[i + 1])) {
                    char h = s[++i];
                    v = v * 16 + (unsigned)(isdigit((unsigned char)h) ? h - '0' : (tolower((unsigned char)h) - 'a' + 10));
                    k++;
                }
                c = (char)v;
                break;
            }
            default: break;                              /* \\ and \" */
            }
        }
        *o++ = c;
    }
    *len = (size_t)(o - out);
    return out;
}

/* NAME(a, b, c): up to 3 arguments, as strings */
static int call_args(const char *v, const char *fname, char args[3][48]) {
    size_t n = strlen(fname);
    if (strncmp(v, fname, n) || v[n] != '(') return -1;
    const char *p = v + n + 1, *close = strrchr(v, ')');
    if (!close || close[1]) return -1;
    int na = 0;
    while (p < close && na < 3) {
        while (*p == ' ') p++;
        const char *e = p;
        while (e < close && *e != ',') e++;
        const char *t = e;
        while (t > p && t[-1] == ' ') t--;
        if ((size_t)(t - p) >= 48) return -1;
        memcpy(args[na], p, (size_t)(t - p));
        args[na][t - p] = 0;
        na++;
        p = e < close ? e + 1 : e;
    }
    return na;
}

static int parse_value(const char *v, hxe_stim *e) {
    char a[3][48];
    double x;
    if (!parse_double(v, &x)) { hxe_param_set(&e->value, x); return 0; }
    if (call_args(v, "ramp", a) == 2) {
        if (parse_double(a[0], &e->value.v) || hxe_parse_time(a[1], &e->ramp)) return -1;
        e->value.kind = HXE_PARAM_RAMP;
        return 0;
    }
    if (call_args(v, "sine", a) == 3) {
        if (parse_double(a[0], &e->value.v) || parse_double(a[1], &e->value.amp) || parse_freq(a[2], &e->value.hz)) return -1;
        e->value.kind = HXE_PARAM_SINE;
        return 0;
    }
    return -1;
}

int hxe_board_stimulus(hxe_board *b, const char *text, const char *name, char *err, size_t errlen) {
    int line = 0;
    hxe_time prev = hxe_sched_now(&b->sched), now = prev;
    for (const char *p = text; *p; ) {
        const char *eol = strchr(p, '\n');
        if (!eol) eol = p + strlen(p);
        line++;
        char buf[512];
        size_t n = (size_t)(eol - p);
        if (n >= sizeof buf) return fail(err, errlen, "%s:%d: line too long", name, line);
        memcpy(buf, p, n);
        buf[n] = 0;
        p = *eol ? eol + 1 : eol;
        bool inq = false;                                 /* comments, outside quotes */
        for (char *c = buf; *c; c++) {
            if (*c == '"' && (c == buf || c[-1] != '\\')) inq = !inq;
            if (!inq && (*c == '#' || *c == ';') && (c == buf || isspace((unsigned char)c[-1]))) { *c = 0; break; }
        }
        char *s = buf, *end = buf + strlen(buf);
        while (*s && isspace((unsigned char)*s)) s++;
        while (end > s && isspace((unsigned char)end[-1])) *--end = 0;
        if (!*s) continue;

        char *tt = s;
        while (*s && !isspace((unsigned char)*s)) s++;
        if (*s) *s++ = 0;
        while (*s && isspace((unsigned char)*s)) s++;
        bool rel = tt[0] == '+';
        hxe_time t;
        if (hxe_parse_time(rel ? tt + 1 : tt, &t)) return fail(err, errlen, "%s:%d: %s isn't a time (1.5s, 20ms, +10ms)", name, line, tt);
        t = rel ? prev + t : t;
        if (t < now) return fail(err, errlen, "%s:%d: %s is in the past (it's %.6f s)", name, line, tt, hxe_seconds(now));
        prev = t;

        hxe_stim e = { .t = t, .line = line, .seq = b->nstim };
        char *eq = strchr(s, '=');
        char *value = NULL;
        if (eq) {
            value = eq + 1;
            while (*value && isspace((unsigned char)*value)) value++;
            char *ke = eq;
            while (ke > s && isspace((unsigned char)ke[-1])) ke--;
            *ke = 0;
        }
        char *target = s, *dot = strrchr(s, '.'), *prop = NULL;
        if (dot) { *dot = 0; prop = dot + 1; }
        if (!dot && !strcmp(target, "stop") && !value) { e.kind = HXE_STIM_STOP; }
        else if (!dot || !strcmp(target, b->chip_name)) {
            const char *what = dot ? prop : target;
            if (!strcmp(what, "reset") && !value) e.kind = HXE_STIM_RESET;
            else if ((!strcmp(what, "uart0") || !strcmp(what, "usart0")) && value) {
                e.kind = HXE_STIM_UART;
                e.text = unquote(value, &e.len);
                if (!e.text) return fail(err, errlen, "%s:%d: what to type goes in double quotes", name, line);
            } else {
                e.kind = HXE_STIM_PIN;
                e.net = hxe_board_pin(b, what);
                if (!e.net) return fail(err, errlen, "%s:%d: no pin %s on %s", name, line, what, b->chip_name);
                if (!value) return fail(err, errlen, "%s:%d: %s = 0, 1 or z", name, line, what);
                if (!strcmp(value, "0")) e.drive = HXE_DRIVE_0;
                else if (!strcmp(value, "1")) e.drive = HXE_DRIVE_1;
                else if (!strcmp(value, "z") || !strcmp(value, "Z")) e.drive = HXE_DRIVE_Z;
                else return fail(err, errlen, "%s:%d: a pin is driven to 0, 1 or z", name, line);
            }
        } else {
            hxe_board_dev *d = hxe_board_dev_get(b, target);
            if (!d) return fail(err, errlen, "%s:%d: no device or chip called %s", name, line, target);
            e.dev = d;
            int pi = -1;
            if (d->type == HXE_DEV_BME280) {
                pi = !strcmp(prop, "temperature") ? 0 : !strcmp(prop, "pressure") ? 1 : !strcmp(prop, "humidity") ? 2 : -1;
            } else if (d->type == HXE_DEV_ANALOG) {
                pi = !strcmp(prop, "volts") ? 0 : -1;
            } else if (d->type == HXE_DEV_BUTTON && !value && (!strcmp(prop, "press") || !strcmp(prop, "release"))) {
                e.kind = prop[0] == 'p' ? HXE_STIM_PRESS : HXE_STIM_RELEASE;
            } else if (d->type == HXE_DEV_BUTTON && value && !strcmp(prop, "pressed")) {
                bool on;
                if (parse_bool(value, &on)) return fail(err, errlen, "%s:%d: pressed = yes or no", name, line);
                e.kind = on ? HXE_STIM_PRESS : HXE_STIM_RELEASE;
            } else {
                return fail(err, errlen, "%s:%d: %s has no %s", name, line, target, prop);
            }
            if (pi >= 0 || d->type == HXE_DEV_BME280 || d->type == HXE_DEV_ANALOG) {
                if (pi < 0) return fail(err, errlen, "%s:%d: %s has no %s", name, line, target, prop);
                if (!value || parse_value(value, &e))
                    return fail(err, errlen, "%s:%d: %s.%s = a number, ramp(to, time) or sine(centre, amplitude, Hz)",
                                name, line, target, prop);
                e.kind = HXE_STIM_SET;
                e.prop = pi;
            }
        }
        hxe_stim *list = realloc(b->stim, sizeof *list * (size_t)(b->nstim + 1));
        if (!list) { free(e.text); return fail(err, errlen, "out of memory"); }
        b->stim = list;
        b->stim[b->nstim++] = e;
    }
    /* sort what's still to come (this text's events among the earlier ones' unfired ones) */
    qsort(b->stim + b->next_stim, (size_t)(b->nstim - b->next_stim), sizeof *b->stim, cmp_stim);
    stim_schedule(b);
    return 0;
}

int hxe_board_stimulus_file(hxe_board *b, const char *path, char *err, size_t errlen) {
    char *text = read_file(path, NULL);
    if (!text) return fail(err, errlen, "%s: %s", path, strerror(errno));
    int rc = hxe_board_stimulus(b, text, path, err, errlen);
    free(text);
    return rc;
}

hxe_time hxe_board_run(hxe_board *b, hxe_time t) {
    hxe_time end = t < b->limit ? t : b->limit;
    while (b->sched.now < end && !b->stopped && b->chip->cpu.state != HXE_AVR_STOPPED)
        hxe_sched_run(&b->sched, &b->runner, end);
    return b->sched.now;
}

int hxe_board_close(hxe_board *b, char *err, size_t errlen) {
    int rc = 0;
    for (int i = 0; i < b->ndevs; i++) {
        hxe_board_dev *d = b->devs[i];
        if (d->type != HXE_DEV_BUZZER || !d->wav_path || !d->wav.f) continue;
        hxe_buzzer_flush(&d->bz, b->sched.now);
        if (hxe_wav_close(&d->wav) && !rc) rc = fail(err, errlen, "writing %s failed", d->wav_path);
    }
    if (b->eeprom_path && b->chip && b->chip->ee.dirty) {
        FILE *f = fopen(b->eeprom_path, "wb");
        bool ok = f && fwrite(b->chip->eeprom, 1, sizeof b->chip->eeprom, f) == sizeof b->chip->eeprom;
        if (f && fclose(f)) ok = false;
        if (!ok && !rc) rc = fail(err, errlen, "can't write %s", b->eeprom_path);
        if (ok) b->chip->ee.dirty = false;
    }
    return rc;
}

void hxe_board_free(hxe_board *b) {
    if (!b) return;
    /* the scheduler first, while every event in it is alive (devices' and the
       chip's): after it, nothing is queued and cancelling is harmless. Events
       are never cancelled one by one here: a board that failed to build has
       devices whose events were never set up. */
    hxe_sched_free(&b->sched);
    for (int i = 0; i < b->ndevs; i++) {
        hxe_board_dev *d = b->devs[i];
        if (d->type == HXE_DEV_BUZZER && d->wav.f) hxe_wav_close(&d->wav);
        free(d->wav_path);
        free(d);
    }
    free(b->devs);
    for (int i = 0; i < b->nstim; i++) free(b->stim[i].text);
    free(b->stim);
    hxe_m328p_destroy(b->chip);
    free(b->eeprom_path);
    free(b->ard);
    hxe_ini_free(&b->ini);
    free(b);
}
