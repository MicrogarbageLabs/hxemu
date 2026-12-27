/* hxe_arduino.c -- reading boards.txt and pins_arduino.h. */
#define _POSIX_C_SOURCE 200809L
#include "hxe_arduino.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

static int is_file(const char *p) { struct stat st; return !stat(p, &st) && S_ISREG(st.st_mode); }
static int is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 65536, n = 0;
    char *buf = malloc(cap + 1);
    while (buf) {
        n += fread(buf + n, 1, cap - n, f);
        if (n < cap) break;
        cap *= 2;
        char *nb = realloc(buf, cap + 1);
        if (!nb) { free(buf); buf = NULL; break; }
        buf = nb;
    }
    fclose(f);
    if (buf) buf[n] = 0;
    return buf;
}

/* "1.8.6" against "1.8.10", number by number */
static int vercmp(const char *a, const char *b) {
    while (*a || *b) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        while (*a && !isdigit((unsigned char)*a)) a++;
        while (*b && !isdigit((unsigned char)*b)) b++;
    }
    return 0;
}

/* the newest version directory under dir that has boards.txt; 0 if one */
static int newest(const char *dir, char *out, size_t outlen) {
    char best[256] = "";
#ifdef _WIN32
    char pat[HXE_ARDUINO_PATH];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        const char *n = fd.cFileName;
#else
    DIR *d = opendir(dir);
    if (!d) return -1;
    for (struct dirent *e; (e = readdir(d)); ) {
        const char *n = e->d_name;
#endif
        if (n[0] == '.' || !isdigit((unsigned char)n[0]) || strlen(n) >= sizeof best) continue;
        char bt[HXE_ARDUINO_PATH];
        snprintf(bt, sizeof bt, "%s/%s/boards.txt", dir, n);
        if (is_file(bt) && (!best[0] || vercmp(n, best) > 0)) snprintf(best, sizeof best, "%s", n);
#ifdef _WIN32
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    }
    closedir(d);
#endif
    if (!best[0]) return -1;
    snprintf(out, outlen, "%s/%s", dir, best);
    return 0;
}

/* the core's directory for vendor:arch, or -1 */
static int find_core(const char *vendor, const char *arch, const char *given, char *out, size_t outlen) {
    const char *home = getenv("HOME");
    char bases[8][HXE_ARDUINO_PATH];
    int nb = 0, data_dirs;
    if (given && *given) snprintf(bases[nb++], HXE_ARDUINO_PATH, "%s", given);
    const char *env = getenv("ARDUINO_DIRECTORIES_DATA");
    if (env && *env) snprintf(bases[nb++], HXE_ARDUINO_PATH, "%s", env);
    if (home) {
        snprintf(bases[nb++], HXE_ARDUINO_PATH, "%s/.arduino15", home);
        snprintf(bases[nb++], HXE_ARDUINO_PATH, "%s/Library/Arduino15", home);
    }
    const char *lad = getenv("LOCALAPPDATA");
    if (lad) snprintf(bases[nb++], HXE_ARDUINO_PATH, "%s/Arduino15", lad);
    data_dirs = nb;
    if (home) snprintf(bases[nb++], HXE_ARDUINO_PATH, "%s/Arduino", home);
    snprintf(bases[nb++], HXE_ARDUINO_PATH, "/usr/share/arduino");
    for (int i = 0; i < nb; i++) {
        char p[HXE_ARDUINO_PATH + 128];
        if (i < data_dirs || (given && i == 0)) {
            snprintf(p, sizeof p, "%s/packages/%s/hardware/%s", bases[i], vendor, arch);
            if (is_dir(p) && !newest(p, out, outlen)) return 0;
        }
        snprintf(p, sizeof p, "%s/hardware/%s/%s/boards.txt", bases[i], vendor, arch);
        if (is_file(p)) { snprintf(out, outlen, "%s/hardware/%s/%s", bases[i], vendor, arch); return 0; }
    }
    return -1;
}

/* ---- boards.txt ---- */

typedef struct { char *key, *value; } prop;
typedef struct { prop *p; int n, cap; } props;

static void put(props *ps, const char *k, size_t kn, const char *v, size_t vn) {
    for (int i = 0; i < ps->n; i++)
        if (strlen(ps->p[i].key) == kn && !strncmp(ps->p[i].key, k, kn)) {
            char *nv = malloc(vn + 1);
            if (!nv) return;
            memcpy(nv, v, vn); nv[vn] = 0;
            free(ps->p[i].value);
            ps->p[i].value = nv;
            return;
        }
    if (ps->n == ps->cap) {
        int cap = ps->cap ? ps->cap * 2 : 64;
        prop *np = realloc(ps->p, sizeof *np * (size_t)cap);
        if (!np) return;
        ps->p = np; ps->cap = cap;
    }
    char *kk = malloc(kn + 1), *vv = malloc(vn + 1);
    if (!kk || !vv) { free(kk); free(vv); return; }
    memcpy(kk, k, kn); kk[kn] = 0;
    memcpy(vv, v, vn); vv[vn] = 0;
    ps->p[ps->n++] = (prop){ kk, vv };
}

static const char *get(const props *ps, const char *k) {
    for (int i = 0; i < ps->n; i++) if (!strcmp(ps->p[i].key, k)) return ps->p[i].value;
    return NULL;
}

static void free_props(props *ps) {
    for (int i = 0; i < ps->n; i++) { free(ps->p[i].key); free(ps->p[i].value); }
    free(ps->p);
}

/* the board's properties: its own keys, with the chosen menu options' over them */
static int board_props(const char *text, const char *board, const char *opts, props *out, char *err, size_t errlen) {
    size_t bl = strlen(board);
    props all = { 0 };
    char menus[16][32], firsts[16][64];
    int nmenus = 0;
    for (const char *p = text; *p; ) {
        const char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        const char *b = p, *end = e;
        p = *e ? e + 1 : e;
        while (b < end && isspace((unsigned char)*b)) b++;
        while (end > b && isspace((unsigned char)end[-1])) end--;
        if (b == end || *b == '#') continue;
        const char *eq = memchr(b, '=', (size_t)(end - b));
        if (!eq || (size_t)(eq - b) <= bl || strncmp(b, board, bl) || b[bl] != '.') continue;
        const char *k = b + bl + 1;
        size_t kn = (size_t)(eq - k);
        put(&all, k, kn, eq + 1, (size_t)(end - eq - 1));
        /* menu.M.O (no further dot): an option, the first one seen being M's default */
        if (kn > 5 && !strncmp(k, "menu.", 5)) {
            const char *m = k + 5, *dot = memchr(m, '.', kn - 5);
            if (dot && !memchr(dot + 1, '.', (size_t)(k + kn - dot - 1))) {
                size_t ml = (size_t)(dot - m), ol = (size_t)(k + kn - dot - 1);
                int found = 0;
                for (int i = 0; i < nmenus; i++) if (strlen(menus[i]) == ml && !strncmp(menus[i], m, ml)) found = 1;
                if (!found && nmenus < 16 && ml < 32 && ol < 64) {
                    memcpy(menus[nmenus], m, ml); menus[nmenus][ml] = 0;
                    memcpy(firsts[nmenus], dot + 1, ol); firsts[nmenus][ol] = 0;
                    nmenus++;
                }
            }
        }
    }
    if (!all.n) { free_props(&all); snprintf(err, errlen, "boards.txt has no board %s", board); return -1; }
    /* the options picked: the FQBN's, else each menu's first */
    char chosen[16][64];
    for (int i = 0; i < nmenus; i++) snprintf(chosen[i], sizeof chosen[i], "%s", firsts[i]);
    for (const char *o = opts; o && *o; ) {
        const char *comma = strchr(o, ','), *oe = comma ? comma : o + strlen(o), *eq = memchr(o, '=', (size_t)(oe - o));
        if (!eq) { free_props(&all); snprintf(err, errlen, "an FQBN option is MENU=OPTION"); return -1; }
        int i = 0;
        for (; i < nmenus; i++) if (strlen(menus[i]) == (size_t)(eq - o) && !strncmp(menus[i], o, (size_t)(eq - o))) break;
        if (i == nmenus) { free_props(&all); snprintf(err, errlen, "%s has no menu %.*s", board, (int)(eq - o), o); return -1; }
        snprintf(chosen[i], sizeof chosen[i], "%.*s", (int)(oe - eq - 1), eq + 1);
        char probe[128];
        snprintf(probe, sizeof probe, "menu.%s.%s", menus[i], chosen[i]);
        if (!get(&all, probe)) { free_props(&all); snprintf(err, errlen, "%s's menu %s has no option %s", board, menus[i], chosen[i]); return -1; }
        o = comma ? comma + 1 : oe;
    }
    for (int i = 0; i < all.n; i++)
        if (strncmp(all.p[i].key, "menu.", 5)) put(out, all.p[i].key, strlen(all.p[i].key), all.p[i].value, strlen(all.p[i].value));
    for (int m = 0; m < nmenus; m++) {
        char pre[128];
        int pl = snprintf(pre, sizeof pre, "menu.%s.%s.", menus[m], chosen[m]);
        for (int i = 0; i < all.n; i++)
            if (!strncmp(all.p[i].key, pre, (size_t)pl))
                put(out, all.p[i].key + pl, strlen(all.p[i].key + pl), all.p[i].value, strlen(all.p[i].value));
    }
    free_props(&all);
    return 0;
}

/* {key} filled from the board's own keys, once */
static void expand(const props *ps, const char *in, char *out, size_t n) {
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < n; ) {
        const char *close = *p == '{' ? strchr(p, '}') : NULL;
        if (close) {
            char k[128];
            snprintf(k, sizeof k, "%.*s", (int)(close - p - 1), p + 1);
            const char *v = get(ps, k);
            if (v) { o += (size_t)snprintf(out + o, n - o, "%s", v); if (o >= n) o = n - 1; p = close + 1; continue; }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}

/* ---- pins_arduino.h ---- */

/* the initializer of array `name`, comments and preprocessor lines gone, as comma-separated tokens */
static int array_tokens(const char *text, const char *name, char toks[][24], int max) {
    const char *p = strstr(text, name);
    if (!p) return -1;
    p = strchr(p, '{');
    if (!p) return -1;
    const char *end = strstr(p, "};");
    if (!end) return -1;
    int n = 0;
    char cur[24];
    size_t cl = 0;
    /* conditionals inside the array: a block's #else branch is taken (the
       "not some other part" case variants write for the ATmega8), and a
       block without one is skipped. skip counts the levels being skipped. */
    int depth = 0, skip_from = 0;          /* skipping while skip_from > 0 and depth >= skip_from */
    for (const char *c = p + 1; c < end; c++) {
        if (c[0] == '/' && c[1] == '*') { const char *e = strstr(c + 2, "*/"); c = e ? e + 1 : end; continue; }
        if (c[0] == '/' && c[1] == '/') { while (c < end && *c != '\n') c++; continue; }
        if (*c == '#' && (c == p + 1 || c[-1] == '\n' || isspace((unsigned char)c[-1]))) {
            const char *d = c + 1;
            while (*d == ' ' || *d == '\t') d++;
            if (!strncmp(d, "if", 2)) { depth++; if (!skip_from) skip_from = depth; }
            else if (!strncmp(d, "el", 2)) { if (skip_from == depth) skip_from = 0; else if (!skip_from) skip_from = depth; }
            else if (!strncmp(d, "endif", 5)) { if (skip_from == depth) skip_from = 0; depth--; }
            while (c < end && *c != '\n') c++;
            continue;
        }
        if (skip_from) continue;
        if (*c == ',') { cur[cl] = 0; if (cl && n < max) snprintf(toks[n++], 24, "%s", cur); cl = 0; continue; }
        if (!isspace((unsigned char)*c) && cl < sizeof cur - 1) cur[cl++] = *c;
    }
    cur[cl] = 0;
    if (cl && n < max) snprintf(toks[n++], 24, "%s", cur);
    return n;
}

/* `#define NAME (n)` or `#define NAME n`, or `static const uint8_t NAME = n | OTHER;`: the number, or -1 */
static long pin_value(const char *text, const char *name, int depth) {
    if (depth > 4) return -1;
    char pat[64];
    const char *p;
    snprintf(pat, sizeof pat, "#define %s", name);
    for (p = strstr(text, pat); p; p = strstr(p + 1, pat)) {
        const char *v = p + strlen(pat);
        if (!isspace((unsigned char)*v)) continue;
        while (*v == ' ' || *v == '\t' || *v == '(') v++;
        if (isdigit((unsigned char)*v)) return strtol(v, NULL, 0);
        char other[48];
        int k = 0;
        while ((isalnum((unsigned char)*v) || *v == '_') && k < 47) other[k++] = *v++;
        other[k] = 0;
        if (k) return pin_value(text, other, depth + 1);
    }
    snprintf(pat, sizeof pat, "uint8_t %s ", name);
    if (!(p = strstr(text, pat))) { snprintf(pat, sizeof pat, "uint8_t %s=", name); p = strstr(text, pat); }
    if (p) {
        const char *v = strchr(p, '=');
        if (!v) return -1;
        v++;
        while (*v == ' ' || *v == '(') v++;
        if (isdigit((unsigned char)*v)) return strtol(v, NULL, 0);
        char other[48];
        int k = 0;
        while ((isalnum((unsigned char)*v) || *v == '_') && k < 47) other[k++] = *v++;
        other[k] = 0;
        if (k) return pin_value(text, other, depth + 1);
    }
    return -1;
}

static void add_pin(hxe_arduino *a, const char *name, char port, int bit, int adc) {
    if (a->npins >= (int)(sizeof a->pins / sizeof a->pins[0])) return;
    hxe_arduino_pin *p = &a->pins[a->npins++];
    snprintf(p->name, sizeof p->name, "%s", name);
    p->port = port;
    p->bit = (int8_t)bit;
    p->adc = (int8_t)adc;
}

/* the file with each #include "x" replaced by x's text (relative to it), a few levels deep */
static char *slurp_includes(const char *path, int depth) {
    char *text = slurp(path);
    if (!text || depth > 3) return text;
    const char *inc = strstr(text, "#include \"");
    if (!inc) return text;
    const char *q = inc + 10, *qe = strchr(q, '"');
    if (!qe) return text;
    char sub[HXE_ARDUINO_PATH];
    const char *slash = strrchr(path, '/');
    snprintf(sub, sizeof sub, "%.*s/%.*s", (int)(slash ? slash - path : 1), slash ? path : ".", (int)(qe - q), q);
    char *inner = slurp_includes(sub, depth + 1);
    if (!inner) return text;
    size_t pre = (size_t)(inc - text), il = strlen(inner), rest = strlen(qe + 1);
    char *out = malloc(pre + il + rest + 2);
    if (out) {
        memcpy(out, text, pre);
        memcpy(out + pre, inner, il);
        out[pre + il] = '\n';
        memcpy(out + pre + il + 1, qe + 1, rest + 1);
    }
    free(inner);
    free(text);
    if (!out) return NULL;
    char *more = strstr(out + pre + il, "#include \"") ? NULL : out;   /* one include a file is all variants use */
    return more ? more : out;
}

static int read_variant(hxe_arduino *a, char *err, size_t errlen) {
    char *text = slurp_includes(a->variant, 0);
    if (!text) { snprintf(err, errlen, "%s: can't read it", a->variant); return -1; }
    static char ports[128][24], bits[128][24];
    int np = array_tokens(text, "digital_pin_to_port_PGM", ports, 128);
    int nbits = array_tokens(text, "digital_pin_to_bit_mask_PGM", bits, 128);
    if (np <= 0 || nbits != np) {
        free(text);
        snprintf(err, errlen, "%s: no digital_pin_to_port_PGM and digital_pin_to_bit_mask_PGM of one length", a->variant);
        return -1;
    }
    char dport[128];
    int8_t dbit[128];
    for (int i = 0; i < np; i++) {
        const char *t = ports[i], *bt = bits[i];
        dport[i] = (t[0] == 'P' && t[1] >= 'A' && t[1] <= 'L' && !t[2]) ? t[1] : 0;
        const char *open = strchr(bt, '(');
        dbit[i] = (int8_t)(open ? atoi(open + 1) : -1);
        char name[16];
        snprintf(name, sizeof name, "D%d", i);
        if (dport[i] && dbit[i] >= 0) add_pin(a, name, dport[i], dbit[i], -1);
    }
    for (int k = 0; k < 16; k++) {
        char macro[16], name[8];
        snprintf(macro, sizeof macro, "PIN_A%d", k);
        long v = pin_value(text, macro, 0);
        if (v < 0) continue;
        snprintf(name, sizeof name, "A%d", k);
        if (v < np && dport[v]) add_pin(a, name, dport[v], dbit[v], k);
        else add_pin(a, name, 0, -1, k);                  /* analog only (a Nano's A6, A7) */
    }
    static const char *const named[][2] = { { "LED_BUILTIN", "LED_BUILTIN" }, { "SDA", "PIN_WIRE_SDA" }, { "SCL", "PIN_WIRE_SCL" },
        { "SS", "PIN_SPI_SS" }, { "MOSI", "PIN_SPI_MOSI" }, { "MISO", "PIN_SPI_MISO" }, { "SCK", "PIN_SPI_SCK" } };
    for (size_t k = 0; k < sizeof named / sizeof named[0]; k++) {
        long v = pin_value(text, named[k][1], 0);
        if (v < 0) v = pin_value(text, named[k][0], 0);
        if (v >= 0 && v < np && dport[v]) add_pin(a, named[k][0], dport[v], dbit[v], -1);
    }
    free(text);
    return 0;
}

/* ---- the whole ---- */

int hxe_arduino_load(hxe_arduino *a, const char *fqbn, const char *data_dir, char *err, size_t errlen) {
    memset(a, 0, sizeof *a);
    a->lfuse = a->hfuse = a->efuse = -1;
    snprintf(a->fqbn, sizeof a->fqbn, "%s", fqbn);
    char vendor[64], arch[64], board[64];
    const char *opts = NULL;
    const char *c1 = strchr(fqbn, ':'), *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
    if (!c1 || !c2 || c1 == fqbn || c2 == c1 + 1 || (size_t)(c1 - fqbn) >= sizeof vendor || (size_t)(c2 - c1 - 1) >= sizeof arch) {
        snprintf(err, errlen, "%s: an FQBN is VENDOR:ARCH:BOARD[:MENU=OPTION,...], like arduino:avr:uno", fqbn);
        return -1;
    }
    snprintf(vendor, sizeof vendor, "%.*s", (int)(c1 - fqbn), fqbn);
    snprintf(arch, sizeof arch, "%.*s", (int)(c2 - c1 - 1), c1 + 1);
    const char *c3 = strchr(c2 + 1, ':');
    snprintf(board, sizeof board, "%.*s", (int)(c3 ? c3 - c2 - 1 : (long)strlen(c2 + 1)), c2 + 1);
    if (c3) opts = c3 + 1;
    if (find_core(vendor, arch, data_dir, a->dir, sizeof a->dir)) {
        snprintf(err, errlen, "%s: no Arduino core %s:%s installed (looked in %s, $ARDUINO_DIRECTORIES_DATA, ~/.arduino15 and "
                 "the other usual places; arduino-cli core install %s:%s puts it there)", fqbn, vendor, arch,
                 data_dir && *data_dir ? data_dir : "-", vendor, arch);
        return -1;
    }
    char path[HXE_ARDUINO_PATH + 32];
    snprintf(path, sizeof path, "%s/boards.txt", a->dir);
    char *text = slurp(path);
    if (!text) { snprintf(err, errlen, "%s: can't read it", path); return -1; }
    props ps = { 0 };
    char berr[200];
    int rc = board_props(text, board, opts, &ps, berr, sizeof berr);
    free(text);
    if (rc) { snprintf(err, errlen, "%s: %s", path, berr); free_props(&ps); return -1; }

    char v[HXE_ARDUINO_PATH];
    const char *s;
    if ((s = get(&ps, "name"))) snprintf(a->name, sizeof a->name, "%s", s);
    if ((s = get(&ps, "build.mcu"))) { expand(&ps, s, v, sizeof v); snprintf(a->mcu, sizeof a->mcu, "%s", v); }
    if ((s = get(&ps, "build.f_cpu"))) { expand(&ps, s, v, sizeof v); a->f_cpu = strtoull(v, NULL, 10); }
    if ((s = get(&ps, "upload.maximum_size"))) a->max_size = strtol(s, NULL, 10);
    if ((s = get(&ps, "bootloader.low_fuses"))) a->lfuse = (int)strtol(s, NULL, 0) & 0xFF;
    if ((s = get(&ps, "bootloader.high_fuses"))) a->hfuse = (int)strtol(s, NULL, 0) & 0xFF;
    if ((s = get(&ps, "bootloader.extended_fuses"))) a->efuse = (int)strtol(s, NULL, 0) & 0xFF;
    if ((s = get(&ps, "bootloader.file")) && *s) {
        expand(&ps, s, v, sizeof v);
        snprintf(a->bootloader, sizeof a->bootloader, "%s/bootloaders/%s", a->dir, v);
        if (!is_file(a->bootloader)) a->bootloader[0] = 0;       /* named but not shipped: none */
    }
    s = get(&ps, "build.variant");
    if (!s) { free_props(&ps); snprintf(err, errlen, "%s: %s has no build.variant", path, board); return -1; }
    expand(&ps, s, v, sizeof v);
    const char *colon = strchr(v, ':');
    if (colon) {                                                  /* another package's variant: VENDOR:VARIANT */
        char other[HXE_ARDUINO_PATH];
        char ov[64];
        snprintf(ov, sizeof ov, "%.*s", (int)(colon - v), v);
        if (find_core(ov, arch, data_dir, other, sizeof other)) {
            free_props(&ps);
            snprintf(err, errlen, "%s: its variant %s is in a core that isn't installed", fqbn, v);
            return -1;
        }
        snprintf(a->variant, sizeof a->variant, "%s/variants/%s/pins_arduino.h", other, colon + 1);
    } else {
        snprintf(a->variant, sizeof a->variant, "%s/variants/%s/pins_arduino.h", a->dir, v);
    }
    free_props(&ps);
    read_variant(a, a->variant_err, sizeof a->variant_err);
    return 0;
}

const hxe_arduino_pin *hxe_arduino_pin_get(const hxe_arduino *a, const char *name) {
    for (int i = 0; i < a->npins; i++) if (!strcmp(a->pins[i].name, name)) return &a->pins[i];
    return NULL;
}

const char *hxe_arduino_pin_name(const hxe_arduino *a, char port, int bit) {
    const char *dname = NULL;
    for (int i = 0; i < a->npins; i++) {
        const hxe_arduino_pin *p = &a->pins[i];
        if (p->port != port || p->bit != bit) continue;
        if (p->name[0] == 'A' && isdigit((unsigned char)p->name[1])) return p->name;   /* A0 over D14 */
        if (!dname && p->name[0] == 'D' && isdigit((unsigned char)p->name[1])) dname = p->name;
    }
    return dname;
}
